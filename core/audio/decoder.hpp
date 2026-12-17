#pragma once

#include "core/audio/audio_buffer.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace cratesift {

struct DecodeResult {
    std::shared_ptr<AudioBuffer> buffer;
    std::string error;
    bool ok() const { return buffer != nullptr && buffer->frames > 0; }
};

class Decoder {
public:
    static bool isSupportedExtension(std::string_view extension_lower);

    // Decodes WAV (PCM 8/16/24/32, float 32/64), FLAC, AIFF, MP3, OGG Vorbis.
    // max_frames = 0 decodes the whole file; otherwise stops after max_frames.
    static DecodeResult decodeFile(const std::filesystem::path& path,
                                   uint32_t max_frames = 0, bool force_mono = false);

    static DecodeResult decodeMemory(const std::vector<uint8_t>& bytes,
                                     std::string_view extension_lower,
                                     uint32_t max_frames = 0, bool force_mono = false);
};

} // namespace cratesift
