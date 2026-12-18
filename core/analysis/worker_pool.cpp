#include "core/analysis/worker_pool.hpp"

#include "core/analysis/stage1_meta.hpp"
#include "core/analysis/stage2_dsp.hpp"
#include "core/analysis/stage3_onnx.hpp"
#include "core/audio/decoder.hpp"
#include "core/common/paths.hpp"
#include "core/index/mmap_store.hpp"
#include "core/index/soa_builder.hpp"
#include "core/platform/file_watcher.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cratesift {

namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxBatch = 64;

int64_t fileMtimeTicks(const fs::path& path) {
    std::error_code ec;
    auto t = fs::last_write_time(path, ec);
    if (ec) return 0;
    return static_cast<int64_t>(t.time_since_epoch().count());
}

} // namespace

struct AnalysisEngine::Impl {
    struct Job {
        int64_t sample_id = 0;
        std::string path;
    };
    struct ScanRequest {
        int64_t folder_id = 0;
        std::string path;
        int delay_ms = 0;
    };
    struct Stage3Item {
        int64_t sample_id = 0;
        Stage1Result stage1;
        Stage2Result stage2;
        SampleAnalysisUpdate update;
        std::array<float, kLogMelInputSize> input{};
    };

    fs::path db_path;
    fs::path index_dir;
    fs::path peaks_path;
    fs::path model_path;
    fs::path onnx_runtime_hint;
    int worker_hint = 0;
    Database db;

    bool started = false;
    std::atomic<bool> stop{false};
    std::atomic<bool> paused{false};
    std::atomic<bool> scanning{false};
    std::atomic<uint64_t> total_jobs{0};
    std::atomic<uint64_t> completed_jobs{0};
    std::atomic<uint64_t> active_jobs{0};
    std::atomic<uint64_t> generation{0};
    std::atomic<bool> index_dirty{true};

    // Worker pool
    std::mutex queue_mutex;
    std::condition_variable queue_cv;
    std::deque<Job> jobs;
    std::vector<std::thread> workers;

    // Scanner thread
    std::mutex scan_mutex;
    std::condition_variable scan_cv;
    std::deque<ScanRequest> scan_requests;
    std::thread scan_thread;

    // Stage 3 batch thread
    std::mutex stage3_mutex;
    std::condition_variable stage3_cv;
    std::deque<Stage3Item> stage3_queue;
    std::thread stage3_thread;
    OnnxClassifier onnx;
    bool onnx_loaded = false;
    bool onnx_attempted = false;
    std::string onnx_error;

    // Index rebuild coordinator
    std::mutex index_mutex;
    std::condition_variable index_cv;
    std::mutex build_mutex;
    std::thread index_thread;

    // Watchers
    std::mutex watcher_mutex;
    std::map<int64_t, std::unique_ptr<FileWatcher>> watchers;

    std::string last_error_;

    void markIndexDirty() {
        index_dirty.store(true);
        index_cv.notify_one();
    }

    bool enqueueJob(int64_t sample_id, const std::string& path) {
        {
            std::lock_guard<std::mutex> lock(queue_mutex);
            jobs.push_back(Job{sample_id, path});
        }
        total_jobs.fetch_add(1);
        queue_cv.notify_one();
        return true;
    }

    void requestScan(int64_t folder_id, const std::string& path, int delay_ms = 0) {
        {
            std::lock_guard<std::mutex> lock(scan_mutex);
            // Deduplicate queued requests for the same folder.
            for (auto& r : scan_requests) {
                if (r.folder_id == folder_id) {
                    if (r.delay_ms > delay_ms) r.delay_ms = delay_ms;
                    return;
                }
            }
            scan_requests.push_back(ScanRequest{folder_id, path, delay_ms});
        }
        scan_cv.notify_one();
    }

    void startWatcher(int64_t folder_id, const std::string& path) {
        auto watcher = std::make_unique<FileWatcher>();
        if (!watcher->start(pathFromUtf8(path), [this, folder_id, path]() {
                requestScan(folder_id, path);
            })) {
            return;
        }
        std::lock_guard<std::mutex> lock(watcher_mutex);
        watchers[folder_id] = std::move(watcher);
    }

    void stopWatcher(int64_t folder_id) {
        std::unique_ptr<FileWatcher> watcher;
        {
            std::lock_guard<std::mutex> lock(watcher_mutex);
            auto it = watchers.find(folder_id);
            if (it != watchers.end()) {
                watcher = std::move(it->second);
                watchers.erase(it);
            }
        }
        if (watcher) watcher->stop();
    }

    void stopAllWatchers() {
        std::map<int64_t, std::unique_ptr<FileWatcher>> local;
        {
            std::lock_guard<std::mutex> lock(watcher_mutex);
            local.swap(watchers);
        }
        for (auto& [id, watcher] : local) {
            if (watcher) watcher->stop();
        }
    }

    void tryLoadOnnx() {
        if (onnx_attempted) return;
        onnx_attempted = true;
        fs::path candidate = model_path;
        if (candidate.empty()) {
            fs::path dir = appDataDir();
            fs::path c1 = dir / "models" / "classifier.onnx";
            fs::path c2 = dir / "classifier.onnx";
            std::error_code ec;
            if (fs::exists(c1, ec)) candidate = c1;
            else if (fs::exists(c2, ec)) candidate = c2;
        }
        std::error_code ec;
        if (candidate.empty() || !fs::exists(candidate, ec)) return;
        if (onnx.load(candidate, onnx_runtime_hint)) {
            onnx_loaded = true;
            logInfo("ONNX classifier loaded: " + utf8FromPath(candidate));
        } else {
            onnx_error = onnx.lastError();
            onnx_loaded = false;
            logWarn("ONNX classifier unavailable: " + onnx_error);
        }
    }

    void scanFolder(int64_t folder_id, const std::string& path_str) {
        fs::path root = pathFromUtf8(path_str);
        std::error_code ec;
        if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return;
        scanning.store(true);

        struct FileEntry {
            std::string path;
            uint64_t size = 0;
            int64_t mtime = 0;
            std::string name_lower;
        };
        std::vector<FileEntry> files;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec; it.increment(ec)) {
            if (stop.load()) break;
            while (paused.load() && !stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (stop.load()) break;
            const fs::directory_entry& entry = *it;
            std::error_code entry_ec;
            if (!entry.is_regular_file(entry_ec)) continue;
            std::string ext = toLowerAscii(utf8FromPath(entry.path().extension()));
            if (!ext.empty() && ext[0] == '.') ext.erase(ext.begin());
            if (!Decoder::isSupportedExtension(ext)) continue;
            FileEntry fe;
            fe.path = utf8FromPath(entry.path());
            fe.size = static_cast<uint64_t>(entry.file_size(entry_ec));
            fe.mtime = fileMtimeTicks(entry.path());
            fe.name_lower = toLowerAscii(fileNameUtf8(entry.path()));
            files.push_back(std::move(fe));
        }
        if (stop.load()) {
            scanning.store(false);
            return;
        }

        std::vector<SampleRow> existing = db.samplesInFolder(folder_id);
        std::unordered_map<std::string, SampleRow> by_path;
        by_path.reserve(existing.size() * 2 + 1);
        for (const auto& row : existing) by_path.emplace(row.path, row);
        std::unordered_set<std::string> seen_paths;
        seen_paths.reserve(files.size() * 2 + 1);
        std::unordered_set<int64_t> moved_ids;
        bool db_changed = false;

        for (const auto& fe : files) {
            if (stop.load()) break;
            while (paused.load() && !stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (stop.load()) break;
            seen_paths.insert(fe.path);
            auto it = by_path.find(fe.path);
            if (it != by_path.end()) {
                const SampleRow& row = it->second;
                bool unchanged = static_cast<uint64_t>(row.file_size) == fe.size && row.mtime_unix == fe.mtime;
                if (unchanged && row.analysis_stage >= 2) continue;
                UpsertSampleInfo info;
                info.path = fe.path;
                info.folder_id = folder_id;
                info.file_name_lower = fe.name_lower;
                info.file_size = static_cast<int64_t>(fe.size);
                info.mtime_unix = fe.mtime;
                info.content_hash = hashFileHead(pathFromUtf8(fe.path));
                if (unchanged) {
                    enqueueJob(row.id, fe.path);
                } else {
                    if (db.updateSampleFile(row.id, info)) db_changed = true;
                    enqueueJob(row.id, fe.path);
                }
                continue;
            }
            // New path: check for move/rename by content hash.
            UpsertSampleInfo info;
            info.path = fe.path;
            info.folder_id = folder_id;
            info.file_name_lower = fe.name_lower;
            info.file_size = static_cast<int64_t>(fe.size);
            info.mtime_unix = fe.mtime;
            info.content_hash = hashFileHead(pathFromUtf8(fe.path));
            int64_t sample_id = -1;
            if (auto candidate = db.findByHash(info.content_hash)) {
                std::error_code exists_ec;
                bool old_exists = fs::exists(pathFromUtf8(candidate->path), exists_ec);
                if (!old_exists) {
                    if (db.moveSample(candidate->id, info)) {
                        sample_id = candidate->id;
                        moved_ids.insert(candidate->id);
                        db_changed = true;
                        // If analysis was already complete, preserve it and just update index.
                        if (candidate->analysis_stage < 2) enqueueJob(sample_id, fe.path);
                    }
                }
            }
            if (sample_id < 0) {
                sample_id = db.insertSample(info);
                if (sample_id >= 0) {
                    db_changed = true;
                    enqueueJob(sample_id, fe.path);
                }
            }
        }

        // Remove records whose files disappeared from this folder.
        bool removed_any = false;
        for (const auto& row : existing) {
            if (seen_paths.find(row.path) != seen_paths.end()) continue;
            if (moved_ids.find(row.id) != moved_ids.end()) continue;
            std::error_code exists_ec;
            if (!fs::exists(pathFromUtf8(row.path), exists_ec)) {
                db.removeSample(row.id);
                removed_any = true;
                db_changed = true;
            }
        }
        db.setFolderLastScan(folder_id, static_cast<int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                                               std::chrono::system_clock::now().time_since_epoch())
                                                               .count()));
        if (db_changed || removed_any) markIndexDirty();
        scanning.store(false);
        if (db_changed || removed_any) index_cv.notify_one();
    }

    void workerMain() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
        while (true) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                queue_cv.wait(lock, [&] { return stop.load() || (!paused.load() && !jobs.empty()); });
                if (stop.load()) return;
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            active_jobs.fetch_add(1);
            processJob(job);
            active_jobs.fetch_sub(1);
            completed_jobs.fetch_add(1);
            index_dirty.store(true);
            index_cv.notify_one();
        }
    }

    void processJob(const Job& job) {
        if (stop.load()) return;
        auto row = db.getSample(job.sample_id);
        if (!row) return;
        const fs::path path = pathFromUtf8(job.path);
        Stage1Result s1 = Stage1Analyzer::analyze(path);
        // Analysis only needs the first 10 seconds; cap decoded frames (<= ~42 s at 48 kHz)
        // and use streaming file decoders so huge files never load completely into RAM.
        constexpr uint32_t kAnalysisMaxFrames = 2'000'000;
        DecodeResult decoded = Decoder::decodeFile(path, kAnalysisMaxFrames);
        if (!decoded.ok()) {
            SampleAnalysisUpdate u;
            u.sample_type = static_cast<uint8_t>(s1.type_hint);
            u.category_id = s1.best_category;
            u.confidence = s1.best_category_score > 0.0 ? std::clamp(s1.best_category_score / (s1.best_category_score + 2.5), 0.0, 0.95) : 0.0;
            u.has_bpm = s1.has_bpm;
            u.bpm = s1.bpm;
            u.key_index = s1.key_index;
            u.scale_mode = static_cast<uint8_t>(s1.scale_mode);
            u.analysis_stage = 1;
            u.peak_offset = -1;
            db.updateAnalysis(job.sample_id, u);
            return;
        }
        Stage2Result s2 = Stage2Analyzer::analyze(*decoded.buffer, s1);
        uint32_t peak_slot = static_cast<uint32_t>(job.sample_id);
        // Note: duration uses buffer.total_frames (full container length) while
        // peaks/features use the capped head buffer.
        const bool peaks_stored = storePeaks(peaks_path, peak_slot, s2.peaks);
        SampleAnalysisUpdate update;
        update.duration_ms = s2.duration_ms;
        update.sample_rate = s2.sample_rate;
        update.channels = s2.channels;
        update.sample_type = s2.suggested_type;
        update.category_id = s1.best_category;
        const double s1_conf = s1.best_category_score > 0.0
                                   ? std::clamp(s1.best_category_score / (s1.best_category_score + 2.5), 0.0, 0.95)
                                   : 0.0;
        update.confidence = s1_conf;
        update.has_bpm = s2.has_bpm;
        update.bpm = s2.bpm;
        update.key_index = s2.key_index;
        update.scale_mode = s2.scale_mode;
        update.brightness = s2.brightness;
        update.analysis_stage = 2;
        update.peak_offset = peaks_stored ? static_cast<int64_t>(peak_slot) : -1;
        db.updateAnalysis(job.sample_id, update);
        if (onnx_loaded) {
            // Backpressure: bound queued log-Mel tensors (~55 KB each) so a large
            // library cannot balloon memory while ONNX inference catches up.
            for (;;) {
                if (stop.load()) return;
                bool has_room = false;
                {
                    std::lock_guard<std::mutex> lock(stage3_mutex);
                    has_room = stage3_queue.size() < 128;
                }
                if (has_room) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            Stage3Item item;
            item.sample_id = job.sample_id;
            item.stage1 = std::move(s1);
            item.stage2 = s2;
            item.update = update;
            OnnxClassifier::computeLogMel(*decoded.buffer, item.input);
            {
                std::lock_guard<std::mutex> lock(stage3_mutex);
                stage3_queue.push_back(std::move(item));
            }
            stage3_cv.notify_one();
        }
    }

    void stage3Main() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#endif
        std::vector<Stage3Item> batch_items;
        std::vector<std::array<float, kLogMelInputSize>> inputs;
        std::vector<std::vector<float>> probs;
        while (true) {
            batch_items.clear();
            {
                std::unique_lock<std::mutex> lock(stage3_mutex);
                stage3_cv.wait(lock, [&] { return stop.load() || !stage3_queue.empty(); });
                if (stop.load() && stage3_queue.empty()) return;
                if (stop.load()) return;
                // Accumulate a small batch (up to 32) or wait briefly for workers to fill it,
                // then run batches of up to 64 tensors for better ONNX throughput.
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(60);
                while (!stop.load() && stage3_queue.size() < 32 && stage3_queue.size() < kMaxBatch) {
                    if (stage3_cv.wait_until(lock, deadline) == std::cv_status::timeout) break;
                }
                if (stop.load() && stage3_queue.empty()) return;
                const size_t take = std::min(kMaxBatch, stage3_queue.size());
                for (size_t i = 0; i < take; ++i) {
                    batch_items.push_back(std::move(stage3_queue.front()));
                    stage3_queue.pop_front();
                }
            }
            inputs.clear();
            inputs.reserve(batch_items.size());
            for (const auto& item : batch_items) inputs.push_back(item.input);
            probs.clear();
            bool ok = onnx.classifyBatch(inputs, probs) && probs.size() == batch_items.size();
            for (size_t i = 0; i < batch_items.size(); ++i) {
                Stage3Item& item = batch_items[i];
                Stage3Result result;
                if (ok) {
                    result = fuseStage3(item.stage1, probs[i], true);
                    item.update.category_id = result.category_id;
                    item.update.confidence = result.confidence;
                } else {
                    result = fuseStage3(item.stage1, {}, false);
                    item.update.category_id = result.category_id;
                    item.update.confidence = result.confidence;
                }
                item.update.analysis_stage = 3;
                db.updateAnalysis(item.sample_id, item.update);
            }
            index_dirty.store(true);
            index_cv.notify_one();
        }
    }

    void scanMain() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
        while (true) {
            ScanRequest req;
            {
                std::unique_lock<std::mutex> lock(scan_mutex);
                scan_cv.wait(lock, [&] { return stop.load() || !scan_requests.empty(); });
                if (stop.load()) return;
                req = std::move(scan_requests.front());
                scan_requests.pop_front();
            }
            if (req.delay_ms > 0) {
                auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(req.delay_ms);
                while (!stop.load() && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
            while (paused.load() && !stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (stop.load()) return;
            scanFolder(req.folder_id, req.path);
        }
    }

    void indexMain() {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
        auto last_build = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        while (!stop.load()) {
            {
                std::unique_lock<std::mutex> lock(index_mutex);
                index_cv.wait_for(lock, std::chrono::milliseconds(250), [&] { return stop.load() || index_dirty.load(); });
            }
            if (stop.load()) break;
            if (!index_dirty.load()) continue;
            const bool busy = active_jobs.load() > 0 || scanning.load();
            const auto now = std::chrono::steady_clock::now();
            if (busy && now - last_build < std::chrono::seconds(5)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                continue;
            }
            {
                std::lock_guard<std::mutex> lock(build_mutex);
                if (!index_dirty.exchange(false)) continue;
                uint64_t gen = generation.fetch_add(1) + 1;
                if (buildIndexFromDatabase(db, index_dir, gen) == 0) {
                    index_dirty.store(true);
                    std::this_thread::sleep_for(std::chrono::milliseconds(500));
                }
                last_build = std::chrono::steady_clock::now();
            }
        }
    }

    bool rebuildNow() {
        std::lock_guard<std::mutex> lock(build_mutex);
        uint64_t gen = generation.fetch_add(1) + 1;
        uint64_t written = buildIndexFromDatabase(db, index_dir, gen);
        if (written == 0) {
            last_error_ = "failed to rebuild index.bin";
            index_dirty.store(true);
            return false;
        }
        index_dirty.store(false);
        return true;
    }
};

AnalysisEngine::AnalysisEngine(fs::path db_path, fs::path index_dir, fs::path model_path,
                               fs::path onnx_runtime_hint, int max_workers)
    : impl_(new Impl()) {
    impl_->db_path = std::move(db_path);
    impl_->index_dir = std::move(index_dir);
    impl_->peaks_path = impl_->index_dir / "peaks.bin";
    impl_->model_path = std::move(model_path);
    impl_->onnx_runtime_hint = std::move(onnx_runtime_hint);
    impl_->worker_hint = max_workers;
}

AnalysisEngine::~AnalysisEngine() { shutdown(); }

bool AnalysisEngine::start(bool scan_existing) {
    if (impl_->started) return true;
    std::error_code ec;
    fs::create_directories(impl_->db_path.parent_path(), ec);
    fs::create_directories(impl_->index_dir, ec);
    if (!impl_->db.open(impl_->db_path)) {
        impl_->last_error_ = "failed to open database: " + impl_->db.lastError();
        return false;
    }
    impl_->tryLoadOnnx();
    impl_->stop.store(false);
    impl_->started = true;

    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    // Keep the background footprint light by default (2 workers); users can
    // raise settings.json:max_workers up to 6 on large libraries.
    const unsigned worker_count = impl_->worker_hint > 0
                                      ? static_cast<unsigned>(std::clamp(impl_->worker_hint, 1, 6))
                                      : std::clamp<unsigned>(hw / 4, 1, 2);
    for (unsigned i = 0; i < worker_count; ++i) {
        impl_->workers.emplace_back([this]() { impl_->workerMain(); });
    }
    impl_->stage3_thread = std::thread([this]() { impl_->stage3Main(); });
    impl_->scan_thread = std::thread([this]() { impl_->scanMain(); });
    impl_->index_thread = std::thread([this]() { impl_->indexMain(); });

    auto folders = impl_->db.watchedFolders();
    for (const auto& folder : folders) {
        if (!folder.enabled) continue;
        impl_->startWatcher(folder.id, folder.path);
        if (scan_existing) {
            // Delay the initial walk slightly so DAW/project startup completes first.
            impl_->requestScan(folder.id, folder.path, 1200);
        }
    }
    // Only rebuild immediately when no runtime index exists yet; otherwise wait
    // for real DB changes from scans/edits to avoid rewriting index.bin on every open.
    const bool has_index = fs::exists(impl_->index_dir / "index.bin", ec) ||
                           fs::exists(impl_->index_dir / "index.current", ec);
    impl_->index_dirty.store(!has_index);
    if (!has_index) impl_->index_cv.notify_one();
    return true;
}

void AnalysisEngine::shutdown() {
    if (!impl_ || !impl_->started) return;
    impl_->started = false;
    impl_->stop.store(true);
    impl_->paused.store(false);
    impl_->stopAllWatchers();
    impl_->queue_cv.notify_all();
    impl_->scan_cv.notify_all();
    impl_->stage3_cv.notify_all();
    impl_->index_cv.notify_all();
    if (impl_->scan_thread.joinable()) impl_->scan_thread.join();
    if (impl_->stage3_thread.joinable()) impl_->stage3_thread.join();
    if (impl_->index_thread.joinable()) impl_->index_thread.join();
    for (auto& t : impl_->workers) if (t.joinable()) t.join();
    impl_->workers.clear();
    {
        std::lock_guard<std::mutex> lock(impl_->queue_mutex);
        impl_->jobs.clear();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->scan_mutex);
        impl_->scan_requests.clear();
    }
    {
        std::lock_guard<std::mutex> lock(impl_->stage3_mutex);
        impl_->stage3_queue.clear();
    }
    impl_->db.close();
}

bool AnalysisEngine::isRunning() const { return impl_ && impl_->started; }

Database& AnalysisEngine::database() { return impl_->db; }
const Database& AnalysisEngine::database() const { return impl_->db; }

const fs::path& AnalysisEngine::indexDir() const { return impl_->index_dir; }
const fs::path& AnalysisEngine::peaksPath() const { return impl_->peaks_path; }
fs::path AnalysisEngine::indexPath() const { return impl_->index_dir / "index.bin"; }

int64_t AnalysisEngine::addWatchedFolder(const std::string& utf8_path) {
    if (!impl_ || !impl_->started) return -1;
    std::error_code ec;
    fs::path p = fs::weakly_canonical(pathFromUtf8(utf8_path), ec);
    if (ec) p = fs::absolute(pathFromUtf8(utf8_path), ec);
    if (!fs::exists(p, ec) || !fs::is_directory(p, ec)) {
        impl_->last_error_ = "not a directory: " + utf8_path;
        return -1;
    }
    std::string normalized = utf8FromPath(p);
    int64_t id = impl_->db.addWatchedFolder(normalized);
    if (id < 0) return -1;
    impl_->startWatcher(id, normalized);
    impl_->requestScan(id, normalized);
    impl_->markIndexDirty();
    return id;
}

bool AnalysisEngine::removeWatchedFolder(int64_t id) {
    if (!impl_ || !impl_->started) return false;
    impl_->stopWatcher(id);
    bool ok = impl_->db.removeWatchedFolder(id);
    if (ok) impl_->markIndexDirty();
    return ok;
}

void AnalysisEngine::rescanAll() {
    if (!impl_ || !impl_->started) return;
    impl_->total_jobs.store(0);
    impl_->completed_jobs.store(0);
    for (const auto& folder : impl_->db.watchedFolders()) {
        if (folder.enabled) impl_->requestScan(folder.id, folder.path);
    }
}

void AnalysisEngine::requestScanFolder(int64_t folder_id, const std::string& utf8_path) {
    if (!impl_ || !impl_->started) return;
    impl_->requestScan(folder_id, utf8_path);
}

void AnalysisEngine::pause() {
    if (!impl_) return;
    impl_->paused.store(true);
    impl_->queue_cv.notify_all();
}

void AnalysisEngine::resume() {
    if (!impl_) return;
    impl_->paused.store(false);
    impl_->queue_cv.notify_all();
    impl_->scan_cv.notify_one();
}

bool AnalysisEngine::isPaused() const { return impl_ && impl_->paused.load(); }

AnalysisProgress AnalysisEngine::progress() const {
    AnalysisProgress p;
    if (!impl_) return p;
    p.total_jobs = impl_->total_jobs.load();
    p.completed_jobs = impl_->completed_jobs.load();
    p.paused = impl_->paused.load();
    p.scanning = impl_->scanning.load();
    size_t queued = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->queue_mutex);
        queued = impl_->jobs.size();
    }
    p.pending_jobs = queued + impl_->active_jobs.load();
    p.analyzing = p.pending_jobs > 0 || p.scanning;
    p.index_dirty = impl_->index_dirty.load();
    p.ai_available = impl_->onnx_loaded;
    p.generation = impl_->generation.load();
    return p;
}

uint64_t AnalysisEngine::generation() const { return impl_ ? impl_->generation.load() : 0; }

bool AnalysisEngine::setFavorite(int64_t sample_id, bool favorite) {
    if (!impl_) return false;
    bool ok = impl_->db.setFavorite(sample_id, favorite);
    if (ok) impl_->markIndexDirty();
    return ok;
}

bool AnalysisEngine::setUserCategory(int64_t sample_id, uint16_t category_id, uint8_t sample_type) {
    if (!impl_) return false;
    bool ok = impl_->db.setUserOverride(sample_id, category_id, sample_type);
    if (ok) impl_->markIndexDirty();
    return ok;
}

bool AnalysisEngine::setCategoryOverride(int64_t sample_id, uint16_t category_id, uint8_t sample_type) {
    return setUserCategory(sample_id, category_id, sample_type);
}

void AnalysisEngine::markIndexDirty() { if (impl_) impl_->markIndexDirty(); }

bool AnalysisEngine::rebuildIndexNow() { return impl_ && impl_->rebuildNow(); }

std::string AnalysisEngine::lastError() const { return impl_ ? impl_->last_error_ : ""; }

} // namespace cratesift
