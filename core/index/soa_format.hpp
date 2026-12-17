#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cratesift {

inline constexpr char kIndexMagic[8] = {'S', 'M', 'I', 'D', 'X', '0', '0', '1'};
inline constexpr uint32_t kIndexVersion = 1;
inline constexpr uint64_t kIndexAlignment = 64;
inline constexpr uint32_t kPeakCount = 256;
inline constexpr uint32_t kPeakSampleBytes = kPeakCount * 2; // PeakPair[256] = 512 bytes

inline constexpr uint8_t kFlagFavorite = 1u << 0;
inline constexpr uint8_t kFlagUserOverride = 1u << 1;
inline constexpr uint8_t kFlagStageShift = 2;
inline constexpr uint8_t kFlagStageMask = 0x03u << kFlagStageShift;

inline constexpr uint8_t stageToFlags(uint8_t stage) {
    return static_cast<uint8_t>((stage & 0x03u) << kFlagStageShift);
}
inline constexpr uint8_t flagsToStage(uint8_t flags) {
    return static_cast<uint8_t>((flags >> kFlagStageShift) & 0x03u);
}

// 160 bytes, 8-byte naturally aligned; individual sections start on 64-byte boundaries.
struct IndexFileHeader {
    char magic[8];
    uint32_t version;
    uint32_t sample_count;
    uint64_t generation;
    uint64_t off_sample_id;
    uint64_t off_sample_type;
    uint64_t off_category_id;
    uint64_t off_bpm_x10;
    uint64_t off_key_index;
    uint64_t off_scale_mode;
    uint64_t off_flags;
    uint64_t off_duration_ms;
    uint64_t off_folder_id;
    uint64_t off_peak_index;
    uint64_t off_tag_bitset;
    uint64_t off_name_offset;
    uint64_t off_name_len;
    uint64_t off_path_offset;
    uint64_t off_path_len;
    uint64_t off_string_arena;
    uint64_t total_file_size;
};
static_assert(sizeof(IndexFileHeader) == 160, "IndexFileHeader layout changed");

struct PeakPair {
    int8_t min;
    int8_t max;
};
static_assert(sizeof(PeakPair) == 2, "PeakPair must stay compact");

inline uint64_t alignUp64(uint64_t value, uint64_t alignment = kIndexAlignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

} // namespace cratesift
