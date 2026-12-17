#pragma once

#include "core/analysis/stage1_meta.hpp"
#include "core/analysis/stage2_dsp.hpp"
#include "core/audio/audio_buffer.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace cratesift {

inline constexpr int kLogMelBins = 64;
inline constexpr int kLogMelFrames = 216;
inline constexpr int kLogMelInputSize = kLogMelBins * kLogMelFrames;

struct Stage3Result {
    bool used_ai = false;
    uint16_t category_id = 0;
    double confidence = 0.0;
    std::vector<float> probabilities; // per model class
    std::string error;
};

// Local ONNX Runtime classifier loaded dynamically. The runtime DLL/dylib is optional;
// when it or the model file is absent the engine simply falls back to Stage 1/2 metadata.
class OnnxClassifier {
public:
    OnnxClassifier();
    ~OnnxClassifier();
    OnnxClassifier(const OnnxClassifier&) = delete;
    OnnxClassifier& operator=(const OnnxClassifier&) = delete;

    // runtime_hint: optional explicit path to onnxruntime shared library.
    bool load(const std::filesystem::path& model_path, const std::filesystem::path& runtime_hint = {});
    bool loaded() const;
    bool runtimeAvailable() const;
    const std::string& lastError() const;

    // Batch input shape: [batch, 1, 64, 216] float32. Returns softmax probabilities [batch][classes].
    bool classifyBatch(const std::vector<std::array<float, kLogMelInputSize>>& batch,
                       std::vector<std::vector<float>>& out_probs);

    static void computeLogMel(const AudioBuffer& buffer, std::array<float, kLogMelInputSize>& out);
    static const std::vector<uint16_t>& classCategoryIds();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Combines Stage 1 priors and AI probabilities with 0.70/0.30 weighting.
Stage3Result fuseStage3(const Stage1Result& stage1, const std::vector<float>& ai_probs,
                        bool used_ai);
// Converts AI class probabilities to a Stage3Result (without fusion).
Stage3Result makeStage3FromAI(const std::vector<float>& probs);

} // namespace cratesift
