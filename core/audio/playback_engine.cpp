#include "core/audio/playback_engine.hpp"

#include "core/common/music.hpp"

#include <algorithm>
#include <cmath>

namespace cratesift {

PlaybackEngine::PlaybackEngine() = default;
PlaybackEngine::~PlaybackEngine() = default;

void PlaybackEngine::prepare(double sample_rate, uint32_t max_block_frames) {
    sample_rate_ = sample_rate > 0.0 ? sample_rate : 48000.0;
    max_block_ = std::clamp<uint32_t>(max_block_frames, 64, 8192);
    const size_t in_cap = static_cast<size_t>(max_block_) * 4 + 64;
    const size_t out_cap = static_cast<size_t>(max_block_) + 64;
    stretch_in_l_.assign(in_cap, 0.0f);
    stretch_in_r_.assign(in_cap, 0.0f);
    stretch_out_l_.assign(out_cap, 0.0f);
    stretch_out_r_.assign(out_cap, 0.0f);

    stretch_.presetDefault(2, static_cast<float>(sample_rate_));
    // Pre-warm internal buffers on the calling (non-audio) thread.
    float* in_ptrs[2] = {stretch_in_l_.data(), stretch_in_r_.data()};
    float* out_ptrs[2] = {stretch_out_l_.data(), stretch_out_r_.data()};
    const int warm = static_cast<int>(std::min<size_t>(out_cap, 256));
    stretch_.process(in_ptrs, warm, out_ptrs, warm);
    stretch_.reset();
    last_transpose_ = 1e9;
    prepared_ = true;
}

bool PlaybackEngine::pushCommand(AudioCommand&& command) {
    return commands_.try_enqueue(std::move(command));
}

void PlaybackEngine::drainGarbage() {
    std::shared_ptr<const AudioBuffer> buffer;
    while (garbage_queue_.try_dequeue(buffer)) {
        buffer.reset();
    }
}

void PlaybackEngine::flushPendingRetire() {
    if (pending_retire_) {
        if (garbage_queue_.try_enqueue(std::move(pending_retire_))) {
            pending_retire_.reset();
        }
    }
}

void PlaybackEngine::retireBuffer(std::shared_ptr<const AudioBuffer>&& buffer) {
    if (!buffer) return;
    flushPendingRetire();
    if (!garbage_queue_.try_enqueue(std::move(buffer))) {
        // Extremely unlikely (loader thread stalled for >512 buffer switches).
        // Keep it alive until the next process call instead of freeing on audio thread.
        pending_retire_ = std::move(buffer);
    }
}

void PlaybackEngine::reset() {
    // Non-audio thread call (e.g. setActive(false)).
    playing_ = false;
    stopping_ = false;
    stop_remaining_ = -1;
    quantize_countdown_ = 0;
    pending_quantize_ = false;
    position_ = 0.0;
    buffer_.reset();
    pending_retire_.reset();
    last_transpose_ = 1e9;
    fade_in_pos_ = 0;
    stretch_in_fraction_ = 0.0;
    AudioCommand ignored;
    while (commands_.try_dequeue(ignored)) {
        ignored.buffer.reset();
    }
    drainGarbage();
}

void PlaybackEngine::finishPlayback() {
    playing_ = false;
    stopping_ = false;
    stop_remaining_ = -1;
    if (buffer_) retireBuffer(std::move(buffer_));
}

void PlaybackEngine::handleCommands() {
    AudioCommand cmd;
    while (commands_.try_dequeue(cmd)) {
        switch (cmd.type) {
            case AudioCmdType::LoadAndPlay: {
                if (buffer_) retireBuffer(std::move(buffer_));
                buffer_ = std::move(cmd.buffer);
                params_ = cmd.params;
                sample_bpm_ = cmd.sample_bpm;
                sample_key_ = cmd.sample_key;
                sample_is_loop_ = cmd.sample_is_loop;
                position_ = 0.0;
                fade_in_pos_ = 0;
                stop_remaining_ = -1;
                stopping_ = false;
                stretch_in_fraction_ = 0.0;
                last_transpose_ = 1e9;
                quantize_countdown_ = 0;
                pending_quantize_ = params_.quantize_start;
                playing_ = buffer_ && buffer_->frames > 0;
                if (prepared_ && playing_) {
                    stretch_.reset();
                }
                break;
            }
            case AudioCmdType::UpdateParams: {
                params_ = cmd.params;
                sample_bpm_ = cmd.sample_bpm;
                sample_key_ = cmd.sample_key;
                sample_is_loop_ = cmd.sample_is_loop;
                last_transpose_ = 1e9;
                if (buffer_) {
                    uint32_t start = std::min<uint32_t>(params_.trim_start_frame, buffer_->frames);
                    uint32_t end = params_.trim_end_frame == 0 ? buffer_->frames
                                                               : std::min<uint32_t>(params_.trim_end_frame, buffer_->frames);
                    if (end > start) {
                        double length = static_cast<double>(end - start);
                        if (position_ >= length) position_ = params_.loop_enabled ? 0.0 : std::max(0.0, length - 1.0);
                    }
                }
                break;
            }
            case AudioCmdType::Stop: {
                if (playing_ && !stopping_) {
                    stopping_ = true;
                    stop_remaining_ = static_cast<int32_t>(std::max<uint32_t>(1, params_.fade_out_frames));
                }
                break;
            }
            case AudioCmdType::Seek: {
                if (buffer_) {
                    uint32_t start = std::min<uint32_t>(params_.trim_start_frame, buffer_->frames);
                    uint32_t end = params_.trim_end_frame == 0 ? buffer_->frames
                                                               : std::min<uint32_t>(params_.trim_end_frame, buffer_->frames);
                    if (end > start) {
                        uint32_t target = cmd.seek_frame;
                        if (target < start) target = start;
                        if (target >= end) target = end - 1;
                        position_ = static_cast<double>(target - start);
                    }
                    fade_in_pos_ = 0;
                    stopping_ = false;
                    stop_remaining_ = -1;
                    stretch_in_fraction_ = 0.0;
                    if (prepared_) stretch_.reset();
                    playing_ = buffer_->frames > 0;
                }
                break;
            }
        }
    }
}

double PlaybackEngine::effectiveSpeedRatio(const TransportInfo& transport) const {
    if (!buffer_ || sample_bpm_ <= 1e-6) return 1.0;
    if (!transport.has_context || transport.tempo_bpm <= 1e-3) return 1.0;
    const bool apply = params_.tempo_sync_mode == TempoSyncMode::On ||
                       (params_.tempo_sync_mode == TempoSyncMode::Auto && sample_is_loop_);
    if (!apply) return 1.0;
    double ratio = transport.tempo_bpm / sample_bpm_;
    if (ratio < 0.7071067811865476) ratio *= 2.0;
    else if (ratio > 1.4142135623730951) ratio *= 0.5;
    return std::clamp(ratio, 0.25, 4.0);
}

double PlaybackEngine::effectivePitchSemitones() const {
    double pitch = params_.pitch_semitones;
    if (params_.key_sync && sample_key_ >= 0 && params_.project_key >= 0) {
        pitch += static_cast<double>(shortestKeyDelta(sample_key_, params_.project_key));
    }
    return std::clamp(pitch, -24.0, 24.0);
}

float PlaybackEngine::readBufferFrame(uint32_t frame, uint32_t channel) const {
    if (!buffer_ || frame >= buffer_->frames) return 0.0f;
    const float l = buffer_->channelData(0)[frame];
    const float r = buffer_->channels > 1 ? buffer_->channelData(1)[frame] : l;
    if (params_.mono_enabled) return 0.5f * (l + r);
    return channel == 0 ? l : r;
}

float PlaybackEngine::readRelativeChannel(double relative_pos, uint32_t channel, uint32_t start,
                                          uint32_t end, uint32_t length) const {
    if (length == 0 || !buffer_) return 0.0f;
    const double abs_pos = params_.reverse_enabled ? (static_cast<double>(end - 1) - relative_pos)
                                                   : (static_cast<double>(start) + relative_pos);
    int base = static_cast<int>(std::floor(abs_pos));
    const float frac = static_cast<float>(abs_pos - static_cast<double>(base));
    auto sample_at = [&](int idx) -> float {
        if (params_.loop_enabled) {
            int rel = idx - static_cast<int>(start);
            const int len = static_cast<int>(length);
            rel %= len;
            if (rel < 0) rel += len;
            idx = static_cast<int>(start) + rel;
        } else {
            idx = std::clamp(idx, static_cast<int>(start), static_cast<int>(end) - 1);
        }
        return readBufferFrame(static_cast<uint32_t>(idx), channel);
    };
    const float y0 = sample_at(base - 1);
    const float y1 = sample_at(base);
    const float y2 = sample_at(base + 1);
    const float y3 = sample_at(base + 2);
    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * frac + c2) * frac + c1) * frac + c0;
}

void PlaybackEngine::process(float** outputs, int32_t num_output_channels, int32_t num_frames,
                             const TransportInfo& transport) {
    if (!outputs || num_output_channels <= 0 || num_frames <= 0) return;
    flushPendingRetire();
    handleCommands();
    if (!prepared_ || !playing_ || !buffer_) return;
    float* out_l = outputs[0];
    float* out_r = num_output_channels > 1 ? outputs[1] : nullptr;
    int32_t processed = 0;
    while (processed < num_frames && playing_) {
        const int32_t chunk = std::min<int32_t>(num_frames - processed, static_cast<int32_t>(max_block_));
        processSubBlock(out_l + processed, out_r ? out_r + processed : nullptr, chunk, transport);
        processed += chunk;
    }
    flushPendingRetire();
}

void PlaybackEngine::processSubBlock(float* out_l, float* out_r, int32_t frames,
                                     const TransportInfo& transport) {
    if (frames <= 0 || !buffer_ || !playing_) return;
    uint32_t start = params_.trim_start_frame;
    uint32_t end = params_.trim_end_frame;
    const uint32_t total = buffer_->frames;
    if (start >= total) start = 0;
    if (end == 0 || end > total) end = total;
    if (end <= start) {
        finishPlayback();
        return;
    }
    const uint32_t length = end - start;

    if (pending_quantize_) {
        pending_quantize_ = false;
        quantize_countdown_ = 0;
        if (params_.quantize_start && transport.has_context && transport.playing &&
            transport.tempo_bpm > 1e-3 && params_.quantize_grid_beats > 0) {
            const double grid = static_cast<double>(params_.quantize_grid_beats);
            double phase = std::fmod(transport.project_time_music, grid);
            if (phase < 0.0) phase += grid;
            double remaining_beats = grid - phase;
            if (remaining_beats <= 1e-4 || (grid - remaining_beats) <= 1e-4) remaining_beats = 0.0;
            double seconds = remaining_beats * 60.0 / transport.tempo_bpm;
            quantize_countdown_ = static_cast<int64_t>(seconds * sample_rate_ + 0.5);
        }
    }
    int32_t offset = 0;
    if (quantize_countdown_ > 0) {
        const int32_t skip = static_cast<int32_t>(std::min<int64_t>(quantize_countdown_, frames));
        quantize_countdown_ -= skip;
        offset += skip;
        if (offset >= frames) return;
    }
    frames -= offset;
    out_l += offset;
    out_r = out_r ? out_r + offset : nullptr;

    const double speed = effectiveSpeedRatio(transport);
    const double pitch = effectivePitchSemitones();
    const float gain = params_.gain_linear;
    const bool need_stretch = params_.stretch_clean_mode &&
                              (std::fabs(speed - 1.0) > 1e-4 || std::fabs(pitch) > 1e-4);

    auto add_output = [&](int32_t i, float l, float r) {
        if (out_r) {
            out_l[i] += l;
            out_r[i] += r;
        } else {
            out_l[i] += 0.5f * (l + r);
        }
    };

    auto next_fade_env = [&]() -> float {
        float env = 1.0f;
        const uint32_t fade_in = params_.fade_in_frames;
        if (fade_in > 0 && fade_in_pos_ < fade_in) {
            env *= static_cast<float>(fade_in_pos_) / static_cast<float>(fade_in);
        }
        if (fade_in_pos_ < 0xFFFFFFFFu) ++fade_in_pos_;
        if (stopping_) {
            const int32_t fade_out = std::max<int32_t>(1, static_cast<int32_t>(params_.fade_out_frames));
            if (stop_remaining_ < fade_out) {
                env *= static_cast<float>(std::max(0, stop_remaining_)) / static_cast<float>(fade_out);
            }
            --stop_remaining_;
        }
        return env;
    };

    if (need_stretch) {
        if (std::fabs(pitch - last_transpose_) > 1e-4) {
            stretch_.setTransposeSemitones(static_cast<float>(pitch));
            last_transpose_ = pitch;
        }
        stretch_in_fraction_ += static_cast<double>(frames) * speed;
        int in_n = static_cast<int>(std::floor(stretch_in_fraction_));
        stretch_in_fraction_ -= static_cast<double>(in_n);
        if (in_n < 1) in_n = 1;
        const int cap = static_cast<int>(stretch_in_l_.size());
        if (in_n > cap) in_n = cap;

        for (int i = 0; i < in_n; ++i) {
            float l = 0.0f, r = 0.0f;
            if (position_ < static_cast<double>(length)) {
                l = readRelativeChannel(position_, 0, start, end, length);
                r = readRelativeChannel(position_, 1, start, end, length);
                position_ += 1.0;
                if (position_ >= static_cast<double>(length)) {
                    if (params_.loop_enabled) {
                        position_ = std::fmod(position_, static_cast<double>(length));
                    } else if (!stopping_) {
                        stopping_ = true;
                        stop_remaining_ = std::max<int32_t>(1, static_cast<int32_t>(params_.fade_out_frames)) +
                                          std::max(0, stretch_.outputLatency());
                    }
                }
            } else if (params_.loop_enabled) {
                position_ = std::fmod(position_, static_cast<double>(length));
                if (position_ < 0.0) position_ = 0.0;
            }
            stretch_in_l_[i] = l;
            stretch_in_r_[i] = r;
        }
        float* in_ptrs[2] = {stretch_in_l_.data(), stretch_in_r_.data()};
        float* out_ptrs[2] = {stretch_out_l_.data(), stretch_out_r_.data()};
        stretch_.process(in_ptrs, in_n, out_ptrs, frames);

        int32_t i = 0;
        for (; i < frames; ++i) {
            if (stopping_ && stop_remaining_ <= 0) break;
            const float env = next_fade_env();
            const float l = out_ptrs[0][i] * gain * env;
            const float r = out_ptrs[1][i] * gain * env;
            add_output(i, l, r);
        }
        if (stopping_ && stop_remaining_ <= 0) {
            finishPlayback();
        }
        return;
    }

    // Direct / repitch path (also used when clean mode needs no stretch: speed==1, pitch==0).
    double increment = speed * std::pow(2.0, pitch / 12.0);
    if (params_.stretch_clean_mode) increment = speed;
    if (!std::isfinite(increment) || increment <= 0.0) increment = 1.0;

    for (int32_t i = 0; i < frames; ++i) {
        if (stopping_ && stop_remaining_ <= 0) {
            finishPlayback();
            return;
        }
        if (position_ >= static_cast<double>(length)) {
            if (params_.loop_enabled) {
                position_ = std::fmod(position_, static_cast<double>(length));
                if (position_ < 0.0) position_ = 0.0;
            } else if (!stopping_) {
                stopping_ = true;
                stop_remaining_ = std::max<int32_t>(1, static_cast<int32_t>(params_.fade_out_frames));
            }
        }
        float l = 0.0f, r = 0.0f;
        if (position_ < static_cast<double>(length) && (!stopping_ || stop_remaining_ > 0)) {
            l = readRelativeChannel(position_, 0, start, end, length);
            r = readRelativeChannel(position_, 1, start, end, length);
        }
        float env = next_fade_env();
        // Micro fade-out before a non-looping sample ends.
        if (!params_.loop_enabled && !stopping_) {
            const double remaining = static_cast<double>(length) - position_;
            const int32_t fade_out = std::max<int32_t>(1, static_cast<int32_t>(params_.fade_out_frames));
            if (remaining < static_cast<double>(fade_out)) {
                env *= static_cast<float>(std::max(0.0, remaining)) / static_cast<float>(fade_out);
            }
        }
        add_output(i, l * gain * env, r * gain * env);
        position_ += increment;
    }
    if (stopping_ && stop_remaining_ <= 0) finishPlayback();
}

} // namespace cratesift
