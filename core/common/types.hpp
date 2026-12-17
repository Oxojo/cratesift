#pragma once

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cratesift {

enum class SampleType : uint8_t {
    Unknown = 0,
    OneShot = 1,
    Loop = 2,
};

enum class ScaleMode : uint8_t {
    Unknown = 0,
    Major = 1,
    Minor = 2,
};

// Tempo sync modes. Auto applies only to Loops with a known BPM.
enum class TempoSyncMode : int {
    Off = 0,
    Auto = 1,
    On = 2,
};

// Non-destructive preview / trim settings shared by UI, VST messages and loader.
struct PreviewParams {
    uint32_t trim_start_frame = 0;
    uint32_t trim_end_frame = 0; // 0 means the end of the decoded buffer
    uint32_t fade_in_frames = 48;
    uint32_t fade_out_frames = 48;
    float pitch_semitones = 0.0f;
    float gain_linear = 1.0f;
    bool loop_enabled = false;
    bool reverse_enabled = false;
    bool mono_enabled = false;
    TempoSyncMode tempo_sync_mode = TempoSyncMode::Auto;
    bool key_sync = false;
    bool quantize_start = false;
    int quantize_grid_beats = 1; // 1 = beat, 4 = bar
    bool stretch_clean_mode = true;
    int project_key = 0; // 0..11 = C..B
};

inline constexpr uint32_t kDefaultFadeFrames = 48;

} // namespace cratesift
