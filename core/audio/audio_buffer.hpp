#pragma once

#include <cstdint>
#include <vector>

namespace cratesift {

// Decoded PCM in planar float layout: data[channel * frames + frame].
struct AudioBuffer {
    uint32_t sample_rate = 44100;
    uint32_t channels = 2;
    uint32_t frames = 0;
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
    double durationSeconds() const {
        return sample_rate ? static_cast<double>(frames) / sample_rate : 0.0;
    }
};

} // namespace cratesift
