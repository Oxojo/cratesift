#pragma once

#include "core/index/soa_format.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

namespace cratesift {

class MmapSnapshot {
public:
    MmapSnapshot() = default;
    ~MmapSnapshot();
    MmapSnapshot(const MmapSnapshot&) = delete;
    MmapSnapshot& operator=(const MmapSnapshot&) = delete;

    static std::shared_ptr<MmapSnapshot> openFile(const std::filesystem::path& path);

    bool valid() const { return valid_; }
    const IndexFileHeader& header() const { return header_; }
    uint32_t sampleCount() const { return valid_ ? header_.sample_count : 0; }
    uint64_t generation() const { return valid_ ? header_.generation : 0; }
    uint32_t sizeBytes() const { return mapped_size_bytes_; }

    uint32_t sampleId(uint32_t i) const { return sample_id_[i]; }
    uint8_t sampleType(uint32_t i) const { return sample_type_[i]; }
    uint16_t categoryId(uint32_t i) const { return category_id_[i]; }
    uint16_t bpmX10(uint32_t i) const { return bpm_x10_[i]; }
    int8_t keyIndex(uint32_t i) const { return key_index_[i]; }
    uint8_t scaleMode(uint32_t i) const { return scale_mode_[i]; }
    uint8_t flags(uint32_t i) const { return flags_[i]; }
    uint32_t durationMs(uint32_t i) const { return duration_ms_[i]; }
    uint32_t folderId(uint32_t i) const { return folder_id_[i]; }
    uint32_t peakIndex(uint32_t i) const { return peak_index_[i]; }
    uint64_t tagBitset(uint32_t i) const { return tag_bitset_[i]; }
    std::string_view nameLower(uint32_t i) const {
        return std::string_view(arena_ + name_offset_[i], name_len_[i]);
    }
    std::string_view path(uint32_t i) const {
        return std::string_view(arena_ + path_offset_[i], path_len_[i]);
    }
    std::string_view pathLower(uint32_t i) const {
        return std::string_view(arena_ + path_offset_[i] + path_len_[i], path_len_[i]);
    }
    // Bloom signature of unigrams/bigrams of lowercase filename + path.
    uint64_t textSignature(uint32_t i) const { return text_signature_[i]; }
    bool isFavorite(uint32_t i) const { return (flags_[i] & kFlagFavorite) != 0; }
    bool isUserOverride(uint32_t i) const { return (flags_[i] & kFlagUserOverride) != 0; }
    uint8_t stage(uint32_t i) const { return flagsToStage(flags_[i]); }

    // Returns UINT32_MAX if not found. IDs are sorted ascending in the index.
    uint32_t findIndexById(uint32_t sample_id) const;

private:
    void closeMapping();

    void* mapped_ = nullptr;
    size_t mapped_size_ = 0;
    uint32_t mapped_size_bytes_ = 0;
    bool valid_ = false;
    IndexFileHeader header_{};

    const uint32_t* sample_id_ = nullptr;
    const uint8_t* sample_type_ = nullptr;
    const uint16_t* category_id_ = nullptr;
    const uint16_t* bpm_x10_ = nullptr;
    const int8_t* key_index_ = nullptr;
    const uint8_t* scale_mode_ = nullptr;
    const uint8_t* flags_ = nullptr;
    const uint32_t* duration_ms_ = nullptr;
    const uint32_t* folder_id_ = nullptr;
    const uint32_t* peak_index_ = nullptr;
    const uint64_t* tag_bitset_ = nullptr;
    const uint32_t* name_offset_ = nullptr;
    const uint16_t* name_len_ = nullptr;
    const uint32_t* path_offset_ = nullptr;
    const uint16_t* path_len_ = nullptr;
    const char* arena_ = nullptr;
    std::vector<uint64_t> text_signature_;

#ifdef _WIN32
    void* file_handle_ = nullptr;
    void* mapping_handle_ = nullptr;
#endif
};

// Holds the current snapshot and safely reloads it at UI frame boundaries.
class MmapStore {
public:
    MmapStore() = default;
    explicit MmapStore(std::filesystem::path index_file);

    void setPath(std::filesystem::path index_file);
    const std::filesystem::path& path() const { return path_; }
    std::shared_ptr<MmapSnapshot> current() const;
    // Reloads if the file mtime/size changed. Returns true if a new snapshot was installed.
    bool reloadIfChanged();
    bool reload();

private:
    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::shared_ptr<MmapSnapshot> snapshot_;
    std::filesystem::path source_path_;
    uint64_t last_write_time_ = 0;
    uint64_t last_size_ = 0;
};

// Mapping for peaks.bin (512 bytes per sample slot).
class PeakSnapshot {
public:
    PeakSnapshot() = default;
    ~PeakSnapshot();
    PeakSnapshot(const PeakSnapshot&) = delete;
    PeakSnapshot& operator=(const PeakSnapshot&) = delete;

    static std::shared_ptr<PeakSnapshot> openFile(const std::filesystem::path& path);
    bool valid() const { return valid_; }
    bool readPeaks(uint32_t peak_index, std::array<PeakPair, kPeakCount>& out) const;

private:
    void closeMapping();
    void* mapped_ = nullptr;
    size_t mapped_size_ = 0;
    bool valid_ = false;
#ifdef _WIN32
    void* file_handle_ = nullptr;
    void* mapping_handle_ = nullptr;
#endif
};

class PeakStore {
public:
    PeakStore() = default;
    explicit PeakStore(std::filesystem::path peaks_file);
    void setPath(std::filesystem::path peaks_file);
    std::shared_ptr<PeakSnapshot> current() const;
    bool reloadIfChanged();
    bool reload();

private:
    std::filesystem::path path_;
    mutable std::mutex mutex_;
    std::shared_ptr<PeakSnapshot> snapshot_;
    uint64_t last_write_time_ = 0;
    uint64_t last_size_ = 0;
};

// Writes peaks at slot peak_index (creating/extending the file as needed).
bool storePeaks(const std::filesystem::path& peaks_file, uint32_t peak_index,
                const std::array<PeakPair, kPeakCount>& peaks);

} // namespace cratesift
