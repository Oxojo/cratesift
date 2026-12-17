#pragma once

#include "core/common/types.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace cratesift {

struct ChunkInfo {
    bool has_acid = false;
    bool acid_loop = false;
    uint32_t acid_beats = 0;
    float acid_bpm = 0.0f;
    int acid_root_note = -1;
    bool has_smpl = false;
    int midi_unity_note = -1;
    uint32_t loop_start = 0;
    uint32_t loop_end = 0;
    uint32_t loop_count = 0;
    bool has_cue = false;
    uint32_t cue_count = 0;
    int sample_rate = 0;
    int channels = 0;
    std::string comment_text;
};

struct Stage1Result {
    SampleType type_hint = SampleType::Unknown;
    double type_confidence = 0.0;
    uint16_t best_category = 0;
    double best_category_score = 0.0;
    std::vector<std::pair<uint16_t, double>> category_priors;
    bool has_bpm = false;
    float bpm = 0.0f;
    int key_index = -1;
    int scale_mode = 0;
    double loop_score = 0.0;
    double oneshot_score = 0.0;
    ChunkInfo chunk;
};

class Stage1Analyzer {
public:
    static Stage1Result analyze(const std::filesystem::path& path);

    // Exposed for tests and reuse: extracts text tokens from an arbitrary string.
    static Stage1Result analyzeText(const std::string& text, bool allow_bare_key = true);
};

} // namespace cratesift
