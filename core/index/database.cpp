#include "core/index/database.hpp"

#include "core/analysis/taxonomy.hpp"
#include "core/common/paths.hpp"

#include <sqlite3.h>

#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace cratesift {

namespace {

class Stmt {
public:
    Stmt(sqlite3* db, const char* sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            stmt_ = nullptr;
        }
    }
    ~Stmt() {
        if (stmt_) sqlite3_finalize(stmt_);
    }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    sqlite3_stmt* get() const { return stmt_; }
    explicit operator bool() const { return stmt_ != nullptr; }
    void bindText(int index, const std::string& text) {
        sqlite3_bind_text(stmt_, index, text.c_str(), static_cast<int>(text.size()), SQLITE_TRANSIENT);
    }
    void bindInt64(int index, int64_t value) { sqlite3_bind_int64(stmt_, index, value); }
    void bindInt(int index, int value) { sqlite3_bind_int(stmt_, index, value); }
    void bindDouble(int index, double value) { sqlite3_bind_double(stmt_, index, value); }
    void bindNull(int index) { sqlite3_bind_null(stmt_, index); }
    bool stepRow() { return sqlite3_step(stmt_) == SQLITE_ROW; }
    bool stepDone() { return sqlite3_step(stmt_) == SQLITE_DONE; }
    void reset() { sqlite3_reset(stmt_); sqlite3_clear_bindings(stmt_); }

private:
    sqlite3_stmt* stmt_ = nullptr;
};

SampleRow rowFromStmt(sqlite3_stmt* stmt) {
    SampleRow row;
    int col = 0;
    row.id = sqlite3_column_int64(stmt, col++);
    const unsigned char* path_text = sqlite3_column_text(stmt, col++);
    row.path = path_text ? reinterpret_cast<const char*>(path_text) : "";
    row.folder_id = sqlite3_column_int64(stmt, col++);
    const unsigned char* name_text = sqlite3_column_text(stmt, col++);
    row.file_name_lower = name_text ? reinterpret_cast<const char*>(name_text) : "";
    row.file_size = sqlite3_column_int64(stmt, col++);
    row.mtime_unix = sqlite3_column_int64(stmt, col++);
    row.content_hash = static_cast<uint64_t>(sqlite3_column_int64(stmt, col++));
    row.duration_ms = static_cast<uint32_t>(sqlite3_column_int(stmt, col++));
    row.sample_rate = static_cast<uint32_t>(sqlite3_column_int(stmt, col++));
    row.channels = static_cast<uint32_t>(sqlite3_column_int(stmt, col++));
    row.sample_type = static_cast<uint8_t>(sqlite3_column_int(stmt, col++));
    row.category_id = static_cast<uint16_t>(sqlite3_column_int(stmt, col++));
    row.confidence = sqlite3_column_double(stmt, col++);
    row.is_user_override = sqlite3_column_int(stmt, col++) != 0;
    row.has_bpm = sqlite3_column_type(stmt, col) != SQLITE_NULL;
    row.bpm = row.has_bpm ? sqlite3_column_double(stmt, col) : 0.0;
    col++;
    row.key_index = sqlite3_column_type(stmt, col) == SQLITE_NULL ? -1 : sqlite3_column_int(stmt, col);
    col++;
    row.scale_mode = static_cast<uint8_t>(sqlite3_column_int(stmt, col++));
    row.brightness = sqlite3_column_double(stmt, col++);
    row.is_favorite = sqlite3_column_int(stmt, col++) != 0;
    row.analysis_stage = static_cast<uint8_t>(sqlite3_column_int(stmt, col++));
    row.peak_offset = sqlite3_column_int64(stmt, col++);
    return row;
}

const char* kSampleSelectColumns =
    "SELECT id, path, folder_id, file_name_lower, file_size, mtime_unix, content_hash, "
    "duration_ms, sample_rate, channels, sample_type, category_id, confidence, is_user_override, "
    "bpm, key_index, scale_mode, brightness, is_favorite, analysis_stage, peak_offset FROM samples ";

} // namespace

Database::Database() = default;

Database::~Database() { close(); }

bool Database::exec(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        last_error_ = err ? err : sqlite3_errmsg(db_);
        if (err) sqlite3_free(err);
        return false;
    }
    return true;
}

bool Database::open(const std::filesystem::path& path) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    close();
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    int rc = sqlite3_open_v2(utf8FromPath(path).c_str(), &db_,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                             nullptr);
    if (rc != SQLITE_OK) {
        last_error_ = db_ ? sqlite3_errmsg(db_) : "sqlite open failed";
        if (db_) sqlite3_close(db_);
        db_ = nullptr;
        return false;
    }
    sqlite3_busy_timeout(db_, 5000);
    if (!exec("PRAGMA journal_mode = WAL;") || !exec("PRAGMA synchronous = NORMAL;") ||
        !exec("PRAGMA foreign_keys = ON;")) {
        return false;
    }
    return initSchema();
}

void Database::close() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Database::initSchema() {
    static const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS watched_folders (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    path        TEXT NOT NULL UNIQUE,
    enabled     INTEGER NOT NULL DEFAULT 1,
    last_scan   INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS samples (
    id                INTEGER PRIMARY KEY AUTOINCREMENT,
    path              TEXT NOT NULL UNIQUE,
    folder_id         INTEGER NOT NULL REFERENCES watched_folders(id) ON DELETE CASCADE,
    file_name_lower   TEXT NOT NULL,
    file_size         INTEGER NOT NULL,
    mtime_unix        INTEGER NOT NULL,
    content_hash      INTEGER NOT NULL,
    duration_ms       INTEGER NOT NULL DEFAULT 0,
    sample_rate       INTEGER NOT NULL DEFAULT 0,
    channels          INTEGER NOT NULL DEFAULT 0,
    sample_type       INTEGER NOT NULL DEFAULT 0,
    category_id       INTEGER NOT NULL DEFAULT 0,
    confidence        REAL    NOT NULL DEFAULT 0.0,
    is_user_override  INTEGER NOT NULL DEFAULT 0,
    bpm               REAL,
    key_index         INTEGER,
    scale_mode        INTEGER NOT NULL DEFAULT 0,
    brightness        REAL    NOT NULL DEFAULT 0.0,
    is_favorite       INTEGER NOT NULL DEFAULT 0,
    analysis_stage    INTEGER NOT NULL DEFAULT 0,
    peak_offset       INTEGER NOT NULL DEFAULT -1
);
CREATE TABLE IF NOT EXISTS tags (
    id   INTEGER PRIMARY KEY AUTOINCREMENT,
    name TEXT NOT NULL UNIQUE
);
CREATE TABLE IF NOT EXISTS sample_tags (
    sample_id INTEGER NOT NULL REFERENCES samples(id) ON DELETE CASCADE,
    tag_id    INTEGER NOT NULL REFERENCES tags(id) ON DELETE CASCADE,
    PRIMARY KEY (sample_id, tag_id)
);
CREATE INDEX IF NOT EXISTS idx_samples_folder ON samples(folder_id);
CREATE INDEX IF NOT EXISTS idx_samples_hash   ON samples(content_hash);
CREATE INDEX IF NOT EXISTS idx_samples_stage  ON samples(analysis_stage);
)SQL";
    return exec(kSchema);
}

std::string Database::lastError() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return last_error_;
}

int64_t Database::addWatchedFolder(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return -1;
    Stmt ins(db_, "INSERT OR IGNORE INTO watched_folders(path, enabled, last_scan) VALUES(?1, 1, 0)");
    if (!ins) return -1;
    ins.bindText(1, path);
    ins.stepDone();
    Stmt sel(db_, "SELECT id FROM watched_folders WHERE path = ?1");
    if (!sel) return -1;
    sel.bindText(1, path);
    if (sel.stepRow()) return sqlite3_column_int64(sel.get(), 0);
    return -1;
}

std::vector<WatchedFolder> Database::watchedFolders() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<WatchedFolder> out;
    if (!db_) return out;
    Stmt stmt(db_, "SELECT id, path, enabled, last_scan FROM watched_folders ORDER BY id");
    if (!stmt) return out;
    while (stmt.stepRow()) {
        WatchedFolder f;
        f.id = sqlite3_column_int64(stmt.get(), 0);
        const unsigned char* p = sqlite3_column_text(stmt.get(), 1);
        f.path = p ? reinterpret_cast<const char*>(p) : "";
        f.enabled = sqlite3_column_int(stmt.get(), 2) != 0;
        f.last_scan = sqlite3_column_int64(stmt.get(), 3);
        out.push_back(std::move(f));
    }
    return out;
}

bool Database::removeWatchedFolder(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "DELETE FROM watched_folders WHERE id = ?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    return stmt.stepDone();
}

bool Database::setFolderLastScan(int64_t id, int64_t unix_time) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "UPDATE watched_folders SET last_scan = ?1 WHERE id = ?2");
    if (!stmt) return false;
    stmt.bindInt64(1, unix_time);
    stmt.bindInt64(2, id);
    return stmt.stepDone();
}

std::optional<SampleRow> Database::getSample(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return std::nullopt;
    std::string sql = std::string(kSampleSelectColumns) + "WHERE id = ?1";
    Stmt stmt(db_, sql.c_str());
    if (!stmt) return std::nullopt;
    stmt.bindInt64(1, id);
    if (!stmt.stepRow()) return std::nullopt;
    return rowFromStmt(stmt.get());
}

std::optional<SampleRow> Database::getSampleByPath(const std::string& path) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return std::nullopt;
    std::string sql = std::string(kSampleSelectColumns) + "WHERE path = ?1";
    Stmt stmt(db_, sql.c_str());
    if (!stmt) return std::nullopt;
    stmt.bindText(1, path);
    if (!stmt.stepRow()) return std::nullopt;
    return rowFromStmt(stmt.get());
}

std::optional<SampleRow> Database::findByHash(uint64_t content_hash) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return std::nullopt;
    std::string sql = std::string(kSampleSelectColumns) + "WHERE content_hash = ?1 ORDER BY id LIMIT 1";
    Stmt stmt(db_, sql.c_str());
    if (!stmt) return std::nullopt;
    stmt.bindInt64(1, static_cast<int64_t>(content_hash));
    if (!stmt.stepRow()) return std::nullopt;
    return rowFromStmt(stmt.get());
}

int64_t Database::insertSample(const UpsertSampleInfo& info) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return -1;
    Stmt stmt(db_, "INSERT INTO samples(path, folder_id, file_name_lower, file_size, mtime_unix, content_hash) "
                   "VALUES(?1, ?2, ?3, ?4, ?5, ?6)");
    if (!stmt) return -1;
    stmt.bindText(1, info.path);
    stmt.bindInt64(2, info.folder_id);
    stmt.bindText(3, info.file_name_lower);
    stmt.bindInt64(4, info.file_size);
    stmt.bindInt64(5, info.mtime_unix);
    stmt.bindInt64(6, static_cast<int64_t>(info.content_hash));
    if (!stmt.stepDone()) return -1;
    return sqlite3_last_insert_rowid(db_);
}

bool Database::updateSampleFile(int64_t id, const UpsertSampleInfo& info) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "UPDATE samples SET folder_id=?2, file_name_lower=?3, file_size=?4, mtime_unix=?5, "
                   "content_hash=?6 WHERE id=?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    stmt.bindInt64(2, info.folder_id);
    stmt.bindText(3, info.file_name_lower);
    stmt.bindInt64(4, info.file_size);
    stmt.bindInt64(5, info.mtime_unix);
    stmt.bindInt64(6, static_cast<int64_t>(info.content_hash));
    return stmt.stepDone();
}

bool Database::moveSample(int64_t id, const UpsertSampleInfo& info) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "UPDATE samples SET path=?2, folder_id=?3, file_name_lower=?4, file_size=?5, mtime_unix=?6, "
                   "content_hash=?7 WHERE id=?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    stmt.bindText(2, info.path);
    stmt.bindInt64(3, info.folder_id);
    stmt.bindText(4, info.file_name_lower);
    stmt.bindInt64(5, info.file_size);
    stmt.bindInt64(6, info.mtime_unix);
    stmt.bindInt64(7, static_cast<int64_t>(info.content_hash));
    return stmt.stepDone();
}

bool Database::removeSample(int64_t id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "DELETE FROM samples WHERE id = ?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    return stmt.stepDone();
}

std::vector<int64_t> Database::allSampleIds() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<int64_t> ids;
    if (!db_) return ids;
    Stmt stmt(db_, "SELECT id FROM samples ORDER BY id");
    if (!stmt) return ids;
    while (stmt.stepRow()) ids.push_back(sqlite3_column_int64(stmt.get(), 0));
    return ids;
}

std::vector<SampleRow> Database::samplesInFolder(int64_t folder_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<SampleRow> rows;
    if (!db_) return rows;
    std::string sql = std::string(kSampleSelectColumns) + "WHERE folder_id = ?1 ORDER BY id";
    Stmt stmt(db_, sql.c_str());
    if (!stmt) return rows;
    stmt.bindInt64(1, folder_id);
    while (stmt.stepRow()) rows.push_back(rowFromStmt(stmt.get()));
    return rows;
}

std::vector<std::string> Database::allSamplePaths() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<std::string> paths;
    if (!db_) return paths;
    Stmt stmt(db_, "SELECT path FROM samples ORDER BY id");
    if (!stmt) return paths;
    while (stmt.stepRow()) {
        const unsigned char* p = sqlite3_column_text(stmt.get(), 0);
        paths.emplace_back(p ? reinterpret_cast<const char*>(p) : "");
    }
    return paths;
}

bool Database::updateAnalysis(int64_t id, const SampleAnalysisUpdate& u) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    auto row = getSample(id);
    if (!row) return false;
    bool override_flag = row->is_user_override;
    Stmt stmt(db_,
              "UPDATE samples SET duration_ms=?2, sample_rate=?3, channels=?4, "
              "sample_type=CASE WHEN is_user_override=1 THEN sample_type ELSE ?5 END, "
              "category_id=CASE WHEN is_user_override=1 THEN category_id ELSE ?6 END, "
              "confidence=CASE WHEN is_user_override=1 THEN confidence ELSE ?7 END, "
              "bpm=?8, key_index=?9, scale_mode=?10, brightness=?11, analysis_stage=?12, peak_offset=?13 "
              "WHERE id=?1");
    if (!stmt) return false;
    (void)override_flag;
    stmt.bindInt64(1, id);
    stmt.bindInt64(2, static_cast<int64_t>(u.duration_ms));
    stmt.bindInt64(3, static_cast<int64_t>(u.sample_rate));
    stmt.bindInt64(4, static_cast<int64_t>(u.channels));
    stmt.bindInt(5, static_cast<int>(u.sample_type));
    stmt.bindInt(6, static_cast<int>(u.category_id));
    stmt.bindDouble(7, u.confidence);
    if (u.has_bpm) stmt.bindDouble(8, u.bpm); else stmt.bindNull(8);
    if (u.key_index >= 0) stmt.bindInt(9, u.key_index); else stmt.bindNull(9);
    stmt.bindInt(10, static_cast<int>(u.scale_mode));
    stmt.bindDouble(11, u.brightness);
    stmt.bindInt(12, static_cast<int>(u.analysis_stage));
    stmt.bindInt64(13, u.peak_offset);
    return stmt.stepDone();
}

bool Database::setFavorite(int64_t id, bool favorite) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "UPDATE samples SET is_favorite=?2 WHERE id=?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    stmt.bindInt(2, favorite ? 1 : 0);
    return stmt.stepDone();
}

bool Database::setUserOverride(int64_t id, uint16_t category_id, uint8_t sample_type) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "UPDATE samples SET category_id=?2, sample_type=?3, confidence=1.0, is_user_override=1 "
                   "WHERE id=?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    stmt.bindInt(2, static_cast<int>(category_id));
    stmt.bindInt(3, static_cast<int>(sample_type));
    return stmt.stepDone();
}

bool Database::setPeakOffset(int64_t id, int64_t peak_offset) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "UPDATE samples SET peak_offset=?2 WHERE id=?1");
    if (!stmt) return false;
    stmt.bindInt64(1, id);
    stmt.bindInt64(2, peak_offset);
    return stmt.stepDone();
}

int64_t Database::addTag(const std::string& name) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return -1;
    Stmt ins(db_, "INSERT OR IGNORE INTO tags(name) VALUES(?1)");
    if (!ins) return -1;
    ins.bindText(1, name);
    ins.stepDone();
    Stmt sel(db_, "SELECT id FROM tags WHERE name=?1");
    if (!sel) return -1;
    sel.bindText(1, name);
    if (sel.stepRow()) return sqlite3_column_int64(sel.get(), 0);
    return -1;
}

std::vector<std::pair<int64_t, std::string>> Database::tags() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<std::pair<int64_t, std::string>> out;
    if (!db_) return out;
    Stmt stmt(db_, "SELECT id, name FROM tags ORDER BY id");
    if (!stmt) return out;
    while (stmt.stepRow()) {
        const unsigned char* p = sqlite3_column_text(stmt.get(), 1);
        out.emplace_back(sqlite3_column_int64(stmt.get(), 0), p ? reinterpret_cast<const char*>(p) : "");
    }
    return out;
}

bool Database::attachTag(int64_t sample_id, int64_t tag_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "INSERT OR IGNORE INTO sample_tags(sample_id, tag_id) VALUES(?1, ?2)");
    if (!stmt) return false;
    stmt.bindInt64(1, sample_id);
    stmt.bindInt64(2, tag_id);
    return stmt.stepDone();
}

bool Database::detachTag(int64_t sample_id, int64_t tag_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return false;
    Stmt stmt(db_, "DELETE FROM sample_tags WHERE sample_id=?1 AND tag_id=?2");
    if (!stmt) return false;
    stmt.bindInt64(1, sample_id);
    stmt.bindInt64(2, tag_id);
    return stmt.stepDone();
}

std::vector<int64_t> Database::sampleTagIds(int64_t sample_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<int64_t> out;
    if (!db_) return out;
    Stmt stmt(db_, "SELECT tag_id FROM sample_tags WHERE sample_id=?1 ORDER BY tag_id");
    if (!stmt) return out;
    stmt.bindInt64(1, sample_id);
    while (stmt.stepRow()) out.push_back(sqlite3_column_int64(stmt.get(), 0));
    return out;
}

std::vector<std::pair<int64_t, int64_t>> Database::topTagBits() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<std::pair<int64_t, int64_t>> out;
    if (!db_) return out;
    Stmt stmt(db_, "SELECT id FROM tags ORDER BY id LIMIT 64");
    if (!stmt) return out;
    int64_t bit = 0;
    while (stmt.stepRow() && bit < 64) {
        out.emplace_back(sqlite3_column_int64(stmt.get(), 0), bit);
        ++bit;
    }
    return out;
}

std::vector<IndexSampleRow> Database::exportIndexRows() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<IndexSampleRow> rows;
    if (!db_) return rows;

    std::unordered_map<int64_t, uint64_t> tag_to_bit;
    for (auto& [tag_id, bit] : topTagBits()) {
        tag_to_bit[tag_id] = 1ULL << bit;
    }
    std::unordered_map<int64_t, uint64_t> sample_tags;
    if (!tag_to_bit.empty()) {
        Stmt tag_stmt(db_, "SELECT sample_id, tag_id FROM sample_tags");
        if (tag_stmt) {
            while (tag_stmt.stepRow()) {
                int64_t sample_id = sqlite3_column_int64(tag_stmt.get(), 0);
                int64_t tag_id = sqlite3_column_int64(tag_stmt.get(), 1);
                auto it = tag_to_bit.find(tag_id);
                if (it != tag_to_bit.end()) sample_tags[sample_id] |= it->second;
            }
        }
    }

    Stmt stmt(db_, "SELECT id, sample_type, category_id, bpm, key_index, scale_mode, is_favorite, "
                   "is_user_override, analysis_stage, duration_ms, folder_id, peak_offset, "
                   "file_name_lower, path FROM samples ORDER BY id");
    if (!stmt) return rows;
    while (stmt.stepRow()) {
        IndexSampleRow row;
        row.id = static_cast<uint32_t>(sqlite3_column_int64(stmt.get(), 0));
        row.sample_type = static_cast<uint8_t>(sqlite3_column_int(stmt.get(), 1));
        row.category_id = static_cast<uint16_t>(sqlite3_column_int(stmt.get(), 2));
        if (sqlite3_column_type(stmt.get(), 3) != SQLITE_NULL) {
            double bpm = sqlite3_column_double(stmt.get(), 3);
            long long x10 = static_cast<long long>(std::llround(bpm * 10.0));
            if (x10 < 0) x10 = 0;
            if (x10 > 65535) x10 = 65535;
            row.bpm_x10 = static_cast<uint16_t>(x10);
        }
        row.key_index = sqlite3_column_type(stmt.get(), 4) == SQLITE_NULL
                            ? static_cast<int8_t>(-1)
                            : static_cast<int8_t>(sqlite3_column_int(stmt.get(), 4));
        row.scale_mode = static_cast<uint8_t>(sqlite3_column_int(stmt.get(), 5));
        bool fav = sqlite3_column_int(stmt.get(), 6) != 0;
        bool override_flag = sqlite3_column_int(stmt.get(), 7) != 0;
        uint8_t stage = static_cast<uint8_t>(sqlite3_column_int(stmt.get(), 8));
        row.flags = static_cast<uint8_t>((fav ? kFlagFavorite : 0) | (override_flag ? kFlagUserOverride : 0) |
                                         stageToFlags(stage));
        row.duration_ms = static_cast<uint32_t>(sqlite3_column_int(stmt.get(), 9));
        row.folder_id = static_cast<uint32_t>(sqlite3_column_int64(stmt.get(), 10));
        int64_t peak_offset = sqlite3_column_int64(stmt.get(), 11);
        row.peak_index = peak_offset >= 0 ? static_cast<uint32_t>(peak_offset) : 0xFFFFFFFFu;
        const unsigned char* name = sqlite3_column_text(stmt.get(), 12);
        row.name_lower = name ? reinterpret_cast<const char*>(name) : "";
        const unsigned char* path = sqlite3_column_text(stmt.get(), 13);
        row.path = path ? reinterpret_cast<const char*>(path) : "";
        auto it = sample_tags.find(static_cast<int64_t>(row.id));
        row.tag_bitset = it != sample_tags.end() ? it->second : 0;
        rows.push_back(std::move(row));
    }
    return rows;
}

} // namespace cratesift
