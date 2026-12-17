#pragma once

#include "core/audio/audio_buffer.hpp"
#include "core/common/types.hpp"

#include <signalsmith-stretch/signalsmith-stretch.h>
#include <readerwriterqueue.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace cratesift {

enum class AudioCmdType : uint8_t {
    LoadAndPlay,
    Stop,
    Seek,
    UpdateParams,
};

struct AudioCommand {
    AudioCmdType type = AudioCmdType::Stop;
    std::shared_ptr<const AudioBuffer> buffer; // LoadAndPlay only
    PreviewParams params;
    double sample_bpm = 0.0;
    int8_t sample_key = -1;
    bool sample_is_loop = false;
    uint32_t seek_frame = 0;
};

struct TransportInfo {
    bool has_context = false;
    bool playing = false;
    double tempo_bpm = 120.0;
    double project_time_music = 0.0;
    double sample_rate = 48000.0;
};

// Realtime-safe playback core. All allocation/configuration happens in prepare()/reset()
// on a non-audio thread. process() performs no allocation, locking, or file I/O.
class PlaybackEngine {
public:
    PlaybackEngine();
    ~PlaybackEngine();

    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    // Must be called from a non-audio thread before processing starts.
    void prepare(double sample_rate, uint32_t max_block_frames);
    double preparedSampleRate() const { return sample_rate_; }

    // Producer side (UI/Loader thread). Returns false if the command queue is full.
    bool pushCommand(AudioCommand&& command);
    // Loader thread: destroy shared_ptrs retired by the audio thread.
    void drainGarbage();
    size_t garbagePending() const { return garbage_queue_.size_approx(); }

    // Audio thread. Adds the preview signal on top of outputs[0] (and outputs[1] if stereo).
    void process(float** outputs, int32_t num_output_channels, int32_t num_frames,
                 const TransportInfo& transport);

    // Non-audio thread helper (e.g. on deactivation).
    void reset();

    bool isPlaying() const { return playing_; }
    double currentPositionFrames() const { return position_; }

private:
    void handleCommands();
    void retireBuffer(std::shared_ptr<const AudioBuffer>&& buffer);
    void flushPendingRetire();
    void finishPlayback();
    void processSubBlock(float* out_l, float* out_r, int32_t frames, const TransportInfo& transport);
    double effectiveSpeedRatio(const TransportInfo& transport) const;
    double effectivePitchSemitones() const;
    float readBufferFrame(uint32_t frame, uint32_t channel) const;
    float readRelativeChannel(double relative_pos, uint32_t channel, uint32_t start, uint32_t end,
                              uint32_t length) const;

    moodycamel::ReaderWriterQueue<AudioCommand> commands_{64};
    moodycamel::ReaderWriterQueue<std::shared_ptr<const AudioBuffer>> garbage_queue_{512};

    std::shared_ptr<const AudioBuffer> buffer_;
    std::shared_ptr<const AudioBuffer> pending_retire_;
    PreviewParams params_;
    double sample_bpm_ = 0.0;
    int8_t sample_key_ = -1;
    bool sample_is_loop_ = false;

    double sample_rate_ = 48000.0;
    uint32_t max_block_ = 1024;
    bool prepared_ = false;

    double position_ = 0.0; // relative to trim start, in source frames
    bool playing_ = false;
    bool stopping_ = false;
    int32_t stop_remaining_ = -1;
    uint32_t fade_in_pos_ = 0;
    int64_t quantize_countdown_ = 0;
    bool pending_quantize_ = false;
    double stretch_in_fraction_ = 0.0;
    double last_transpose_ = 1e9;

    signalsmith::stretch::SignalsmithStretch<float> stretch_;
    std::vector<float> stretch_in_l_;
    std::vector<float> stretch_in_r_;
    std::vector<float> stretch_out_l_;
    std::vector<float> stretch_out_r_;
};

} // namespace cratesift
