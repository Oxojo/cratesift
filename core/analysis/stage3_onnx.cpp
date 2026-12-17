#include "core/analysis/stage3_onnx.hpp"

#include "core/analysis/taxonomy.hpp"
#include "core/common/paths.hpp"

#include <pffft/pffft.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

// The ONNX Runtime C API header is vendored in third_party/onnxruntime/include.
#if defined(_WIN32) && !defined(_stdcall)
#define _stdcall __stdcall
#endif
#include "onnxruntime_c_api.h"

namespace cratesift {

namespace {

constexpr double kMelSampleRate = 22050.0;
constexpr int kMelSeconds = 2; // 2.5s handled via frame padding below
constexpr int kMelTargetSamples = 55125; // 2.5 * 22050
constexpr int kMelFft = 1024;
constexpr int kMelHop = 256;

using OrtGetApiBaseFn = const OrtApiBase*(ORT_API_CALL*)(void);

struct LoadedRuntime {
#ifdef _WIN32
    HMODULE handle = nullptr;
#else
    void* handle = nullptr;
#endif
    const OrtApi* api = nullptr;
};

void unloadRuntime(LoadedRuntime& rt) {
    rt.api = nullptr;
#ifdef _WIN32
    if (rt.handle) FreeLibrary(rt.handle);
    rt.handle = nullptr;
#else
    if (rt.handle) dlclose(rt.handle);
    rt.handle = nullptr;
#endif
}

bool openRuntime(const std::filesystem::path& hint, LoadedRuntime& rt) {
    std::vector<std::filesystem::path> candidates;
    if (!hint.empty()) candidates.push_back(hint);
#ifdef _WIN32
    candidates.emplace_back(L"onnxruntime.dll");
    candidates.emplace_back(L"onnxruntime_directml.dll");
#elif defined(__APPLE__)
    candidates.emplace_back("libonnxruntime.dylib");
    candidates.emplace_back("@loader_path/../Frameworks/libonnxruntime.dylib");
#else
    candidates.emplace_back("libonnxruntime.so");
#endif
    for (const auto& candidate : candidates) {
#ifdef _WIN32
        HMODULE h = LoadLibraryW(candidate.c_str());
        if (!h) {
            // Also allow a UTF-8 narrow path fallback.
            const std::string narrow = utf8FromPath(candidate);
            if (!narrow.empty()) h = LoadLibraryA(narrow.c_str());
        }
        if (!h) continue;
        auto fn = reinterpret_cast<OrtGetApiBaseFn>(GetProcAddress(h, "OrtGetApiBase"));
#else
        void* h = dlopen(candidate.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) continue;
        auto fn = reinterpret_cast<OrtGetApiBaseFn>(dlsym(h, "OrtGetApiBase"));
#endif
        if (!fn) {
#ifdef _WIN32
            FreeLibrary(h);
#else
            dlclose(h);
#endif
            continue;
        }
        const OrtApiBase* base = fn();
        if (!base) {
#ifdef _WIN32
            FreeLibrary(h);
#else
            dlclose(h);
#endif
            continue;
        }
        const OrtApi* api = base->GetApi(ORT_API_VERSION);
        if (!api) {
#ifdef _WIN32
            FreeLibrary(h);
#else
            dlclose(h);
#endif
            continue;
        }
        rt.handle = h;
        rt.api = api;
        return true;
    }
    return false;
}

std::string statusMessage(const OrtApi* api, OrtStatus* status) {
    if (!status) return {};
    std::string msg = api->GetErrorMessage(status);
    api->ReleaseStatus(status);
    return msg;
}

std::vector<std::array<float, kMelFft / 2 + 1>> buildMelFilters() {
    constexpr int kBins = kMelFft / 2 + 1;
    std::vector<std::array<float, kBins>> filters(kLogMelBins);
    for (auto& f : filters) f.fill(0.0f);
    auto hzToMel = [](double hz) { return 2595.0 * std::log10(1.0 + hz / 700.0); };
    auto melToHz = [](double mel) { return 700.0 * (std::pow(10.0, mel / 2595.0) - 1.0); };
    const double fmin = 20.0, fmax = kMelSampleRate * 0.5;
    const double mel_min = hzToMel(fmin), mel_max = hzToMel(fmax);
    std::vector<double> points(kLogMelBins + 2);
    for (int i = 0; i < kLogMelBins + 2; ++i) {
        points[static_cast<size_t>(i)] = melToHz(mel_min + (mel_max - mel_min) * i / (kLogMelBins + 1));
    }
    for (int m = 0; m < kLogMelBins; ++m) {
        const double left = points[static_cast<size_t>(m)];
        const double center = points[static_cast<size_t>(m + 1)];
        const double right = points[static_cast<size_t>(m + 2)];
        for (int k = 0; k < kBins; ++k) {
            const double hz = static_cast<double>(k) * kMelSampleRate / kMelFft;
            double w = 0.0;
            if (hz >= left && hz <= center && center > left) w = (hz - left) / (center - left);
            else if (hz > center && hz <= right && right > center) w = (right - hz) / (right - center);
            filters[static_cast<size_t>(m)][static_cast<size_t>(k)] = static_cast<float>(w);
        }
    }
    return filters;
}

const std::vector<std::array<float, kMelFft / 2 + 1>>& melFilters() {
    static const std::vector<std::array<float, kMelFft / 2 + 1>> filters = buildMelFilters();
    return filters;
}

} // namespace

struct OnnxClassifier::Impl {
    std::mutex mutex;
    LoadedRuntime runtime;
    OrtEnv* env = nullptr;
    OrtSession* session = nullptr;
    OrtSessionOptions* session_options = nullptr;
    OrtRunOptions* run_options = nullptr;
    OrtMemoryInfo* memory_info = nullptr;
    OrtAllocator* allocator = nullptr;
    std::string input_name;
    std::string output_name;
    size_t output_elements = 0;
    std::string last_error;
};

OnnxClassifier::OnnxClassifier() : impl_(new Impl()) {}
OnnxClassifier::~OnnxClassifier() {
    if (!impl_) return;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    const OrtApi* api = impl_->runtime.api;
    if (api) {
        if (impl_->session) api->ReleaseSession(impl_->session);
        if (impl_->run_options) api->ReleaseRunOptions(impl_->run_options);
        if (impl_->memory_info) api->ReleaseMemoryInfo(impl_->memory_info);
        if (impl_->session_options) api->ReleaseSessionOptions(impl_->session_options);
        if (impl_->env) api->ReleaseEnv(impl_->env);
    }
    impl_->session = nullptr;
    impl_->run_options = nullptr;
    impl_->memory_info = nullptr;
    impl_->session_options = nullptr;
    impl_->env = nullptr;
    unloadRuntime(impl_->runtime);
}

const std::string& OnnxClassifier::lastError() const { return impl_->last_error; }

bool OnnxClassifier::runtimeAvailable() const {
    return impl_ && impl_->runtime.api != nullptr;
}

bool OnnxClassifier::loaded() const {
    return impl_ && impl_->session != nullptr;
}

bool OnnxClassifier::load(const std::filesystem::path& model_path,
                          const std::filesystem::path& runtime_hint) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->runtime.api) {
        if (!openRuntime(runtime_hint, impl_->runtime)) {
            impl_->last_error = "onnxruntime shared library not found";
            return false;
        }
    }
    const OrtApi* api = impl_->runtime.api;
    std::vector<uint8_t> model_bytes;
    if (!readFileBytes(model_path, model_bytes) || model_bytes.empty()) {
        impl_->last_error = "failed to read ONNX model: " + utf8FromPath(model_path);
        return false;
    }
    if (impl_->session) {
        api->ReleaseSession(impl_->session);
        impl_->session = nullptr;
    }
    if (!impl_->env) {
        if (OrtStatus* st = api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "Cratesift", &impl_->env)) {
            impl_->last_error = statusMessage(api, st);
            return false;
        }
    }
    if (!impl_->session_options) {
        if (OrtStatus* st = api->CreateSessionOptions(&impl_->session_options)) {
            impl_->last_error = statusMessage(api, st);
            return false;
        }
        api->SetIntraOpNumThreads(impl_->session_options, 1);
        api->SetSessionGraphOptimizationLevel(impl_->session_options, ORT_ENABLE_ALL);
    }
    if (OrtStatus* st = api->CreateSessionFromArray(impl_->env, model_bytes.data(), model_bytes.size(),
                                                    impl_->session_options, &impl_->session)) {
        impl_->last_error = statusMessage(api, st);
        return false;
    }
    if (!impl_->allocator) {
        if (OrtStatus* st = api->GetAllocatorWithDefaultOptions(&impl_->allocator)) {
            impl_->last_error = statusMessage(api, st);
            return false;
        }
    }
    if (!impl_->memory_info) {
        if (OrtStatus* st = api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &impl_->memory_info)) {
            impl_->last_error = statusMessage(api, st);
            return false;
        }
    }
    if (!impl_->run_options) {
        if (OrtStatus* st = api->CreateRunOptions(&impl_->run_options)) {
            impl_->last_error = statusMessage(api, st);
            return false;
        }
    }
    char* in_name = nullptr;
    char* out_name = nullptr;
    if (OrtStatus* st = api->SessionGetInputName(impl_->session, 0, impl_->allocator, &in_name)) {
        impl_->last_error = statusMessage(api, st);
        return false;
    }
    if (OrtStatus* st = api->SessionGetOutputName(impl_->session, 0, impl_->allocator, &out_name)) {
        impl_->last_error = statusMessage(api, st);
        if (in_name) api->AllocatorFree(impl_->allocator, in_name);
        return false;
    }
    impl_->input_name = in_name ? in_name : "";
    impl_->output_name = out_name ? out_name : "";
    if (in_name) api->AllocatorFree(impl_->allocator, in_name);
    if (out_name) api->AllocatorFree(impl_->allocator, out_name);
    impl_->last_error.clear();
    return true;
}

bool OnnxClassifier::classifyBatch(const std::vector<std::array<float, kLogMelInputSize>>& batch,
                                   std::vector<std::vector<float>>& out_probs) {
    out_probs.clear();
    if (batch.empty()) return false;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->session || !impl_->runtime.api) {
        impl_->last_error = "ONNX session is not loaded";
        return false;
    }
    const OrtApi* api = impl_->runtime.api;
    const size_t batch_size = batch.size();
    std::vector<float> input_data;
    input_data.reserve(batch.size() * kLogMelInputSize);
    for (const auto& item : batch) {
        input_data.insert(input_data.end(), item.begin(), item.end());
    }
    const int64_t shape[4] = {static_cast<int64_t>(batch_size), 1, kLogMelBins, kLogMelFrames};
    OrtValue* input_tensor = nullptr;
    if (OrtStatus* st = api->CreateTensorWithDataAsOrtValue(
            impl_->memory_info, input_data.data(), input_data.size() * sizeof(float), shape, 4,
            ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input_tensor)) {
        impl_->last_error = statusMessage(api, st);
        return false;
    }
    const char* input_names[1] = {impl_->input_name.c_str()};
    const char* output_names[1] = {impl_->output_name.c_str()};
    OrtValue* output_tensor = nullptr;
    if (OrtStatus* st = api->Run(impl_->session, impl_->run_options, input_names, &input_tensor, 1,
                                 output_names, 1, &output_tensor)) {
        impl_->last_error = statusMessage(api, st);
        api->ReleaseValue(input_tensor);
        return false;
    }
    api->ReleaseValue(input_tensor);

    OrtTensorTypeAndShapeInfo* shape_info = nullptr;
    if (OrtStatus* st = api->GetTensorTypeAndShape(output_tensor, &shape_info)) {
        impl_->last_error = statusMessage(api, st);
        api->ReleaseValue(output_tensor);
        return false;
    }
    size_t total_elements = 0;
    if (OrtStatus* st = api->GetTensorShapeElementCount(shape_info, &total_elements)) {
        impl_->last_error = statusMessage(api, st);
        api->ReleaseTensorTypeAndShapeInfo(shape_info);
        api->ReleaseValue(output_tensor);
        return false;
    }
    api->ReleaseTensorTypeAndShapeInfo(shape_info);
    float* out_data = nullptr;
    if (OrtStatus* st = api->GetTensorMutableData(output_tensor, reinterpret_cast<void**>(&out_data))) {
        impl_->last_error = statusMessage(api, st);
        api->ReleaseValue(output_tensor);
        return false;
    }
    const size_t classes = total_elements / batch_size;
    if (classes == 0 || classes > 4096) {
        impl_->last_error = "unexpected ONNX output shape";
        api->ReleaseValue(output_tensor);
        return false;
    }
    out_probs.resize(batch_size);
    for (size_t b = 0; b < batch_size; ++b) {
        out_probs[b].assign(out_data + b * classes, out_data + (b + 1) * classes);
    }
    impl_->output_elements = total_elements;
    api->ReleaseValue(output_tensor);
    return true;
}

const std::vector<uint16_t>& OnnxClassifier::classCategoryIds() {
    static const std::vector<uint16_t> ids = [] {
        std::vector<uint16_t> out;
        for (uint8_t major = 1; major <= 6; ++major) {
            size_t count = 0;
            const MajorCategoryDef* table = majorCategoryTable(count);
            for (size_t i = 0; i < count; ++i) {
                if (table[i].major != major) continue;
                for (size_t j = 0; j < table[i].minor_count; ++j) {
                    out.push_back(makeCategoryId(major, table[i].minors[j].minor));
                }
            }
        }
        return out;
    }();
    return ids;
}

void OnnxClassifier::computeLogMel(const AudioBuffer& buffer,
                                   std::array<float, kLogMelInputSize>& out) {
    out.fill(0.0f);
    if (buffer.frames == 0 || buffer.sample_rate == 0) return;
    // Find end of leading silence (threshold -60 dB) within the first 10s.
    const uint32_t sr = buffer.sample_rate;
    const uint32_t scan = std::min<uint32_t>(buffer.frames, sr * 10);
    auto mono_at = [&](uint32_t i) -> float {
        const float l = buffer.channelData(0)[i];
        const float r = buffer.channels > 1 ? buffer.channelData(1)[i] : l;
        return buffer.channels > 1 ? 0.5f * (l + r) : l;
    };
    uint32_t start = 0;
    for (uint32_t i = 0; i < scan; ++i) {
        if (std::fabs(mono_at(i)) > 0.001f) { start = i; break; }
    }
    // Resample 2.5 s to 22050 Hz mono by linear interpolation, zero-padded.
    std::vector<float> resampled(kMelTargetSamples, 0.0f);
    const double ratio = static_cast<double>(sr) / kMelSampleRate;
    for (int i = 0; i < kMelTargetSamples; ++i) {
        const double src = static_cast<double>(start) + i * ratio;
        const uint32_t idx = static_cast<uint32_t>(src);
        if (idx >= buffer.frames) break;
        const float frac = static_cast<float>(src - idx);
        const float a = mono_at(idx);
        const float b = idx + 1 < buffer.frames ? mono_at(idx + 1) : a;
        resampled[static_cast<size_t>(i)] = a + (b - a) * frac;
    }

    const int needed = kMelFft + (kLogMelFrames - 1) * kMelHop;
    std::vector<float> padded(static_cast<size_t>(std::max(needed, kMelTargetSamples)), 0.0f);
    for (int i = 0; i < kMelTargetSamples; ++i) padded[static_cast<size_t>(i)] = resampled[static_cast<size_t>(i)];

    PFFFT_Setup* fft = pffft_new_setup(kMelFft, PFFFT_REAL);
    float* fft_in = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kMelFft));
    float* fft_out = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kMelFft));
    float* fft_work = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kMelFft));
    if (!fft || !fft_in || !fft_out || !fft_work) {
        if (fft) pffft_destroy_setup(fft);
        if (fft_in) pffft_aligned_free(fft_in);
        if (fft_out) pffft_aligned_free(fft_out);
        if (fft_work) pffft_aligned_free(fft_work);
        return;
    }
    // Hann window.
    std::array<float, kMelFft> window{};
    for (int i = 0; i < kMelFft; ++i) {
        window[static_cast<size_t>(i)] = static_cast<float>(
            0.5 - 0.5 * std::cos(6.283185307179586 * i / (kMelFft - 1)));
    }
    const auto& filters = melFilters();
    std::array<float, kMelFft / 2 + 1> power{};
    for (int t = 0; t < kLogMelFrames; ++t) {
        const int offset = t * kMelHop;
        for (int i = 0; i < kMelFft; ++i) {
            const float sample = offset + i < static_cast<int>(padded.size()) ? padded[static_cast<size_t>(offset + i)] : 0.0f;
            fft_in[i] = sample * window[static_cast<size_t>(i)];
        }
        pffft_transform_ordered(fft, fft_in, fft_out, fft_work, PFFFT_FORWARD);
        power[0] = fft_out[0] * fft_out[0];
        for (int k = 1; k < kMelFft / 2; ++k) {
            const float re = fft_out[2 * k];
            const float im = fft_out[2 * k + 1];
            power[static_cast<size_t>(k)] = re * re + im * im;
        }
        for (int m = 0; m < kLogMelBins; ++m) {
            float energy = 0.0f;
            const auto& filter = filters[static_cast<size_t>(m)];
            for (int k = 0; k <= kMelFft / 2; ++k) energy += filter[static_cast<size_t>(k)] * power[static_cast<size_t>(k)];
            out[static_cast<size_t>(m) * kLogMelFrames + static_cast<size_t>(t)] = std::log(energy + 1e-6f);
        }
    }
    pffft_destroy_setup(fft);
    pffft_aligned_free(fft_in);
    pffft_aligned_free(fft_out);
    pffft_aligned_free(fft_work);
}

Stage3Result makeStage3FromAI(const std::vector<float>& probs) {
    Stage3Result result;
    result.probabilities = probs;
    if (probs.empty()) return result;
    const auto& ids = OnnxClassifier::classCategoryIds();
    size_t best = 0;
    for (size_t i = 1; i < probs.size(); ++i) {
        if (probs[i] > probs[best]) best = i;
    }
    result.used_ai = true;
    result.category_id = ids.empty() ? 0 : ids[best % ids.size()];
    result.confidence = probs[best];
    return result;
}

Stage3Result fuseStage3(const Stage1Result& stage1, const std::vector<float>& ai_probs,
                        bool used_ai) {
    if (!used_ai || ai_probs.empty()) {
        Stage3Result result;
        result.used_ai = false;
        result.category_id = stage1.best_category;
        const double score = stage1.best_category_score;
        result.confidence = score > 0.0 ? std::clamp(score / (score + 2.5), 0.0, 0.95) : 0.0;
        return result;
    }
    const auto& ids = OnnxClassifier::classCategoryIds();
    const size_t classes = std::min(ids.size(), ai_probs.size());
    std::vector<double> prior(classes, 0.0);
    double prior_sum = 0.0;
    for (const auto& [category_id, score] : stage1.category_priors) {
        for (size_t i = 0; i < classes; ++i) {
            if (ids[i] == category_id) { prior[i] += score; prior_sum += score; break; }
        }
    }
    if (prior_sum > 0.0) {
        for (double& v : prior) v /= prior_sum;
    } else {
        for (double& v : prior) v = 1.0 / static_cast<double>(classes);
    }
    const bool strong_prior = stage1.best_category_score >= 4.0;
    const double w_ai = strong_prior ? 0.55 : 0.70;
    const double w_prior = 1.0 - w_ai;
    std::vector<float> final_probs(classes, 0.0f);
    size_t best = 0;
    double best_score = -1.0;
    for (size_t i = 0; i < classes; ++i) {
        const double score = w_ai * ai_probs[i] + w_prior * prior[i];
        final_probs[i] = static_cast<float>(score);
        if (score > best_score) { best_score = score; best = i; }
    }
    Stage3Result result;
    result.used_ai = true;
    result.category_id = classes > 0 ? ids[best] : 0;
    result.confidence = std::clamp(best_score, 0.0, 1.0);
    result.probabilities = std::move(final_probs);
    return result;
}

} // namespace cratesift
