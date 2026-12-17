#pragma once

#include "core/analysis/stage1_meta.hpp"
#include "core/audio/audio_buffer.hpp"
#include "core/index/soa_format.hpp"

#include <array>
#include <cstdint>

namespace cratesift {

struct Stage2Result {
    uint32_t duration_ms = 0;
    uint32_t effective_duration_ms = 0;
    uint32_t sample_rate = 0;
    uint32_t channels = 0;
    bool has_bpm = false;
    double bpm = 0.0;
    double periodicity = 0.0;
    uint32_t onset_count = 0;
    int key_index = -1;
    uint8_t scale_mode = 0;
    double key_correlation = 0.0;
    double brightness = 0.0;
    uint8_t suggested_type = 0; // SampleType
    double type_confidence = 0.0;
    std::array<PeakPair, kPeakCount> peaks{};
};

class Stage2Analyzer {
public:
    static Stage2Result analyze(const AudioBuffer& buffer, const Stage1Result& stage1);
    static void computePeaks(const AudioBuffer& buffer, std::array<PeakPair, kPeakCount>& out);
};

} // namespace cratesift
