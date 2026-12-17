#include "core/platform/file_watcher.hpp"

#include "core/common/paths.hpp"

#include <chrono>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreServices/CoreServices.h>
#endif

namespace cratesift {

namespace fs = std::filesystem;

struct FileWatcher::Impl {
    std::filesystem::path directory;
    Callback callback;
    std::thread thread;
    std::atomic<bool> stop_requested{false};
#ifdef _WIN32
    HANDLE directory_handle = INVALID_HANDLE_VALUE;
    HANDLE io_event = nullptr;
    HANDLE stop_event = nullptr;
#elif defined(__APPLE__)
    FSEventStreamRef stream = nullptr;
    CFRunLoopRef run_loop = nullptr;
#endif
};

FileWatcher::FileWatcher() : impl_(new Impl()) {}

FileWatcher::~FileWatcher() { stop(); }

#ifdef _WIN32

bool FileWatcher::start(const fs::path& directory, Callback callback) {
    stop();
    if (!fs::exists(directory)) return false;
    impl_->directory = directory;
    impl_->callback = std::move(callback);
    impl_->stop_requested.store(false);
    impl_->stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    impl_->io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    impl_->directory_handle = CreateFileW(directory.c_str(), FILE_LIST_DIRECTORY,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING,
                                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (impl_->directory_handle == INVALID_HANDLE_VALUE) {
        CloseHandle(impl_->stop_event);
        CloseHandle(impl_->io_event);
        impl_->stop_event = nullptr;
        impl_->io_event = nullptr;
        return false;
    }
    running_.store(true);
    impl_->thread = std::thread([this]() {
        std::vector<uint8_t> buffer(64 * 1024);
        while (!impl_->stop_requested.load()) {
            OVERLAPPED overlapped{};
            overlapped.hEvent = impl_->io_event;
            ResetEvent(impl_->io_event);
            DWORD bytes = 0;
            BOOL ok = ReadDirectoryChangesW(
                impl_->directory_handle, buffer.data(), static_cast<DWORD>(buffer.size()), TRUE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                    FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                &bytes, &overlapped, nullptr);
            if (!ok) break;
            HANDLE waits[2] = {impl_->stop_event, impl_->io_event};
            DWORD waited = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (waited == WAIT_OBJECT_0) {
                CancelIoEx(impl_->directory_handle, &overlapped);
                break;
            }
            if (waited != WAIT_OBJECT_0 + 1) break;
            DWORD transferred = 0;
            if (!GetOverlappedResult(impl_->directory_handle, &overlapped, &transferred, FALSE)) break;
            if (transferred > 0 && impl_->callback) {
                // Coalesce bursts of filesystem events.
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                if (!impl_->stop_requested.load()) impl_->callback();
            }
        }
    });
    return true;
}

void FileWatcher::stop() {
    if (!impl_) return;
    impl_->stop_requested.store(true);
    running_.store(false);
    if (impl_->stop_event) SetEvent(impl_->stop_event);
#ifdef _WIN32
    if (impl_->directory_handle != INVALID_HANDLE_VALUE) {
        CancelIoEx(impl_->directory_handle, nullptr);
    }
#endif
    if (impl_->thread.joinable()) impl_->thread.join();
#ifdef _WIN32
    if (impl_->directory_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(impl_->directory_handle);
        impl_->directory_handle = INVALID_HANDLE_VALUE;
    }
    if (impl_->io_event) { CloseHandle(impl_->io_event); impl_->io_event = nullptr; }
    if (impl_->stop_event) { CloseHandle(impl_->stop_event); impl_->stop_event = nullptr; }
#endif
}

#elif defined(__APPLE__)

namespace {
void fsevents_callback(ConstFSEventStreamRef, void* info, size_t, void* event_paths, const FSEventStreamEventFlags*, const FSEventStreamEventId*) {
    auto* impl = static_cast<FileWatcher::Impl*>(info);
    (void)event_paths;
    if (impl && impl->callback && !impl->stop_requested.load()) impl->callback();
}
} // namespace

bool FileWatcher::start(const fs::path& directory, Callback callback) {
    stop();
    if (!fs::exists(directory)) return false;
    impl_->directory = directory;
    impl_->callback = std::move(callback);
    impl_->stop_requested.store(false);
    CFStringRef path_str = CFStringCreateWithFileSystemRepresentation(
        kCFAllocatorDefault, directory.string().c_str());
    if (!path_str) return false;
    CFArrayRef paths = CFArrayCreate(kCFAllocatorDefault, reinterpret_cast<const void**>(&path_str), 1,
                                     &kCFTypeArrayCallBacks);
    FSEventStreamContext context{};
    context.info = impl_.get();
    impl_->stream = FSEventStreamCreate(kCFAllocatorDefault, &fsevents_callback, &context, paths,
                                        kFSEventStreamEventIdSinceNow, 0.1,
                                        kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer);
    CFRelease(paths);
    CFRelease(path_str);
    if (!impl_->stream) return false;
    running_.store(true);
    impl_->thread = std::thread([this]() {
        impl_->run_loop = CFRunLoopGetCurrent();
        FSEventStreamScheduleWithRunLoop(impl_->stream, impl_->run_loop, kCFRunLoopDefaultMode);
        FSEventStreamStart(impl_->stream);
        while (!impl_->stop_requested.load()) {
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.25, false);
        }
        FSEventStreamStop(impl_->stream);
        FSEventStreamInvalidate(impl_->stream);
        FSEventStreamRelease(impl_->stream);
        impl_->stream = nullptr;
    });
    return true;
}

void FileWatcher::stop() {
    if (!impl_) return;
    impl_->stop_requested.store(true);
    if (impl_->run_loop) CFRunLoopStop(impl_->run_loop);
    if (impl_->thread.joinable()) impl_->thread.join();
    impl_->run_loop = nullptr;
    running_.store(false);
}

#else

namespace {
uint64_t directoryStamp(const fs::path& dir) {
    std::error_code ec;
    uint64_t stamp = 0;
    for (const auto& entry : fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        auto t = fs::last_write_time(entry.path(), ec);
        if (!ec) stamp ^= static_cast<uint64_t>(t.time_since_epoch().count()) * 1099511628211ull;
    }
    return stamp;
}
} // namespace

bool FileWatcher::start(const fs::path& directory, Callback callback) {
    stop();
    if (!fs::exists(directory)) return false;
    impl_->directory = directory;
    impl_->callback = std::move(callback);
    impl_->stop_requested.store(false);
    running_.store(true);
    impl_->thread = std::thread([this]() {
        uint64_t last = directoryStamp(impl_->directory);
        while (!impl_->stop_requested.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(700));
            if (impl_->stop_requested.load()) break;
            uint64_t now = directoryStamp(impl_->directory);
            if (now != last) {
                last = now;
                if (impl_->callback) impl_->callback();
            }
        }
    });
    return true;
}

void FileWatcher::stop() {
    if (!impl_) return;
    impl_->stop_requested.store(true);
    running_.store(false);
    if (impl_->thread.joinable()) impl_->thread.join();
}

#endif

} // namespace cratesift
