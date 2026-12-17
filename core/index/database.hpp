#pragma once

#include "core/common/types.hpp"
#include "core/index/soa_format.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace cratesift {

struct WatchedFolder {
    int64_t id = 0;
    std::string path;
    bool enabled = true;
    int64_t last_scan = 0;
};

struct SampleRow {
    int64_t id = 0;
    std::string path;
    int64_t folder_id = 0;
    std::string file_name_lower;
    int64_t file_size = 0;
    int64_t mtime_unix = 0;
    uint64_t content_hash = 0;
    uint32_t duration_ms = 0;
    uint32_t sample_rate = 0;
    uint32_t channels = 0;
    uint8_t sample_type = 0;
    uint16_t category_id = 0;
    double confidence = 0.0;
    bool is_user_override = false;
    bool has_bpm = false;
    double bpm = 0.0;
    int key_index = -1;
    uint8_t scale_mode = 0;
    double brightness = 0.0;
    bool is_favorite = false;
    uint8_t analysis_stage = 0;
    int64_t peak_offset = -1;
};

struct SampleAnalysisUpdate {
    uint32_t duration_ms = 0;
    uint32_t sample_rate = 0;
    uint32_t channels = 0;
    uint8_t sample_type = 0;
    uint16_t category_id = 0;
    double confidence = 0.0;
    bool has_bpm = false;
    double bpm = 0.0;
    int key_index = -1;
    uint8_t scale_mode = 0;
    double brightness = 0.0;
    uint8_t analysis_stage = 0;
    int64_t peak_offset = -1;
};

struct IndexSampleRow {
    uint32_t id = 0;
    uint8_t sample_type = 0;
    uint16_t category_id = 0;
    uint16_t bpm_x10 = 0;
    int8_t key_index = -1;
    uint8_t scale_mode = 0;
    uint8_t flags = 0;
    uint32_t duration_ms = 0;
    uint32_t folder_id = 0;
    uint32_t peak_index = 0xFFFFFFFFu;
    uint64_t tag_bitset = 0;
    std::string name_lower;
    std::string path;
};

struct UpsertSampleInfo {
    std::string path;
    int64_t folder_id = 0;
    std::string file_name_lower;
    int64_t file_size = 0;
    int64_t mtime_unix = 0;
    uint64_t content_hash = 0;
};

class Database {
public:
    Database();
    ~Database();
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::filesystem::path& path);
    void close();
    bool isOpen() const { return db_ != nullptr; }
    sqlite3* handle() const { return db_; }

    // Watched folders
    int64_t addWatchedFolder(const std::string& path);
    std::vector<WatchedFolder> watchedFolders();
    bool removeWatchedFolder(int64_t id);
    bool setFolderLastScan(int64_t id, int64_t unix_time);

    // Samples / scanning
    std::optional<SampleRow> getSample(int64_t id);
    std::optional<SampleRow> getSampleByPath(const std::string& path);
    std::optional<SampleRow> findByHash(uint64_t content_hash);
    int64_t insertSample(const UpsertSampleInfo& info);
    bool updateSampleFile(int64_t id, const UpsertSampleInfo& info);
    bool moveSample(int64_t id, const UpsertSampleInfo& info);
    bool removeSample(int64_t id);
    std::vector<int64_t> allSampleIds();
    std::vector<SampleRow> samplesInFolder(int64_t folder_id);
    std::vector<std::string> allSamplePaths();

    bool updateAnalysis(int64_t id, const SampleAnalysisUpdate& update);
    bool setFavorite(int64_t id, bool favorite);
    bool setUserOverride(int64_t id, uint16_t category_id, uint8_t sample_type);
    bool setPeakOffset(int64_t id, int64_t peak_offset);

    // Tags
    int64_t addTag(const std::string& name);
    std::vector<std::pair<int64_t, std::string>> tags();
    bool attachTag(int64_t sample_id, int64_t tag_id);
    bool detachTag(int64_t sample_id, int64_t tag_id);
    std::vector<int64_t> sampleTagIds(int64_t sample_id);

    // Bulk export for index.bin
    std::vector<IndexSampleRow> exportIndexRows();
    std::vector<std::pair<int64_t, int64_t>> topTagBits(); // tag_id -> bit index (0..63)

    std::string lastError() const;

private:
    bool exec(const char* sql);
    bool initSchema();

    sqlite3* db_ = nullptr;
    mutable std::recursive_mutex mutex_;
    std::string last_error_;
};

} // namespace cratesift
