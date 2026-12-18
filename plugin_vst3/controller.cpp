#include "plugin_vst3/controller.hpp"

#include "core/analysis/taxonomy.hpp"
#include "core/common/paths.hpp"
#include "core/common/settings.hpp"
#include "core/index/database.hpp"
#include "plugin_vst3/cids.hpp"
#include "plugin_vst3/param_ids.hpp"
#include "plugin_vst3/plug_view.hpp"
#include "public.sdk/source/vst/vstparameters.h"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstattributes.h"
#include "pluginterfaces/vst/ivstmessage.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cratesift::vst {

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

namespace fs = std::filesystem;

// One shared background engine per plugin module (process). Multiple plugin
// instances share the same SQLite connection, worker pool, watchers and index
// coordinator instead of each spawning a full set of threads and scans.
std::mutex g_shared_engine_mutex;
std::weak_ptr<AnalysisEngine> g_shared_engine_weak;

std::shared_ptr<AnalysisEngine> acquireSharedEngine() {
    std::lock_guard<std::mutex> lock(g_shared_engine_mutex);
    if (auto existing = g_shared_engine_weak.lock()) return existing;
    const AppSettings settings = loadAppSettings();
    const fs::path model = settings.onnx_model_path.empty()
                               ? fs::path()
                               : pathFromUtf8(settings.onnx_model_path);
    const fs::path runtime = settings.onnx_runtime_path.empty()
                                 ? fs::path()
                                 : pathFromUtf8(settings.onnx_runtime_path);
    auto* raw = new AnalysisEngine(defaultDatabasePath(), defaultIndexDir(), model, runtime,
                                   settings.max_workers);
    std::shared_ptr<AnalysisEngine> engine(raw, [](AnalysisEngine* e) {
        if (e) {
            e->shutdown();
            delete e;
        }
    });
    g_shared_engine_weak = engine;
    return engine;
}

struct PersistedProjectState {
    uint32_t magic = 0x43525053; // 'CRPS'
    uint32_t version = 1;
    uint32_t trim_start_frame = 0;
    uint32_t trim_end_frame = 0;
    uint32_t fade_in_frames = 48;
    uint32_t fade_out_frames = 48;
    float pitch_semitones = 0.0f;
    float gain_linear = 1.0f;
    int32_t loop = 0;
    int32_t reverse = 0;
    int32_t mono = 0;
    int32_t tempo_sync_mode = 1;
    int32_t quantize_grid_beats = 1;
    int32_t key_sync = 0;
    int32_t quantize_start = 0;
    int32_t clean_mode = 1;
    int32_t project_key = 0;
    uint32_t selected_sample_id = 0;
    float window_width = 1200.0f;
    float window_height = 780.0f;
    int32_t reserved = 0;
};

} // namespace

CratesiftController::CratesiftController()
    : index_store_(defaultIndexDir() / "index.bin"),
      peak_store_(defaultIndexDir() / "peaks.bin") {}

CratesiftController::~CratesiftController() {
    terminated_.store(true);
    analysis_engine_.reset();
}

AnalysisEngine* CratesiftController::analysisEngine() {
    if (terminated_.load()) return nullptr;
    if (!engine_ready_.load(std::memory_order_acquire)) ensureEngineStarted();
    return analysis_engine_.get();
}

void CratesiftController::ensureEngineStarted() {
    if (terminated_.load() || engine_ready_.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if (terminated_.load() || engine_ready_.load(std::memory_order_relaxed)) return;
    analysis_engine_ = acquireSharedEngine();
    if (analysis_engine_) {
        if (analysis_engine_->start(true)) {
            index_store_.setPath(analysis_engine_->indexPath());
            peak_store_.setPath(analysis_engine_->peaksPath());
        } else {
            setStatus("Database unavailable: " + analysis_engine_->lastError());
        }
    }
    engine_ready_.store(true, std::memory_order_release);
}

tresult PLUGIN_API CratesiftController::initialize(FUnknown* context) {
    tresult result = EditControllerEx1::initialize(context);
    if (result != kResultOk) return result;
    terminated_.store(false);

    parameters.addParameter(new RangeParameter(STR16("Pitch"), vstparam::kPitch, STR16("st"),
                                               -12.0, 12.0, 0.0, 0, ParameterInfo::kCanAutomate,
                                               kRootUnitId, STR16("Pitch")));
    parameters.addParameter(new RangeParameter(STR16("Gain"), vstparam::kGain, STR16("dB"),
                                               -24.0, 12.0, 0.0, 0, ParameterInfo::kCanAutomate,
                                               kRootUnitId, STR16("Gain")));
    parameters.addParameter(STR16("Loop"), nullptr, 1, 0.0, ParameterInfo::kCanAutomate,
                            vstparam::kLoop);
    parameters.addParameter(STR16("Reverse"), nullptr, 1, 0.0, ParameterInfo::kCanAutomate,
                            vstparam::kReverse);
    parameters.addParameter(STR16("Mono"), nullptr, 1, 0.0, ParameterInfo::kCanAutomate,
                            vstparam::kMono);
    parameters.addParameter(STR16("Tempo Sync"), nullptr, 2, 0.5, ParameterInfo::kCanAutomate,
                            vstparam::kTempoSync);
    parameters.addParameter(STR16("Key Sync"), nullptr, 1, 0.0, ParameterInfo::kCanAutomate,
                            vstparam::kKeySync);
    parameters.addParameter(STR16("Quantize Start"), nullptr, 1, 0.0, ParameterInfo::kCanAutomate,
                            vstparam::kQuantize);
    parameters.addParameter(STR16("Clean Stretch"), nullptr, 1, 1.0, ParameterInfo::kCanAutomate,
                            vstparam::kCleanMode);
    parameters.addParameter(STR16("Project Key"), nullptr, 11, 0.0, ParameterInfo::kCanAutomate,
                            vstparam::kProjectKey);

    session_.preview = PreviewParams{};
    session_.preview.project_key = 0;
    session_.selected_sample_id = 0;

    {
        std::error_code ec;
        if (!fs::exists(settingsFilePath(), ec)) saveAppSettings(loadAppSettings());
    }
    pushSessionToParameters();
    return kResultOk;
}

tresult PLUGIN_API CratesiftController::terminate() {
    terminated_.store(true);
    {
        std::lock_guard<std::mutex> lock(engine_mutex_);
        engine_ready_.store(false);
        analysis_engine_.reset();
    }
    return EditControllerEx1::terminate();
}

IPlugView* PLUGIN_API CratesiftController::createView(FIDString name) {
    if (!name || std::strcmp(name, ViewType::kEditor) == 0) {
        return new PlugView(this);
    }
    return nullptr;
}

void CratesiftController::setStatus(const std::string& text) {
    std::lock_guard<std::mutex> lock(status_mutex_);
    status_text_ = text;
}

std::string CratesiftController::statusText() const {
    std::lock_guard<std::mutex> lock(status_mutex_);
    return status_text_;
}

ui::DawInfo CratesiftController::dawInfo() const {
    ui::DawInfo info;
    info.bpm = daw_bpm_.load();
    info.project_time_music = daw_time_.load();
    info.playing = daw_playing_.load() != 0;
    info.tempo_valid = daw_tempo_valid_.load() != 0;
    return info;
}

void CratesiftController::rememberSampleMetadata(uint32_t snapshot_index) {
    auto snap = snapshot();
    if (!snap || !snap->valid() || snapshot_index >= snap->sampleCount()) return;
    const uint32_t bpm_x10 = snap->bpmX10(snapshot_index);
    sample_bpm_ = bpm_x10 > 0 ? static_cast<double>(bpm_x10) / 10.0 : 0.0;
    sample_key_ = snap->keyIndex(snapshot_index);
    sample_type_ = snap->sampleType(snapshot_index);
    sample_is_loop_ = sample_type_ == static_cast<uint8_t>(SampleType::Loop);
}

double CratesiftController::computeTempoRatio() const {
    if (sample_bpm_ <= 1e-6) return 1.0;
    const ui::DawInfo info = dawInfo();
    if (!info.tempo_valid || info.bpm <= 1e-3) return 1.0;
    const PreviewParams& p = session_.preview;
    const bool apply = p.tempo_sync_mode == TempoSyncMode::On ||
                       (p.tempo_sync_mode == TempoSyncMode::Auto && sample_is_loop_);
    if (!apply) return 1.0;
    double ratio = info.bpm / sample_bpm_;
    if (ratio < 0.7071067811865476) ratio *= 2.0;
    else if (ratio > 1.4142135623730951) ratio *= 0.5;
    return std::clamp(ratio, 0.25, 4.0);
}

vstmsg::WireParams CratesiftController::buildWire() const {
    return vstmsg::encodeWire(session_.preview, sample_bpm_, sample_key_, sample_is_loop_,
                              sample_type_, computeTempoRatio());
}

void CratesiftController::sendToProcessor(
    const char* message_id, const std::function<void(IAttributeList*)>& fill) {
    IMessage* msg = allocateMessage();
    if (!msg) return;
    msg->setMessageID(message_id);
    IAttributeList* attrs = msg->getAttributes();
    if (attrs && fill) fill(attrs);
    sendMessage(msg);
    msg->release();
}

void CratesiftController::pushSessionToParameters() {
    const PreviewParams& p = session_.preview;
    auto setp = [&](ParamID tag, double value) {
        if (Parameter* param = getParameterObject(tag)) param->setNormalized(std::clamp(value, 0.0, 1.0));
    };
    setp(vstparam::kPitch, vstparam::pitchToNormalized(p.pitch_semitones));
    const float gain_db = p.gain_linear > 1e-6f ? 20.0f * std::log10(p.gain_linear) : -24.0f;
    setp(vstparam::kGain, vstparam::gainDbToNormalized(gain_db));
    setp(vstparam::kLoop, p.loop_enabled ? 1.0 : 0.0);
    setp(vstparam::kReverse, p.reverse_enabled ? 1.0 : 0.0);
    setp(vstparam::kMono, p.mono_enabled ? 1.0 : 0.0);
    setp(vstparam::kTempoSync, static_cast<double>(static_cast<int>(p.tempo_sync_mode)) / 2.0);
    setp(vstparam::kKeySync, p.key_sync ? 1.0 : 0.0);
    setp(vstparam::kQuantize, p.quantize_start ? 1.0 : 0.0);
    setp(vstparam::kCleanMode, p.stretch_clean_mode ? 1.0 : 0.0);
    setp(vstparam::kProjectKey, static_cast<double>(std::clamp(p.project_key, 0, 11)) / 11.0);
}

void CratesiftController::applyParamToSession(ParamID tag, double normalized) {
    normalized = std::clamp(normalized, 0.0, 1.0);
    PreviewParams& p = session_.preview;
    switch (tag) {
        case vstparam::kPitch:
            p.pitch_semitones = vstparam::normalizedToPitch(normalized);
            break;
        case vstparam::kGain: {
            const float db = vstparam::normalizedToGainDb(normalized);
            p.gain_linear = std::pow(10.0f, db / 20.0f);
            break;
        }
        case vstparam::kLoop: p.loop_enabled = normalized >= 0.5; break;
        case vstparam::kReverse: p.reverse_enabled = normalized >= 0.5; break;
        case vstparam::kMono: p.mono_enabled = normalized >= 0.5; break;
        case vstparam::kTempoSync:
            p.tempo_sync_mode = static_cast<TempoSyncMode>(std::clamp<int>(
                static_cast<int>(std::llround(normalized * 2.0)), 0, 2));
            break;
        case vstparam::kKeySync: p.key_sync = normalized >= 0.5; break;
        case vstparam::kQuantize: p.quantize_start = normalized >= 0.5; break;
        case vstparam::kCleanMode: p.stretch_clean_mode = normalized >= 0.5; break;
        case vstparam::kProjectKey:
            p.project_key = std::clamp(static_cast<int>(std::llround(normalized * 11.0)), 0, 11);
            break;
        default: break;
    }
}

void CratesiftController::invalidateProcessedRenders() {
    render_generation_.fetch_add(1);
    std::lock_guard<std::mutex> lock(render_mutex_);
    rendered_paths_.clear();
    last_render_request_signature_.clear();
}

tresult PLUGIN_API CratesiftController::setParamNormalized(ParamID tag, ParamValue value) {
    tresult result = EditControllerEx1::setParamNormalized(tag, value);
    applyParamToSession(tag, value);
    invalidateProcessedRenders();
    vstmsg::WireParams wire = buildWire();
    sendToProcessor(vstmsg::kUpdateParams, [&](IAttributeList* attrs) {
        vstmsg::setBinaryAttr(attrs, "params", &wire, sizeof(wire));
    });
    return result;
}

void CratesiftController::previewSelectedSample(uint32_t snapshot_index, bool retrigger) {
    (void)retrigger;
    auto snap = snapshot();
    if (!snap || !snap->valid() || snapshot_index >= snap->sampleCount()) return;
    const uint32_t id = snap->sampleId(snapshot_index);
    const std::string path(snap->path(snapshot_index));
    const bool switching_sample = session_.selected_sample_id != id;
    session_.selected_sample_id = id;
    current_source_path_ = path;
    rememberSampleMetadata(snapshot_index);
    // Reset non-destructive trim when switching to a different sample.
    if (switching_sample) {
        session_.preview.trim_start_frame = 0;
        session_.preview.trim_end_frame = 0;
        session_.preview.fade_in_frames = kDefaultFadeFrames;
        session_.preview.fade_out_frames = kDefaultFadeFrames;
        invalidateProcessedRenders();
    }

    const vstmsg::WireParams wire = buildWire();
    sendToProcessor(vstmsg::kLoadAndPlay, [&](IAttributeList* attrs) {
        vstmsg::setStringAttr(attrs, "path", path);
        vstmsg::setBinaryAttr(attrs, "params", &wire, sizeof(wire));
    });

    // Prefetch +/-3 neighbours to hide decode latency.
    std::vector<std::string> neighbours;
    const int32_t start = static_cast<int32_t>(snapshot_index) - 3;
    const int32_t end = static_cast<int32_t>(snapshot_index) + 3;
    for (int32_t i = start; i <= end; ++i) {
        if (i < 0 || i == static_cast<int32_t>(snapshot_index)) continue;
        if (static_cast<uint32_t>(i) >= snap->sampleCount()) continue;
        neighbours.emplace_back(snap->path(static_cast<uint32_t>(i)));
    }
    requestPrefetch(neighbours);
    setStatus("Preview: " + path);
}

void CratesiftController::stopPreview() {
    sendToProcessor(vstmsg::kStop, nullptr);
}

void CratesiftController::pollProcessor() {
    const auto now = std::chrono::steady_clock::now();
    if (last_poll_.time_since_epoch().count() != 0 &&
        now - last_poll_ < std::chrono::milliseconds(50)) {
        return;
    }
    last_poll_ = now;
    sendToProcessor(vstmsg::kPoll, nullptr);
}

void CratesiftController::updatePreviewParams() {
    pushSessionToParameters();
    // Any processed render cached for the selected sample is now stale.
    invalidateProcessedRenders();
    const vstmsg::WireParams wire = buildWire();
    sendToProcessor(vstmsg::kUpdateParams, [&](IAttributeList* attrs) {
        vstmsg::setBinaryAttr(attrs, "params", &wire, sizeof(wire));
    });
}

void CratesiftController::requestPrefetch(const std::vector<std::string>& utf8_paths) {
    if (utf8_paths.empty()) return;
    std::string joined;
    for (size_t i = 0; i < utf8_paths.size(); ++i) {
        if (i > 0) joined.push_back('\n');
        joined += utf8_paths[i];
    }
    sendToProcessor(vstmsg::kPrefetch, [&](IAttributeList* attrs) {
        vstmsg::setStringAttr(attrs, "paths", joined);
    });
}

void CratesiftController::requestRender() {
    if (current_source_path_.empty()) return;
    const vstmsg::WireParams wire = buildWire();
    std::string signature = current_source_path_;
    signature.append(reinterpret_cast<const char*>(&wire), sizeof(wire));
    {
        std::lock_guard<std::mutex> lock(render_mutex_);
        if (signature == last_render_request_signature_) return;
        last_render_request_signature_ = signature;
    }
    const int64_t gen = static_cast<int64_t>(render_generation_.load());
    sendToProcessor(vstmsg::kRender, [&](IAttributeList* attrs) {
        vstmsg::setStringAttr(attrs, "path", current_source_path_);
        vstmsg::setBinaryAttr(attrs, "params", &wire, sizeof(wire));
        vstmsg::setIntAttr(attrs, "gen", gen);
    });
}

std::string CratesiftController::renderedPathFor(const std::string& original_path) {
    std::lock_guard<std::mutex> lock(render_mutex_);
    auto it = rendered_paths_.find(original_path);
    return it == rendered_paths_.end() ? std::string() : it->second;
}

uint32_t CratesiftController::selectedSnapshotIndex() const {
    auto snap = snapshot();
    if (!snap || !snap->valid()) return 0xFFFFFFFFu;
    return snap->findIndexById(session_.selected_sample_id);
}

void CratesiftController::toggleFavorite(uint32_t snapshot_index) {
    auto snap = snapshot();
    if (!snap || !snap->valid() || snapshot_index >= snap->sampleCount()) return;
    const uint32_t id = snap->sampleId(snapshot_index);
    const bool next = !snap->isFavorite(snapshot_index);
    AnalysisEngine* engine = analysisEngine();
    if (engine && engine->setFavorite(static_cast<int64_t>(id), next)) {
        engine->markIndexDirty();
    }
}

void CratesiftController::setCategoryOverride(uint32_t snapshot_index, uint16_t category_id,
                                              uint8_t sample_type) {
    auto snap = snapshot();
    if (!snap || !snap->valid() || snapshot_index >= snap->sampleCount()) return;
    const uint32_t id = snap->sampleId(snapshot_index);
    AnalysisEngine* engine = analysisEngine();
    if (engine && engine->setUserCategory(static_cast<int64_t>(id), category_id, sample_type)) {
        engine->markIndexDirty();
        setStatus(std::string("Category overridden: ") + categoryFullName(category_id));
    }
}

tresult PLUGIN_API CratesiftController::notify(IMessage* message) {
    if (!message) return kResultFalse;
    const char* id = message->getMessageID();
    if (!id) return kResultFalse;
    IAttributeList* attrs = message->getAttributes();
    if (std::strcmp(id, vstmsg::kDawInfo) == 0) {
        double bpm = 120.0, time = 0.0;
        int64_t playing = 0, valid = 0;
        if (vstmsg::getFloatAttr(attrs, "bpm", bpm)) daw_bpm_.store(bpm);
        if (vstmsg::getFloatAttr(attrs, "time", time)) daw_time_.store(time);
        if (vstmsg::getIntAttr(attrs, "playing", playing)) daw_playing_.store(playing != 0 ? 1 : 0);
        if (vstmsg::getIntAttr(attrs, "tempo_valid", valid)) daw_tempo_valid_.store(valid != 0 ? 1 : 0);
        return kResultOk;
    }
    if (std::strcmp(id, vstmsg::kRenderDone) == 0) {
        std::string src, out;
        int64_t ok = 0, gen = 0;
        vstmsg::getStringAttr(attrs, "src", src);
        vstmsg::getStringAttr(attrs, "out", out);
        vstmsg::getIntAttr(attrs, "ok", ok);
        vstmsg::getIntAttr(attrs, "gen", gen);
        if (ok != 0 && !out.empty() &&
            static_cast<uint64_t>(gen) == render_generation_.load()) {
            std::lock_guard<std::mutex> lock(render_mutex_);
            rendered_paths_[src] = out;
        }
        return kResultOk;
    }
    return kResultFalse;
}

tresult PLUGIN_API CratesiftController::getState(IBStream* state) {
    if (!state) return kResultFalse;
    PersistedProjectState p;
    const PreviewParams& pp = session_.preview;
    p.trim_start_frame = pp.trim_start_frame;
    p.trim_end_frame = pp.trim_end_frame;
    p.fade_in_frames = pp.fade_in_frames;
    p.fade_out_frames = pp.fade_out_frames;
    p.pitch_semitones = pp.pitch_semitones;
    p.gain_linear = pp.gain_linear;
    p.loop = pp.loop_enabled ? 1 : 0;
    p.reverse = pp.reverse_enabled ? 1 : 0;
    p.mono = pp.mono_enabled ? 1 : 0;
    p.tempo_sync_mode = static_cast<int32_t>(pp.tempo_sync_mode);
    p.quantize_grid_beats = pp.quantize_grid_beats;
    p.key_sync = pp.key_sync ? 1 : 0;
    p.quantize_start = pp.quantize_start ? 1 : 0;
    p.clean_mode = pp.stretch_clean_mode ? 1 : 0;
    p.project_key = pp.project_key;
    p.selected_sample_id = session_.selected_sample_id;
    p.window_width = session_.window_width;
    p.window_height = session_.window_height;
    int32 written = 0;
    return state->write(&p, sizeof(p), &written) == kResultOk && written == sizeof(p)
               ? kResultOk
               : kResultFalse;
}

tresult PLUGIN_API CratesiftController::setState(IBStream* state) {
    if (!state) return kResultFalse;
    PersistedProjectState p;
    int32 bytes_read = 0;
    if (state->read(&p, sizeof(p), &bytes_read) != kResultOk || bytes_read != sizeof(p)) {
        return kResultFalse;
    }
    if (p.magic != 0x43525053u) return kResultFalse;
    PreviewParams& pp = session_.preview;
    pp.trim_start_frame = p.trim_start_frame;
    pp.trim_end_frame = p.trim_end_frame;
    pp.fade_in_frames = std::clamp<uint32_t>(p.fade_in_frames, 0, 10'000'000);
    pp.fade_out_frames = std::clamp<uint32_t>(p.fade_out_frames, 0, 10'000'000);
    pp.pitch_semitones = std::clamp(p.pitch_semitones, -12.0f, 12.0f);
    pp.gain_linear = std::clamp(p.gain_linear, 0.0f, 16.0f);
    pp.loop_enabled = p.loop != 0;
    pp.reverse_enabled = p.reverse != 0;
    pp.mono_enabled = p.mono != 0;
    pp.tempo_sync_mode = static_cast<TempoSyncMode>(std::clamp(p.tempo_sync_mode, 0, 2));
    pp.quantize_grid_beats = std::max(1, p.quantize_grid_beats);
    pp.key_sync = p.key_sync != 0;
    pp.quantize_start = p.quantize_start != 0;
    pp.stretch_clean_mode = p.clean_mode != 0;
    pp.project_key = std::clamp(p.project_key, 0, 11);
    session_.selected_sample_id = p.selected_sample_id;
    session_.window_width = std::clamp(p.window_width, 800.0f, 3000.0f);
    session_.window_height = std::clamp(p.window_height, 520.0f, 2000.0f);
    invalidateProcessedRenders();
    pushSessionToParameters();
    return kResultOk;
}

tresult PLUGIN_API CratesiftController::setComponentState(IBStream* state) {
    if (!state) return kResultFalse;
    vstmsg::DspState dsp;
    int32 bytes_read = 0;
    if (state->read(&dsp, sizeof(dsp), &bytes_read) != kResultOk || bytes_read != sizeof(dsp)) {
        return kResultFalse;
    }
    if (dsp.magic != 0x43524154u) return kResultFalse;
    PreviewParams& p = session_.preview;
    p.pitch_semitones = std::clamp(dsp.pitch_semitones, -12.0f, 12.0f);
    p.gain_linear = std::clamp(dsp.gain_linear, 0.0f, 16.0f);
    p.loop_enabled = dsp.loop != 0;
    p.reverse_enabled = dsp.reverse != 0;
    p.mono_enabled = dsp.mono != 0;
    p.tempo_sync_mode = static_cast<TempoSyncMode>(std::clamp(dsp.tempo_sync_mode, 0, 2));
    p.key_sync = dsp.key_sync != 0;
    p.quantize_start = dsp.quantize != 0;
    p.stretch_clean_mode = dsp.clean_mode != 0;
    p.project_key = std::clamp(dsp.project_key, 0, 11);
    invalidateProcessedRenders();
    pushSessionToParameters();
    return kResultOk;
}

} // namespace cratesift::vst
