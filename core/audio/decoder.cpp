#include "core/audio/decoder.hpp"

#include "core/common/paths.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#define DR_WAV_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_MP3_IMPLEMENTATION
#include "dr_wav.h"
#include "dr_flac.h"
#include "dr_mp3.h"

#ifndef STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_HEADER_ONLY
#endif
#include "stb_vorbis.c"

namespace cratesift {

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kDecodeChunkFrames = 16384;

struct PlanarBuilder {
    AudioBuffer buffer;

    void begin(uint32_t sample_rate, uint32_t channels, uint64_t estimated_frames) {
        buffer.sample_rate = sample_rate;
        buffer.channels = std::max<uint32_t>(1, channels);
        buffer.frames = 0;
        buffer.total_frames = estimated_frames > 0 && estimated_frames <= 0xFFFFFFFEull
                                  ? static_cast<uint32_t>(estimated_frames)
                                  : 0;
    }

    void appendInterleaved(const float* src, uint32_t frames, uint32_t limit) {
        if (frames == 0) return;
        if (limit > 0) {
            const uint32_t remaining = limit > buffer.frames ? limit - buffer.frames : 0;
            frames = std::min(frames, remaining);
            if (frames == 0) return;
        }
        const uint32_t ch = buffer.channels;
        const size_t old_size = buffer.data.size();
        buffer.data.resize(old_size + static_cast<size_t>(frames) * ch);
        const uint32_t old_frames = buffer.frames;
        const uint32_t new_frames = old_frames + frames;
        // New planar layout: [ch][new_frames]. Move channel blocks back-to-front.
        if (old_frames > 0) {
            for (uint32_t c = ch; c-- > 0;) {
                float* dst = buffer.data.data() + static_cast<size_t>(c) * new_frames;
                const float* src_ch = buffer.data.data() + static_cast<size_t>(c) * old_frames;
                std::memmove(dst, src_ch, static_cast<size_t>(old_frames) * sizeof(float));
            }
        }
        for (uint32_t c = 0; c < ch; ++c) {
            float* dst = buffer.data.data() + static_cast<size_t>(c) * new_frames + old_frames;
            for (uint32_t i = 0; i < frames; ++i) {
                const float v = src[static_cast<size_t>(i) * ch + c];
                dst[i] = std::isfinite(v) ? v : 0.0f;
            }
        }
        buffer.frames = new_frames;
    }
};

DecodeResult finalize(PlanarBuilder& builder, bool force_mono) {
    DecodeResult result;
    if (builder.buffer.frames == 0) {
        result.error = "no audio frames decoded";
        return result;
    }
    if (builder.buffer.total_frames == 0) builder.buffer.total_frames = builder.buffer.frames;
    if (force_mono && builder.buffer.channels > 1) {
        auto mono = std::make_shared<AudioBuffer>();
        mono->sample_rate = builder.buffer.sample_rate;
        mono->channels = 1;
        mono->frames = builder.buffer.frames;
        mono->total_frames = builder.buffer.total_frames;
        mono->data.assign(mono->frames, 0.0f);
        const float scale = 1.0f / static_cast<float>(builder.buffer.channels);
        for (uint32_t c = 0; c < builder.buffer.channels; ++c) {
            const float* src = builder.buffer.channelData(c);
            for (uint32_t i = 0; i < mono->frames; ++i) mono->data[i] += src[i] * scale;
        }
        result.buffer = std::move(mono);
    } else {
        result.buffer = std::make_shared<AudioBuffer>(std::move(builder.buffer));
    }
    return result;
}

DecodeResult decodeWav(drwav& wav, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    PlanarBuilder builder;
    builder.begin(wav.sampleRate, wav.channels, wav.totalPCMFrameCount);
    const uint32_t ch = builder.buffer.channels;
    std::vector<float> interleaved(static_cast<size_t>(kDecodeChunkFrames) * ch);
    while (true) {
        drwav_uint64 got = drwav_read_pcm_frames_f32(&wav, kDecodeChunkFrames, interleaved.data());
        if (got == 0) break;
        builder.appendInterleaved(interleaved.data(), static_cast<uint32_t>(got), max_frames);
        if (max_frames > 0 && builder.buffer.frames >= max_frames) break;
    }
    drwav_uninit(&wav);
    return finalize(builder, force_mono);
}

DecodeResult decodeWavFile(const fs::path& path, uint32_t max_frames, bool force_mono) {
    drwav wav{};
#ifdef _WIN32
    if (!drwav_init_file_w(&wav, path.c_str(), nullptr)) {
#else
    const std::string p = utf8FromPath(path);
    if (!drwav_init_file(&wav, p.c_str(), nullptr)) {
#endif
        DecodeResult r;
        r.error = "failed to parse WAV";
        return r;
    }
    return decodeWav(wav, max_frames, force_mono);
}

DecodeResult decodeWavMemory(const std::vector<uint8_t>& bytes, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    drwav wav{};
    if (!drwav_init_memory(&wav, bytes.data(), bytes.size(), nullptr)) {
        result.error = "failed to parse WAV";
        return result;
    }
    return decodeWav(wav, max_frames, force_mono);
}

DecodeResult decodeFlac(drflac* flac, uint32_t max_frames, bool force_mono) {
    PlanarBuilder builder;
    builder.begin(flac->sampleRate, flac->channels, flac->totalPCMFrameCount);
    const uint32_t ch = builder.buffer.channels;
    std::vector<float> interleaved(static_cast<size_t>(kDecodeChunkFrames) * ch);
    while (true) {
        drflac_uint64 got = drflac_read_pcm_frames_f32(flac, kDecodeChunkFrames, interleaved.data());
        if (got == 0) break;
        builder.appendInterleaved(interleaved.data(), static_cast<uint32_t>(got), max_frames);
        if (max_frames > 0 && builder.buffer.frames >= max_frames) break;
    }
    drflac_close(flac);
    return finalize(builder, force_mono);
}

DecodeResult decodeFlacFile(const fs::path& path, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
#ifdef _WIN32
    drflac* flac = drflac_open_file_w(path.c_str(), nullptr);
#else
    const std::string p = utf8FromPath(path);
    drflac* flac = drflac_open_file(p.c_str(), nullptr);
#endif
    if (!flac) {
        result.error = "failed to parse FLAC";
        return result;
    }
    return decodeFlac(flac, max_frames, force_mono);
}

DecodeResult decodeFlacMemory(const std::vector<uint8_t>& bytes, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    drflac* flac = drflac_open_memory(bytes.data(), bytes.size(), nullptr);
    if (!flac) {
        result.error = "failed to parse FLAC";
        return result;
    }
    return decodeFlac(flac, max_frames, force_mono);
}

DecodeResult decodeMp3(drmp3& mp3, uint32_t max_frames, bool force_mono) {
    drmp3_uint64 total = drmp3_get_pcm_frame_count(&mp3);
    PlanarBuilder builder;
    builder.begin(mp3.sampleRate, mp3.channels, total);
    const uint32_t ch = builder.buffer.channels;
    std::vector<float> interleaved(static_cast<size_t>(kDecodeChunkFrames) * ch);
    while (true) {
        drmp3_uint64 got = drmp3_read_pcm_frames_f32(&mp3, kDecodeChunkFrames, interleaved.data());
        if (got == 0) break;
        builder.appendInterleaved(interleaved.data(), static_cast<uint32_t>(got), max_frames);
        if (max_frames > 0 && builder.buffer.frames >= max_frames) break;
    }
    drmp3_uninit(&mp3);
    return finalize(builder, force_mono);
}

DecodeResult decodeMp3File(const fs::path& path, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    drmp3 mp3{};
#ifdef _WIN32
    if (!drmp3_init_file_w(&mp3, path.c_str(), nullptr)) {
#else
    const std::string p = utf8FromPath(path);
    if (!drmp3_init_file(&mp3, p.c_str(), nullptr)) {
#endif
        result.error = "failed to parse MP3";
        return result;
    }
    return decodeMp3(mp3, max_frames, force_mono);
}

DecodeResult decodeMp3Memory(const std::vector<uint8_t>& bytes, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    drmp3 mp3{};
    if (!drmp3_init_memory(&mp3, bytes.data(), bytes.size(), nullptr)) {
        result.error = "failed to parse MP3";
        return result;
    }
    return decodeMp3(mp3, max_frames, force_mono);
}

DecodeResult decodeOgg(stb_vorbis* vorbis, FILE* file_to_close, uint32_t max_frames, bool force_mono) {
    PlanarBuilder builder;
    stb_vorbis_info info = stb_vorbis_get_info(vorbis);
    builder.begin(static_cast<uint32_t>(info.sample_rate), static_cast<uint32_t>(info.channels),
                  stb_vorbis_stream_length_in_samples(vorbis));
    const uint32_t ch = builder.buffer.channels;
    std::vector<float> interleaved(static_cast<size_t>(kDecodeChunkFrames) * ch);
    while (true) {
        int got = stb_vorbis_get_samples_float_interleaved(
            vorbis, static_cast<int>(ch), interleaved.data(), static_cast<int>(kDecodeChunkFrames * ch));
        if (got <= 0) break;
        builder.appendInterleaved(interleaved.data(), static_cast<uint32_t>(got), max_frames);
        if (max_frames > 0 && builder.buffer.frames >= max_frames) break;
    }
    stb_vorbis_close(vorbis);
    if (file_to_close) std::fclose(file_to_close);
    return finalize(builder, force_mono);
}

DecodeResult decodeOggFile(const fs::path& path, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(path.c_str(), L"rb");
#else
    const std::string p = utf8FromPath(path);
    f = std::fopen(p.c_str(), "rb");
#endif
    if (!f) {
        result.error = "failed to open OGG";
        return result;
    }
    int error = 0;
    stb_vorbis* vorbis = stb_vorbis_open_file(f, 0, &error, nullptr);
    if (!vorbis) {
        std::fclose(f);
        result.error = "failed to parse OGG Vorbis";
        return result;
    }
    return decodeOgg(vorbis, f, max_frames, force_mono);
}

DecodeResult decodeOggMemory(const std::vector<uint8_t>& bytes, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    int error = 0;
    stb_vorbis* vorbis = stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), &error, nullptr);
    if (!vorbis) {
        result.error = "failed to parse OGG Vorbis";
        return result;
    }
    return decodeOgg(vorbis, nullptr, max_frames, force_mono);
}

DecodeResult decodeAiff(const std::vector<uint8_t>& bytes, uint32_t max_frames, bool force_mono) {
    DecodeResult result;
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "FORM", 4) != 0) {
        result.error = "failed to parse AIFF";
        return result;
    }
    auto be32 = [](const uint8_t* p) -> uint32_t {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8) | p[3];
    };
    auto be16 = [](const uint8_t* p) -> uint16_t {
        return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
    };
    size_t pos = 12;
    uint32_t channels = 0, sample_rate = 0, bits = 0, num_frames = 0;
    const uint8_t* sound_data = nullptr;
    uint32_t sound_size = 0;
    bool is_aifc = false;
    uint32_t aifc_compression = 0;
    while (pos + 8 <= bytes.size()) {
        const uint8_t* id = bytes.data() + pos;
        uint32_t size = be32(bytes.data() + pos + 4);
        pos += 8;
        if (pos + size > bytes.size()) size = static_cast<uint32_t>(bytes.size() - pos);
        if (std::memcmp(id, "COMM", 4) == 0 && size >= 18) {
            channels = be16(bytes.data() + pos);
            num_frames = be32(bytes.data() + pos + 2);
            bits = be16(bytes.data() + pos + 6);
            const uint8_t* ext = bytes.data() + pos + 8;
            int exp = ((ext[0] & 0x7F) << 8) | ext[1];
            uint64_t mantissa = 0;
            for (int i = 0; i < 8; ++i) mantissa = (mantissa << 8) | ext[2 + i];
            if (exp == 0 && mantissa == 0) {
                sample_rate = 0;
            } else {
                int e = exp - 16383 - 63;
                double value = static_cast<double>(mantissa);
                if (e >= 0) value *= std::ldexp(1.0, e);
                else value = std::ldexp(value, e);
                sample_rate = static_cast<uint32_t>(value + 0.5);
            }
            if (size >= 22) {
                is_aifc = true;
                aifc_compression = be32(bytes.data() + pos + 18);
            }
        } else if (std::memcmp(id, "SSND", 4) == 0 && size >= 8) {
            uint32_t offset = be32(bytes.data() + pos);
            if (pos + 8 + offset <= bytes.size()) {
                sound_data = bytes.data() + pos + 8 + offset;
                sound_size = size - 8 - offset;
            }
        }
        pos += size + (size & 1);
    }
    if (!sound_data || channels == 0 || sample_rate == 0 || bits == 0) {
        result.error = "AIFF missing COMM/SSND";
        return result;
    }
    const bool little_endian = is_aifc && aifc_compression == 0x736F7774u; // 'sowt'
    const bool is_float = is_aifc && (aifc_compression == 0x666C3332u || aifc_compression == 0x464C3332u);
    const bool is_aifc_none = !is_aifc || aifc_compression == 0x4E4F4Eu; // 'NONE'
    const uint32_t bytes_per_sample = (bits + 7) / 8;
    if (bytes_per_sample == 0 || (!is_aifc_none && !is_float)) {
        result.error = "unsupported AIFF compression";
        return result;
    }
    uint32_t total_frames = sound_size / (bytes_per_sample * channels);
    if (num_frames > 0) total_frames = std::min(total_frames, num_frames);
    uint32_t decode_frames = total_frames;
    if (max_frames > 0) decode_frames = std::min(decode_frames, max_frames);
    PlanarBuilder builder;
    builder.begin(sample_rate, channels, total_frames);
    builder.buffer.data.assign(static_cast<size_t>(decode_frames) * channels, 0.0f);
    for (uint32_t f = 0; f < decode_frames; ++f) {
        for (uint32_t c = 0; c < channels; ++c) {
            const uint8_t* p = sound_data + (static_cast<size_t>(f) * channels + c) * bytes_per_sample;
            float v = 0.0f;
            if (is_float && bytes_per_sample >= 4) {
                uint32_t raw;
                if (little_endian) raw = p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
                else raw = (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (p[2] << 8) | p[3];
                std::memcpy(&v, &raw, 4);
            } else if (bytes_per_sample == 2) {
                int16_t s = little_endian ? static_cast<int16_t>(p[0] | (p[1] << 8))
                                          : static_cast<int16_t>((p[0] << 8) | p[1]);
                v = static_cast<float>(s) / 32768.0f;
            } else if (bytes_per_sample == 3) {
                int32_t s;
                if (little_endian) s = p[0] | (p[1] << 8) | (static_cast<int32_t>(static_cast<int8_t>(p[2])) << 16);
                else s = (static_cast<int32_t>(static_cast<int8_t>(p[0])) << 16) | (p[1] << 8) | p[2];
                v = static_cast<float>(s) / 8388608.0f;
            } else if (bytes_per_sample == 1) {
                int8_t s = static_cast<int8_t>(p[0]);
                v = static_cast<float>(s) / 128.0f;
            } else if (bytes_per_sample == 4) {
                int32_t s;
                if (little_endian) s = p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<int32_t>(p[3]) << 24);
                else s = (static_cast<int32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
                v = static_cast<float>(static_cast<double>(s) / 2147483648.0);
            }
            builder.buffer.data[static_cast<size_t>(c) * decode_frames + f] = v;
        }
    }
    builder.buffer.frames = decode_frames;
    return finalize(builder, force_mono);
}

} // namespace

bool Decoder::isSupportedExtension(std::string_view ext) {
    return ext == "wav" || ext == "flac" || ext == "aiff" || ext == "aif" || ext == "aifc" ||
           ext == "mp3" || ext == "ogg";
}

DecodeResult Decoder::decodeFile(const fs::path& path, uint32_t max_frames, bool force_mono) {
    std::string ext = toLowerAscii(utf8FromPath(path.extension()));
    if (!ext.empty() && ext[0] == '.') ext.erase(ext.begin());
    if (ext == "wav") return decodeWavFile(path, max_frames, force_mono);
    if (ext == "flac") return decodeFlacFile(path, max_frames, force_mono);
    if (ext == "mp3") return decodeMp3File(path, max_frames, force_mono);
    if (ext == "ogg") return decodeOggFile(path, max_frames, force_mono);
    if (ext == "aiff" || ext == "aif" || ext == "aifc") {
        DecodeResult result;
        std::vector<uint8_t> bytes;
        if (!readFileBytes(path, bytes, 512ull * 1024 * 1024)) {
            result.error = "failed to read AIFF file";
            return result;
        }
        return decodeAiff(bytes, max_frames, force_mono);
    }
    DecodeResult result;
    result.error = "unsupported extension: " + ext;
    return result;
}

DecodeResult Decoder::decodeMemory(const std::vector<uint8_t>& bytes, std::string_view extension_lower,
                                   uint32_t max_frames, bool force_mono) {
    if (bytes.size() < 4) {
        DecodeResult r;
        r.error = "file too small";
        return r;
    }
    std::string ext(extension_lower);
    if (!ext.empty() && ext[0] == '.') ext.erase(ext.begin());
    if (ext.empty()) {
        if (std::memcmp(bytes.data(), "RIFF", 4) == 0) ext = "wav";
        else if (std::memcmp(bytes.data(), "fLaC", 4) == 0) ext = "flac";
        else if (std::memcmp(bytes.data(), "FORM", 4) == 0) ext = "aiff";
        else if (std::memcmp(bytes.data(), "OggS", 4) == 0) ext = "ogg";
        else ext = "mp3";
    }
    if (ext == "wav") return decodeWavMemory(bytes, max_frames, force_mono);
    if (ext == "flac") return decodeFlacMemory(bytes, max_frames, force_mono);
    if (ext == "aiff" || ext == "aif" || ext == "aifc") return decodeAiff(bytes, max_frames, force_mono);
    if (ext == "mp3") return decodeMp3Memory(bytes, max_frames, force_mono);
    if (ext == "ogg") return decodeOggMemory(bytes, max_frames, force_mono);
    DecodeResult r;
    r.error = "unsupported extension: " + ext;
    return r;
}

} // namespace cratesift
