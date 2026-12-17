#pragma once

#include "core/audio/audio_buffer.hpp"
#include "core/common/types.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace cratesift {

struct OfflineRenderSpec {
    PreviewParams params;
    double tempo_ratio = 1.0; // DAW BPM / sample BPM; 1.0 = no tempo stretch
    int sample_key = -1;      // 0..11 for key sync, -1 unknown
};

class OfflineRenderer {
public:
    // Renders trimmed/faded/stretched/pitch-shifted audio to a 32-bit float WAV.
    static bool renderToWav(const AudioBuffer& buffer, const OfflineRenderSpec& spec,
                            const std::filesystem::path& out_path, std::string* error = nullptr);

    // Deterministic cache file name: <original stem>_<settings hash>.wav
    static std::filesystem::path makeRenderPath(const std::filesystem::path& original_path,
                                                 const OfflineRenderSpec& spec,
                                                 uint32_t sample_rate,
                                                 const std::filesystem::path& cache_directory);

    // Deletes oldest files until total size is <= max_bytes.
    static void pruneCache(const std::filesystem::path& cache_directory, uint64_t max_bytes);
};

} // namespace cratesift
