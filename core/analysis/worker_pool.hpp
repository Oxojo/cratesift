#pragma once

#include "core/index/database.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace cratesift {

struct AnalysisProgress {
    uint64_t total_jobs = 0;
    uint64_t completed_jobs = 0;
    uint64_t pending_jobs = 0;
    bool paused = false;
    bool scanning = false;
    bool analyzing = false;
    bool index_dirty = false;
    bool ai_available = false;
    uint64_t generation = 0;
};

// Owns the SQLite database, low-priority worker pool, folder watchers and the
// debounced index.bin rebuild coordinator. UI reads the DB and mmap index while
// workers analyze files in the background.
class AnalysisEngine {
public:
    AnalysisEngine(std::filesystem::path db_path, std::filesystem::path index_dir,
                   std::filesystem::path model_path = {},
                   std::filesystem::path onnx_runtime_hint = {},
                   int max_workers = 0);
    ~AnalysisEngine();
    AnalysisEngine(const AnalysisEngine&) = delete;
    AnalysisEngine& operator=(const AnalysisEngine&) = delete;

    // scan_existing delays background scanning of existing watched folders by
    // a short grace period so plugin/DAW startup stays responsive.
    bool start(bool scan_existing = true);
    void shutdown();
    bool isRunning() const;

    Database& database();
    const Database& database() const;

    const std::filesystem::path& indexDir() const;
    const std::filesystem::path& peaksPath() const;
    std::filesystem::path indexPath() const;

    int64_t addWatchedFolder(const std::string& utf8_path);
    bool removeWatchedFolder(int64_t id);
    void rescanAll();
    void requestScanFolder(int64_t folder_id, const std::string& utf8_path);

    void pause();
    void resume();
    bool isPaused() const;

    AnalysisProgress progress() const;
    uint64_t generation() const;

    bool setFavorite(int64_t sample_id, bool favorite);
    bool setUserCategory(int64_t sample_id, uint16_t category_id, uint8_t sample_type);
    bool setCategoryOverride(int64_t sample_id, uint16_t category_id, uint8_t sample_type);
    void markIndexDirty();
    bool rebuildIndexNow();

    std::string lastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cratesift
