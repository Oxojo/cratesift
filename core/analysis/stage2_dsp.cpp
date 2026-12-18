#include "core/analysis/stage2_dsp.hpp"

#include <pffft/pffft.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace cratesift {

namespace {

constexpr int kFftSize = 1024;
constexpr int kHopSize = 256;
constexpr int kKeyFftSize = 4096;
constexpr int kKeyHopSize = 2048;

std::vector<float> makeHann(int n) {
    std::vector<float> w(static_cast<size_t>(n));
    const double two_pi = 6.283185307179586;
    for (int i = 0; i < n; ++i) {
        w[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(two_pi * i / (n - 1)));
    }
    return w;
}

float monoAt(const AudioBuffer& buffer, uint32_t frame) {
    if (buffer.frames == 0) return 0.0f;
    if (frame >= buffer.frames) frame = buffer.frames - 1;
    const float l = buffer.channelData(0)[frame];
    if (buffer.channels <= 1) return l;
    return 0.5f * (l + buffer.channelData(1)[frame]);
}

double meanOf(const std::vector<float>& v) {
    if (v.empty()) return 0.0;
    double sum = 0.0;
    for (float x : v) sum += x;
    return sum / static_cast<double>(v.size());
}

} // namespace

void Stage2Analyzer::computePeaks(const AudioBuffer& buffer, std::array<PeakPair, kPeakCount>& out) {
    out.fill(PeakPair{0, 0});
    if (buffer.frames == 0 || buffer.channels == 0) return;
    const uint32_t frames = buffer.frames;
    const double frames_per_peak = static_cast<double>(frames) / static_cast<double>(kPeakCount);
    for (uint32_t p = 0; p < kPeakCount; ++p) {
        uint32_t begin = static_cast<uint32_t>(std::floor(p * frames_per_peak));
        uint32_t end = static_cast<uint32_t>(std::floor((p + 1) * frames_per_peak));
        if (end <= begin) end = begin + 1;
        if (end > frames) end = frames;
        if (begin >= frames) begin = frames - 1;
        float mn = 1e9f, mx = -1e9f;
        // Sample at least every frame for short ranges; subsample very long ranges to stay fast.
        uint32_t step = 1;
        if (end - begin > 4096) step = (end - begin) / 2048;
        for (uint32_t i = begin; i < end; i += step) {
            const float s = monoAt(buffer, i);
            if (s < mn) mn = s;
            if (s > mx) mx = s;
        }
        if (mn > mx) { mn = 0.0f; mx = 0.0f; }
        int lo = static_cast<int>(std::lround(std::clamp(mn, -1.0f, 1.0f) * 127.0f));
        int hi = static_cast<int>(std::lround(std::clamp(mx, -1.0f, 1.0f) * 127.0f));
        out[p].min = static_cast<int8_t>(std::clamp(lo, -127, 127));
        out[p].max = static_cast<int8_t>(std::clamp(hi, -127, 127));
    }
}

Stage2Result Stage2Analyzer::analyze(const AudioBuffer& buffer, const Stage1Result& stage1) {
    Stage2Result result;
    result.sample_rate = buffer.sample_rate;
    result.channels = buffer.channels;
    if (buffer.frames == 0 || buffer.sample_rate == 0) return result;

    const double sr = static_cast<double>(buffer.sample_rate);
    const uint32_t logical_frames = buffer.total_frames > 0 ? buffer.total_frames : buffer.frames;
    result.duration_ms = static_cast<uint32_t>(std::llround(static_cast<double>(logical_frames) * 1000.0 / sr));
    computePeaks(buffer, result.peaks);

    // Head: first 10 seconds max.
    const uint32_t head_frames = std::min<uint32_t>(buffer.frames, static_cast<uint32_t>(sr * 10.0));
    std::vector<float> mono(head_frames);
    for (uint32_t i = 0; i < head_frames; ++i) mono[i] = monoAt(buffer, i);

    // Silence trim threshold -60 dB.
    constexpr float kSilenceThreshold = 0.001f;
    uint32_t first_non_silent = 0, last_non_silent = 0;
    bool any = false;
    for (uint32_t i = 0; i < head_frames; ++i) {
        if (std::fabs(mono[i]) > kSilenceThreshold) {
            if (!any) { first_non_silent = i; any = true; }
            last_non_silent = i;
        }
    }
    uint32_t effective_frames = any ? (last_non_silent - first_non_silent + 1) : 0;
    result.effective_duration_ms = static_cast<uint32_t>(std::llround(effective_frames * 1000.0 / sr));
    if (result.effective_duration_ms == 0 && result.duration_ms > 0) result.effective_duration_ms = result.duration_ms;

    // ---------------------------------------------------------------------
    // Spectral flux onset envelope (PFFFT, 1024 / 256)
    // ---------------------------------------------------------------------
    PFFFT_Setup* fft = pffft_new_setup(kFftSize, PFFFT_REAL);
    float* fft_in = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
    float* fft_out = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
    float* fft_work = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kFftSize));
    std::vector<float> window = makeHann(kFftSize);
    std::vector<float> prev_mag(kFftSize / 2 + 1, 0.0f);
    std::vector<float> mag(kFftSize / 2 + 1, 0.0f);
    std::vector<float> flux;
    double brightness_sum = 0.0;
    double brightness_weight = 0.0;
    if (fft && fft_in && fft_out && fft_work) {
        const uint32_t start_frame = any ? (first_non_silent > static_cast<uint32_t>(kHopSize) ? first_non_silent - kHopSize : 0) : 0;
        const uint32_t usable = head_frames > start_frame ? head_frames - start_frame : 0;
        const uint32_t num_windows = usable >= kFftSize ? (usable - kFftSize) / kHopSize + 1 : 0;
        flux.assign(num_windows, 0.0f);
        for (uint32_t w = 0; w < num_windows; ++w) {
            const uint32_t offset = start_frame + w * kHopSize;
            for (int i = 0; i < kFftSize; ++i) {
                const uint32_t idx = offset + static_cast<uint32_t>(i);
                const float s = idx < head_frames ? mono[idx] : 0.0f;
                fft_in[i] = s * window[static_cast<size_t>(i)];
            }
            pffft_transform_ordered(fft, fft_in, fft_out, fft_work, PFFFT_FORWARD);
            float sum_flux = 0.0f;
            double frame_mag_sum = 0.0;
            double frame_centroid_sum = 0.0;
            for (int k = 1; k < kFftSize / 2; ++k) {
                const float re = fft_out[2 * k];
                const float im = fft_out[2 * k + 1];
                const float m = std::sqrt(re * re + im * im);
                mag[static_cast<size_t>(k)] = m;
                const float diff = m - prev_mag[static_cast<size_t>(k)];
                if (diff > 0.0f) sum_flux += diff;
                frame_mag_sum += m;
                frame_centroid_sum += m * (static_cast<double>(k) * sr / kFftSize);
            }
            const uint32_t min_prev = kFftSize / 2;
            for (int k = 1; k < kFftSize / 2; ++k) prev_mag[static_cast<size_t>(k)] = mag[static_cast<size_t>(k)];
            (void)min_prev;
            flux[w] = sum_flux;
            if (frame_mag_sum > 1e-9) {
                brightness_sum += frame_centroid_sum / frame_mag_sum;
                brightness_weight += 1.0;
            }
        }
        result.brightness = brightness_weight > 0.0
                                ? std::clamp((brightness_sum / brightness_weight) / (sr * 0.5), 0.0, 1.0)
                                : 0.0;
    }
    if (fft) pffft_destroy_setup(fft);
    if (fft_in) pffft_aligned_free(fft_in);
    if (fft_out) pffft_aligned_free(fft_out);
    if (fft_work) pffft_aligned_free(fft_work);

    // Onset peak picking.
    if (!flux.empty()) {
        const double mean = meanOf(flux);
        double var = 0.0;
        for (float x : flux) var += (x - mean) * (x - mean);
        var /= static_cast<double>(flux.size());
        const double stddev = std::sqrt(var);
        const float threshold = static_cast<float>(mean + 1.25 * stddev);
        const size_t min_gap = std::max<size_t>(1, static_cast<size_t>(std::llround(0.05 * sr / kHopSize)));
        size_t last_peak = std::numeric_limits<size_t>::max();
        for (size_t i = 1; i + 1 < flux.size(); ++i) {
            if (flux[i] > threshold && flux[i] >= flux[i - 1] && flux[i] >= flux[i + 1]) {
                if (last_peak == std::numeric_limits<size_t>::max() || i - last_peak >= min_gap) {
                    ++result.onset_count;
                    last_peak = i;
                }
            }
        }

        // ACF BPM estimation over 60..200 BPM.
        const double hop_rate = sr / static_cast<double>(kHopSize); // envelope frames per second
        const int min_lag = std::max(1, static_cast<int>(std::floor(60.0 / 200.0 * hop_rate)));
        const int max_lag = std::max(min_lag + 1, static_cast<int>(std::ceil(60.0 / 60.0 * hop_rate)));
        const int n = static_cast<int>(flux.size());
        if (n > max_lag + 4 && result.onset_count >= 1) {
            double energy0 = 0.0;
            for (float x : flux) energy0 += static_cast<double>(x - mean) * (x - mean);
            double best_corr = 0.0;
            int best_lag = 0;
            if (energy0 > 1e-12) {
                for (int lag = min_lag; lag <= max_lag && lag < n; ++lag) {
                    double num = 0.0;
                    double denom_a = 0.0, denom_b = 0.0;
                    for (int i = 0; i + lag < n; ++i) {
                        const double a = flux[static_cast<size_t>(i)] - mean;
                        const double b = flux[static_cast<size_t>(i + lag)] - mean;
                        num += a * b;
                        denom_a += a * a;
                        denom_b += b * b;
                    }
                    const double denom = std::sqrt(denom_a * denom_b);
                    const double corr = denom > 1e-12 ? num / denom : 0.0;
                    if (corr > best_corr) {
                        best_corr = corr;
                        best_lag = lag;
                    }
                }
            }
            if (best_lag > 0 && best_corr > 0.12) {
                double bpm = 60.0 * hop_rate / static_cast<double>(best_lag);
                while (bpm < 60.0) bpm *= 2.0;
                while (bpm > 200.0) bpm *= 0.5;
                result.has_bpm = true;
                result.bpm = bpm;
                result.periodicity = std::clamp(best_corr, 0.0, 1.0);
            }
        }
    }

    // ---------------------------------------------------------------------
    // Chroma + Krumhansl-Schmuckler key estimation
    // ---------------------------------------------------------------------
    {
        PFFFT_Setup* kfft = pffft_new_setup(kKeyFftSize, PFFFT_REAL);
        float* kin = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kKeyFftSize));
        float* kout = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kKeyFftSize));
        float* kwork = static_cast<float*>(pffft_aligned_malloc(sizeof(float) * kKeyFftSize));
        std::vector<float> kwindow = makeHann(kKeyFftSize);
        std::array<double, 12> chroma{};
        if (kfft && kin && kout && kwork) {
            const uint32_t start_frame = any ? first_non_silent : 0;
            const uint32_t usable = head_frames > start_frame ? head_frames - start_frame : 0;
            const uint32_t num_windows = usable >= kKeyFftSize ? (usable - kKeyFftSize) / kKeyHopSize + 1 : 1;
            for (uint32_t w = 0; w < num_windows; ++w) {
                const uint32_t offset = start_frame + w * kKeyHopSize;
                for (int i = 0; i < kKeyFftSize; ++i) {
                    const uint32_t idx = offset + static_cast<uint32_t>(i);
                    const float s = idx < head_frames ? mono[idx] : 0.0f;
                    kin[i] = s * kwindow[static_cast<size_t>(i)];
                }
                pffft_transform_ordered(kfft, kin, kout, kwork, PFFFT_FORWARD);
                for (int k = 1; k < kKeyFftSize / 2; ++k) {
                    const float re = kout[2 * k];
                    const float im = kout[2 * k + 1];
                    const double mag = std::sqrt(static_cast<double>(re) * re + static_cast<double>(im) * im);
                    const double freq = static_cast<double>(k) * sr / kKeyFftSize;
                    if (freq < 55.0 || freq > 2500.0) continue;
                    const double midi = 69.0 + 12.0 * std::log2(freq / 440.0);
                    const int note = static_cast<int>(std::llround(midi));
                    const int pitch_class = ((note % 12) + 12) % 12;
                    chroma[static_cast<size_t>(pitch_class)] += mag * mag;
                }
            }
        }
        if (kfft) pffft_destroy_setup(kfft);
        if (kin) pffft_aligned_free(kin);
        if (kout) pffft_aligned_free(kout);
        if (kwork) pffft_aligned_free(kwork);

        double sum = 0.0;
        for (double v : chroma) sum += v;
        if (sum > 1e-12) {
            for (double& v : chroma) v /= sum;
            static constexpr double kMajor[12] = {6.35, 2.23, 3.48, 2.33, 4.38, 4.09,
                                                  2.52, 5.19, 2.39, 3.66, 2.29, 2.88};
            static constexpr double kMinor[12] = {6.33, 2.68, 3.52, 5.38, 2.60, 3.53,
                                                  2.54, 4.75, 3.98, 2.69, 3.34, 3.17};
            auto pearson_rotated = [&](const double* profile, int tonic) -> double {
                double mx = 0.0, my = 0.0;
                double px[12], py[12];
                for (int i = 0; i < 12; ++i) {
                    px[i] = chroma[static_cast<size_t>((i + tonic) % 12)];
                    py[i] = profile[i];
                    mx += px[i];
                    my += py[i];
                }
                mx /= 12.0; my /= 12.0;
                double num = 0.0, dx = 0.0, dy = 0.0;
                for (int i = 0; i < 12; ++i) {
                    const double a = px[i] - mx;
                    const double b = py[i] - my;
                    num += a * b; dx += a * a; dy += b * b;
                }
                const double denom = std::sqrt(dx * dy);
                return denom > 1e-15 ? num / denom : 0.0;
            };
            double best_r = -2.0;
            int best_key = -1, best_scale = 0;
            for (int tonic = 0; tonic < 12; ++tonic) {
                double r_major = pearson_rotated(kMajor, tonic);
                if (r_major > best_r) { best_r = r_major; best_key = tonic; best_scale = 1; }
                double r_minor = pearson_rotated(kMinor, tonic);
                if (r_minor > best_r) { best_r = r_minor; best_key = tonic; best_scale = 2; }
            }
            result.key_correlation = best_r;
            if (best_key >= 0 && best_r >= 0.55) {
                result.key_index = best_key;
                result.scale_mode = static_cast<uint8_t>(best_scale);
            }
        }
    }

    // If DSP could not determine BPM/key, inherit Stage 1 metadata.
    if (!result.has_bpm && stage1.has_bpm) {
        result.has_bpm = true;
        result.bpm = stage1.bpm;
    }
    if (result.key_index < 0 && stage1.key_index >= 0) {
        result.key_index = stage1.key_index;
        result.scale_mode = static_cast<uint8_t>(stage1.scale_mode);
    }
    if (!result.has_bpm && stage1.has_bpm) result.bpm = stage1.bpm;

    // ---------------------------------------------------------------------
    // One-Shot vs Loop decision
    // ---------------------------------------------------------------------
    using enum SampleType;
    if (stage1.chunk.has_acid && stage1.chunk.acid_loop) {
        result.suggested_type = static_cast<uint8_t>(Loop);
        result.type_confidence = 0.95;
    } else if (result.effective_duration_ms < 1800 && result.onset_count <= 2) {
        result.suggested_type = static_cast<uint8_t>(OneShot);
        result.type_confidence = 0.85;
    } else {
        bool bar_match = false;
        if (result.effective_duration_ms >= 2000 && result.has_bpm && result.bpm > 1.0 &&
            result.periodicity >= 0.45) {
            for (int bars : {1, 2, 4, 8}) {
                const double bar_ms = bars * 4.0 * 60000.0 / result.bpm;
                const double dur = static_cast<double>(result.effective_duration_ms);
                const double dur_full = static_cast<double>(result.duration_ms);
                const double rel = std::fabs(dur - bar_ms) / bar_ms;
                const double rel_full = std::fabs(dur_full - bar_ms) / bar_ms;
                if (rel <= 0.03 || rel_full <= 0.03) { bar_match = true; break; }
            }
        }
        if (bar_match) {
            result.suggested_type = static_cast<uint8_t>(Loop);
            result.type_confidence = std::clamp(0.55 + result.periodicity * 0.4, 0.55, 0.95);
        } else if (stage1.type_hint != Unknown) {
            result.suggested_type = static_cast<uint8_t>(stage1.type_hint);
            result.type_confidence = std::clamp(0.45 + stage1.type_confidence * 0.35, 0.45, 0.85);
        } else if (result.effective_duration_ms < 3500) {
            result.suggested_type = static_cast<uint8_t>(OneShot);
            result.type_confidence = 0.55;
        } else {
            result.suggested_type = static_cast<uint8_t>(Loop);
            result.type_confidence = 0.55;
        }
    }
    return result;
}

} // namespace cratesift
