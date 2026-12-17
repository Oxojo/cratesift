#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace cratesift {

// Watches a directory tree for sample file changes.
// Windows: ReadDirectoryChangesW. macOS: FSEvents. Other: mtime polling fallback.
class FileWatcher {
public:
    using Callback = std::function<void()>;

    FileWatcher();
    ~FileWatcher();
    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;

    bool start(const std::filesystem::path& directory, Callback callback);
    void stop();
    bool running() const { return running_.load(); }

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> running_{false};
};

} // namespace cratesift
