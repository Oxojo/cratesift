#include "core/index/mmap_store.hpp"

#include "core/common/paths.hpp"
#include "core/index/text_bloom.hpp"

#include <algorithm>
#include <cstring>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace cratesift {

namespace fs = std::filesystem;

namespace {

struct FileStamp {
    uint64_t write_time = 0;
    uint64_t size = 0;
};

fs::path resolveIndexPath(const fs::path& requested) {
    // index.current holds the generation file name when Windows prevented an
    // in-place replacement of a mapped index.bin.
    fs::path pointer = requested.parent_path() / "index.current";
    std::error_code ec;
    if (!fs::exists(pointer, ec)) return requested;
    std::string name = trimAscii(readTextFile(pointer));
    if (name.empty()) return requested;
    fs::path candidate = pathFromUtf8(name);
    if (candidate.is_relative()) candidate = requested.parent_path() / candidate;
    if (fs::exists(candidate, ec)) return candidate;
    return requested;
}

FileStamp fileStamp(const fs::path& path) {
    FileStamp stamp;
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        ULARGE_INTEGER t, s;
        t.LowPart = data.ftLastWriteTime.dwLowDateTime;
        t.HighPart = data.ftLastWriteTime.dwHighDateTime;
        s.LowPart = data.nFileSizeLow;
        s.HighPart = data.nFileSizeHigh;
        stamp.write_time = t.QuadPart;
        stamp.size = s.QuadPart;
    }
#else
    std::error_code ec;
    stamp.size = fs::file_size(path, ec);
    auto ftime = fs::last_write_time(path, ec);
    stamp.write_time = ec ? 0 : static_cast<uint64_t>(ftime.time_since_epoch().count());
#endif
    return stamp;
}

} // namespace

MmapSnapshot::~MmapSnapshot() { closeMapping(); }

void MmapSnapshot::closeMapping() {
#ifdef _WIN32
    if (mapped_) UnmapViewOfFile(mapped_);
    if (mapping_handle_) CloseHandle(static_cast<HANDLE>(mapping_handle_));
    if (file_handle_) CloseHandle(static_cast<HANDLE>(file_handle_));
    mapping_handle_ = nullptr;
    file_handle_ = nullptr;
#else
    if (mapped_ && mapped_size_ > 0) munmap(mapped_, mapped_size_);
#endif
    mapped_ = nullptr;
    mapped_size_ = 0;
    valid_ = false;
}

std::shared_ptr<MmapSnapshot> MmapSnapshot::openFile(const fs::path& path) {
    auto snap = std::shared_ptr<MmapSnapshot>(new MmapSnapshot());
#ifdef _WIN32
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart < static_cast<LONGLONG>(sizeof(IndexFileHeader))) {
        CloseHandle(file);
        return nullptr;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
        CloseHandle(file);
        return nullptr;
    }
    void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(mapping);
        CloseHandle(file);
        return nullptr;
    }
    snap->mapped_ = view;
    snap->mapped_size_ = static_cast<size_t>(size.QuadPart);
    snap->file_handle_ = file;
    snap->mapping_handle_ = mapping;
#else
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return nullptr;
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(IndexFileHeader))) {
        ::close(fd);
        return nullptr;
    }
    void* view = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (view == MAP_FAILED) return nullptr;
    snap->mapped_ = view;
    snap->mapped_size_ = static_cast<size_t>(st.st_size);
#endif
    const auto* base = static_cast<const uint8_t*>(snap->mapped_);
    const size_t file_size = snap->mapped_size_;
    if (file_size > 0xFFFFFFFFull) return nullptr; // keep offsets within uint32 range
    snap->mapped_size_bytes_ = static_cast<uint32_t>(file_size);

    IndexFileHeader header{};
    std::memcpy(&header, base, sizeof(header));
    if (std::memcmp(header.magic, kIndexMagic, 8) != 0 || header.version != kIndexVersion ||
        header.total_file_size > file_size || header.total_file_size < sizeof(IndexFileHeader)) {
        return nullptr;
    }
    const uint32_t n = header.sample_count;
    auto check_section = [&](uint64_t off, uint64_t bytes) -> bool {
        if (bytes == 0) return off <= file_size;
        return off <= file_size && bytes <= file_size - off;
    };
    const uint64_t n64 = n;
    if (!check_section(header.off_sample_id, n64 * sizeof(uint32_t)) ||
        !check_section(header.off_sample_type, n64 * sizeof(uint8_t)) ||
        !check_section(header.off_category_id, n64 * sizeof(uint16_t)) ||
        !check_section(header.off_bpm_x10, n64 * sizeof(uint16_t)) ||
        !check_section(header.off_key_index, n64 * sizeof(int8_t)) ||
        !check_section(header.off_scale_mode, n64 * sizeof(uint8_t)) ||
        !check_section(header.off_flags, n64 * sizeof(uint8_t)) ||
        !check_section(header.off_duration_ms, n64 * sizeof(uint32_t)) ||
        !check_section(header.off_folder_id, n64 * sizeof(uint32_t)) ||
        !check_section(header.off_peak_index, n64 * sizeof(uint32_t)) ||
        !check_section(header.off_tag_bitset, n64 * sizeof(uint64_t)) ||
        !check_section(header.off_name_offset, n64 * sizeof(uint32_t)) ||
        !check_section(header.off_name_len, n64 * sizeof(uint16_t)) ||
        !check_section(header.off_path_offset, n64 * sizeof(uint32_t)) ||
        !check_section(header.off_path_len, n64 * sizeof(uint16_t)) ||
        header.off_string_arena > file_size) {
        return nullptr;
    }
    const uint64_t arena_size = file_size - header.off_string_arena;
    const uint8_t* name_off_section = base + header.off_name_offset;
    const uint8_t* name_l_section = base + header.off_name_len;
    const uint8_t* path_off_section = base + header.off_path_offset;
    const uint8_t* path_l_section = base + header.off_path_len;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* name_off = name_off_section;
        const uint8_t* name_l = name_l_section;
        const uint8_t* path_off = path_off_section;
        const uint8_t* path_l = path_l_section;
        uint32_t noff, poff;
        uint16_t nlen, plen;
        std::memcpy(&noff, name_off + i * 4, 4);
        std::memcpy(&nlen, name_l + i * 2, 2);
        std::memcpy(&poff, path_off + i * 4, 4);
        std::memcpy(&plen, path_l + i * 2, 2);
        if (static_cast<uint64_t>(noff) + nlen > arena_size ||
            static_cast<uint64_t>(poff) + static_cast<uint64_t>(plen) * 2 > arena_size) {
            return nullptr;
        }
    }

    snap->header_ = header;
    snap->sample_id_ = reinterpret_cast<const uint32_t*>(base + header.off_sample_id);
    snap->sample_type_ = base + header.off_sample_type;
    snap->category_id_ = reinterpret_cast<const uint16_t*>(base + header.off_category_id);
    snap->bpm_x10_ = reinterpret_cast<const uint16_t*>(base + header.off_bpm_x10);
    snap->key_index_ = reinterpret_cast<const int8_t*>(base + header.off_key_index);
    snap->scale_mode_ = base + header.off_scale_mode;
    snap->flags_ = base + header.off_flags;
    snap->duration_ms_ = reinterpret_cast<const uint32_t*>(base + header.off_duration_ms);
    snap->folder_id_ = reinterpret_cast<const uint32_t*>(base + header.off_folder_id);
    snap->peak_index_ = reinterpret_cast<const uint32_t*>(base + header.off_peak_index);
    snap->tag_bitset_ = reinterpret_cast<const uint64_t*>(base + header.off_tag_bitset);
    snap->name_offset_ = reinterpret_cast<const uint32_t*>(base + header.off_name_offset);
    snap->name_len_ = reinterpret_cast<const uint16_t*>(base + header.off_name_len);
    snap->path_offset_ = reinterpret_cast<const uint32_t*>(base + header.off_path_offset);
    snap->path_len_ = reinterpret_cast<const uint16_t*>(base + header.off_path_len);
    snap->arena_ = reinterpret_cast<const char*>(base + header.off_string_arena);
    // Build compact per-sample bloom signatures once on open (800 KB per 100k samples).
    snap->text_signature_.assign(n, 0);
    for (uint32_t i = 0; i < n; ++i) {
        uint64_t sig = 0;
        const std::string_view name(snap->arena_ + snap->name_offset_[i], snap->name_len_[i]);
        const std::string_view path_lower(snap->arena_ + snap->path_offset_[i] + snap->path_len_[i],
                                          snap->path_len_[i]);
        addTextBloom(name, sig);
        addTextBloom(path_lower, sig);
        snap->text_signature_[i] = sig;
    }
    snap->valid_ = true;
    return snap;
}

uint32_t MmapSnapshot::findIndexById(uint32_t sample_id) const {
    if (!valid_ || header_.sample_count == 0) return 0xFFFFFFFFu;
    uint32_t lo = 0, hi = header_.sample_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        uint32_t id = sample_id_[mid];
        if (id == sample_id) return mid;
        if (id < sample_id) lo = mid + 1;
        else hi = mid;
    }
    return 0xFFFFFFFFu;
}

MmapStore::MmapStore(fs::path index_file) : path_(std::move(index_file)) {}

void MmapStore::setPath(fs::path index_file) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (path_ != index_file) {
        path_ = std::move(index_file);
        snapshot_.reset();
        last_write_time_ = 0;
        last_size_ = 0;
    }
}

std::shared_ptr<MmapSnapshot> MmapStore::current() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

bool MmapStore::reload() {
    fs::path requested;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        requested = path_;
    }
    fs::path resolved = resolveIndexPath(requested);
    auto snap = MmapSnapshot::openFile(resolved);
    std::lock_guard<std::mutex> lock(mutex_);
    FileStamp stamp = fileStamp(resolved);
    last_write_time_ = stamp.write_time;
    last_size_ = stamp.size;
    source_path_ = resolved;
    if (!snap) {
        snapshot_.reset();
        return false;
    }
    snapshot_ = std::move(snap);
    return true;
}

bool MmapStore::reloadIfChanged() {
    fs::path requested;
    fs::path known_source;
    uint64_t known_time, known_size;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        requested = path_;
        known_source = source_path_;
        known_time = last_write_time_;
        known_size = last_size_;
    }
    fs::path resolved = resolveIndexPath(requested);
    FileStamp stamp = fileStamp(resolved);
    if (!resolved.empty() && stamp.size == 0) return false;
    if (snapshot_ && resolved == known_source && stamp.write_time == known_time && stamp.size == known_size) {
        return false;
    }
    auto snap = MmapSnapshot::openFile(resolved);
    if (!snap) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    snapshot_ = std::move(snap);
    source_path_ = resolved;
    last_write_time_ = stamp.write_time;
    last_size_ = stamp.size;
    return true;
}

// ---------------------------------------------------------------------------
// PeakSnapshot
// ---------------------------------------------------------------------------

PeakSnapshot::~PeakSnapshot() { closeMapping(); }

void PeakSnapshot::closeMapping() {
#ifdef _WIN32
    if (mapped_) UnmapViewOfFile(mapped_);
    if (mapping_handle_) CloseHandle(static_cast<HANDLE>(mapping_handle_));
    if (file_handle_) CloseHandle(static_cast<HANDLE>(file_handle_));
    mapping_handle_ = nullptr;
    file_handle_ = nullptr;
#else
    if (mapped_ && mapped_size_ > 0) munmap(mapped_, mapped_size_);
#endif
    mapped_ = nullptr;
    mapped_size_ = 0;
    valid_ = false;
}

std::shared_ptr<PeakSnapshot> PeakSnapshot::openFile(const fs::path& path) {
    auto snap = std::shared_ptr<PeakSnapshot>(new PeakSnapshot());
#ifdef _WIN32
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return snap;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart == 0) {
        CloseHandle(file);
        return snap;
    }
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!mapping) {
        CloseHandle(file);
        return snap;
    }
    void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) {
        CloseHandle(mapping);
        CloseHandle(file);
        return snap;
    }
    snap->mapped_ = view;
    snap->mapped_size_ = static_cast<size_t>(size.QuadPart);
    snap->file_handle_ = file;
    snap->mapping_handle_ = mapping;
    snap->valid_ = true;
#else
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return snap;
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size <= 0) {
        ::close(fd);
        return snap;
    }
    void* view = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (view == MAP_FAILED) return snap;
    snap->mapped_ = view;
    snap->mapped_size_ = static_cast<size_t>(st.st_size);
    snap->valid_ = true;
#endif
    return snap;
}

bool PeakSnapshot::readPeaks(uint32_t peak_index, std::array<PeakPair, kPeakCount>& out) const {
    if (!valid_ || peak_index == 0xFFFFFFFFu) return false;
    const uint64_t offset = static_cast<uint64_t>(peak_index) * kPeakSampleBytes;
    if (offset + kPeakSampleBytes > mapped_size_) return false;
    std::memcpy(out.data(), static_cast<const uint8_t*>(mapped_) + offset, kPeakSampleBytes);
    return true;
}

PeakStore::PeakStore(fs::path peaks_file) : path_(std::move(peaks_file)) {}

void PeakStore::setPath(fs::path peaks_file) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (path_ != peaks_file) {
        path_ = std::move(peaks_file);
        snapshot_.reset();
        last_write_time_ = 0;
        last_size_ = 0;
    }
}

std::shared_ptr<PeakSnapshot> PeakStore::current() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

bool PeakStore::reload() {
    fs::path path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = path_;
    }
    auto snap = PeakSnapshot::openFile(path);
    std::lock_guard<std::mutex> lock(mutex_);
    FileStamp stamp = fileStamp(path);
    last_write_time_ = stamp.write_time;
    last_size_ = stamp.size;
    if (!snap || !snap->valid()) {
        snapshot_.reset();
        return false;
    }
    snapshot_ = std::move(snap);
    return true;
}

bool PeakStore::reloadIfChanged() {
    if (!snapshot_) return reload();
    fs::path path;
    uint64_t known_time, known_size;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        path = path_;
        known_time = last_write_time_;
        known_size = last_size_;
    }
    FileStamp stamp = fileStamp(path);
    if (stamp.write_time == known_time && stamp.size == known_size) return false;
    auto snap = PeakSnapshot::openFile(path);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!snap || !snap->valid()) return false;
    snapshot_ = std::move(snap);
    last_write_time_ = stamp.write_time;
    last_size_ = stamp.size;
    return true;
}

bool storePeaks(const fs::path& peaks_file, uint32_t peak_index,
                const std::array<PeakPair, kPeakCount>& peaks) {
    std::error_code ec;
    fs::create_directories(peaks_file.parent_path(), ec);
    const uint64_t offset = static_cast<uint64_t>(peak_index) * kPeakSampleBytes;
#ifdef _WIN32
    HANDLE file = CreateFileW(peaks_file.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(file, pos, nullptr, FILE_BEGIN)) {
        CloseHandle(file);
        return false;
    }
    DWORD written = 0;
    bool ok = WriteFile(file, peaks.data(), kPeakSampleBytes, &written, nullptr) && written == kPeakSampleBytes;
    if (ok) ok = SetEndOfFile(file) != 0;
    if (ok) FlushFileBuffers(file);
    CloseHandle(file);
    return ok;
#else
    int fd = ::open(peaks_file.c_str(), O_RDWR | O_CREAT, 0644);
    if (fd < 0) return false;
    bool ok = pwrite(fd, peaks.data(), kPeakSampleBytes, static_cast<off_t>(offset)) ==
              static_cast<ssize_t>(kPeakSampleBytes);
    if (ok) ok = ftruncate(fd, static_cast<off_t>(offset + kPeakSampleBytes)) == 0;
    ::close(fd);
    return ok;
#endif
}

} // namespace cratesift
