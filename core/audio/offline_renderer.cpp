#include "core/audio/offline_renderer.hpp"

#include "core/common/music.hpp"
#include "core/common/paths.hpp"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <dr_wav.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace cratesift {

namespace fs = std::filesystem;

namespace {

float readL(const AudioBuffer& b, uint32_t frame) {
    return b.channelData(0)[frame];
}
float readR(const AudioBuffer& b, uint32_t frame) {
    return b.channels > 1 ? b.channelData(1)[frame] : b.channelData(0)[frame];
}

float hermite(const std::vector<float>& buf, double pos) {
    if (buf.empty()) return 0.0f;
    const int n = static_cast<int>(buf.size());
    int i = static_cast<int>(std::floor(pos));
    float f = static_cast<float>(pos - i);
    auto at = [&](int idx) -> float {
        if (idx < 0) idx = 0;
        if (idx >= n) idx = n - 1;
        return buf[static_cast<size_t>(idx)];
    };
    const float y0 = at(i - 1), y1 = at(i), y2 = at(i + 1), y3 = at(i + 2);
    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * f + c2) * f + c1) * f + c0;
}

} // namespace

bool OfflineRenderer::renderToWav(const AudioBuffer& buffer, const OfflineRenderSpec& spec,
                                  const fs::path& out_path, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    if (buffer.frames == 0 || buffer.channels == 0 || buffer.sample_rate == 0) {
        return fail("empty audio buffer");
    }
    const PreviewParams& p = spec.params;
    uint32_t start = std::min<uint32_t>(p.trim_start_frame, buffer.frames);
    uint32_t end = p.trim_end_frame == 0 ? buffer.frames : std::min<uint32_t>(p.trim_end_frame, buffer.frames);
    if (end <= start) return fail("empty trim region");
    const uint32_t length = end - start;
    const double sr = static_cast<double>(buffer.sample_rate);
    const double speed = std::clamp(spec.tempo_ratio > 0.0 ? spec.tempo_ratio : 1.0, 0.25, 4.0);
    double pitch = p.pitch_semitones;
    if (p.key_sync && spec.sample_key >= 0 && p.project_key >= 0) {
        pitch += static_cast<double>(shortestKeyDelta(spec.sample_key, p.project_key));
    }
    pitch = std::clamp(pitch, -24.0, 24.0);
    const bool clean_stretch = p.stretch_clean_mode &&
                               (std::fabs(speed - 1.0) > 1e-4 || std::fabs(pitch) > 1e-4);
    const bool repitch = !p.stretch_clean_mode && (std::fabs(speed - 1.0) > 1e-4 || std::fabs(pitch) > 1e-4);

    // Build trimmed stereo input (reverse applied here).
    std::vector<float> in_l(length), in_r(length);
    for (uint32_t i = 0; i < length; ++i) {
        const uint32_t src = p.reverse_enabled ? (end - 1 - i) : (start + i);
        float l = readL(buffer, src);
        float r = readR(buffer, src);
        if (p.mono_enabled) l = r = 0.5f * (l + r);
        in_l[i] = l;
        in_r[i] = r;
    }

    std::vector<float> out_l, out_r;
    if (clean_stretch) {
        uint64_t out_frames = static_cast<uint64_t>(std::llround(static_cast<double>(length) / speed));
        if (out_frames < 1) out_frames = 1;
        out_l.assign(static_cast<size_t>(out_frames), 0.0f);
        out_r.assign(static_cast<size_t>(out_frames), 0.0f);
        signalsmith::stretch::SignalsmithStretch<float> stretch;
        stretch.presetDefault(2, static_cast<float>(sr));
        stretch.setTransposeSemitones(static_cast<float>(pitch));
        stretch.reset();
        const int latency = std::max(0, stretch.outputLatency());
        const size_t total_out = static_cast<size_t>(out_frames) + static_cast<size_t>(latency) + 8;
        std::vector<float> proc_l(total_out, 0.0f), proc_r(total_out, 0.0f);
        float* in_ptrs[2] = {in_l.data(), in_r.data()};
        float* out_ptrs[2] = {proc_l.data(), proc_r.data()};
        stretch.process(in_ptrs, static_cast<int>(length), out_ptrs, static_cast<int>(total_out));
        // Output latency samples are pre-roll; trim them from the front.
        for (size_t i = 0; i < static_cast<size_t>(out_frames); ++i) {
            const size_t idx = i + static_cast<size_t>(latency);
            out_l[i] = idx < proc_l.size() ? proc_l[idx] : 0.0f;
            out_r[i] = idx < proc_r.size() ? proc_r[idx] : 0.0f;
        }
    } else if (repitch) {
        const double increment = speed * std::pow(2.0, pitch / 12.0);
        const size_t out_frames = std::max<size_t>(1, static_cast<size_t>(std::floor(length / increment)));
        out_l.resize(out_frames);
        out_r.resize(out_frames);
        for (size_t i = 0; i < out_frames; ++i) {
            const double pos = i * increment;
            out_l[i] = hermite(in_l, pos);
            out_r[i] = hermite(in_r, pos);
        }
    } else {
        out_l = in_l;
        out_r = in_r;
    }

    // Apply gain and fades after processing.
    const size_t frames = out_l.size();
    const float gain = p.gain_linear;
    const size_t fade_in = std::min<size_t>(p.fade_in_frames, frames);
    const size_t fade_out = std::min<size_t>(p.fade_out_frames, frames);
    for (size_t i = 0; i < frames; ++i) {
        float env = gain;
        if (fade_in > 0 && i < fade_in) env *= static_cast<float>(i) / static_cast<float>(fade_in);
        if (fade_out > 0 && i >= frames - fade_out) {
            env *= static_cast<float>(frames - i) / static_cast<float>(fade_out);
        }
        out_l[i] *= env;
        out_r[i] *= env;
    }

    const uint32_t out_channels = p.mono_enabled ? 1u : 2u;
    std::vector<float> interleaved;
    interleaved.reserve(frames * out_channels);
    for (size_t i = 0; i < frames; ++i) {
        if (out_channels == 1) {
            interleaved.push_back(0.5f * (out_l[i] + out_r[i]));
        } else {
            interleaved.push_back(out_l[i]);
            interleaved.push_back(out_r[i]);
        }
    }

    drwav_data_format format{};
    format.container = drwav_container_riff;
    format.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    format.channels = out_channels;
    format.sampleRate = buffer.sample_rate;
    format.bitsPerSample = 32;

    drwav wav{};
    void* encoded = nullptr;
    size_t encoded_size = 0;
    if (!drwav_init_memory_write_sequential_pcm_frames(&wav, &encoded, &encoded_size, &format,
                                                       static_cast<drwav_uint64>(frames), nullptr)) {
        return fail("failed to initialise WAV writer");
    }
    drwav_uint64 written = drwav_write_pcm_frames(&wav, static_cast<drwav_uint64>(frames), interleaved.data());
    drwav_result uninit_result = drwav_uninit(&wav);
    bool ok = written == frames && uninit_result == DRWAV_SUCCESS && encoded && encoded_size > 0;
    if (ok) {
        ok = writeFileAtomic(out_path, encoded, encoded_size);
        if (!ok) fail("failed to write WAV file");
    } else {
        fail("failed to encode WAV");
    }
    if (encoded) drwav_free(encoded, nullptr);
    return ok;
}

fs::path OfflineRenderer::makeRenderPath(const fs::path& original_path, const OfflineRenderSpec& spec,
                                         uint32_t sample_rate, const fs::path& cache_directory) {
    const uint64_t base = hashPreviewParams(spec.params, spec.tempo_ratio, sample_rate);
    uint64_t extra = static_cast<uint64_t>(spec.sample_key + 2) * 0x9E3779B97F4A7C15ull;
    if (spec.params.key_sync && spec.sample_key >= 0) extra ^= hashBytes64(&spec.params.project_key, sizeof(spec.params.project_key));
    const uint64_t hash = base ^ extra;
    char hex[24];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
    std::string stem = utf8FromPath(original_path.stem());
    // Keep file names filesystem-safe.
    for (char& c : stem) {
        if (c == '<' || c == '>' || c == ':' || c == '"' || c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') c = '_';
        if (static_cast<unsigned char>(c) < 32) c = '_';
    }
    if (stem.size() > 64) stem.resize(64);
    return cache_directory / (stem + "_" + hex + ".wav");
}

void OfflineRenderer::pruneCache(const fs::path& cache_directory, uint64_t max_bytes) {
    std::error_code ec;
    if (!fs::exists(cache_directory, ec)) return;
    struct Entry {
        fs::path path;
        uint64_t size;
        fs::file_time_type mtime;
    };
    std::vector<Entry> entries;
    uint64_t total = 0;
    for (const auto& de : fs::directory_iterator(cache_directory, ec)) {
        if (ec) break;
        if (!de.is_regular_file(ec)) continue;
        const uint64_t size = static_cast<uint64_t>(de.file_size(ec));
        entries.push_back(Entry{de.path(), size, de.last_write_time(ec)});
        total += size;
    }
    if (total <= max_bytes) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.mtime < b.mtime; });
    for (const auto& e : entries) {
        if (total <= max_bytes) break;
        std::error_code rm_ec;
        if (fs::remove(e.path, rm_ec)) total -= std::min(total, e.size);
    }
}

} // namespace cratesift
