#pragma once

#include <cstdint>
#include <vector>

namespace cratesift {

// Decoded PCM in planar float layout: data[channel * frames + frame].
struct AudioBuffer {
    uint32_t sample_rate = 44100;
    uint32_t channels = 2;
    uint32_t frames = 0;       // frames actually decoded/stored (may be capped for analysis)
    uint32_t total_frames = 0; // full file length in frames as reported by the container
    std::vector<float> data;

    float* channelData(uint32_t ch) {
        return data.data() + static_cast<size_t>(ch) * frames;
    }
    const float* channelData(uint32_t ch) const {
        return data.data() + static_cast<size_t>(ch) * frames;
    }
    size_t memoryBytes() const {
        return data.size() * sizeof(float) + sizeof(AudioBuffer);
    }
    uint32_t logicalFrames() const { return total_frames > 0 ? total_frames : frames; }
    double durationSeconds() const {
        return sample_rate ? static_cast<double>(logicalFrames()) / sample_rate : 0.0;
    }
};

} // namespace cratesift
