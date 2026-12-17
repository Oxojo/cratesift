#pragma once

#include "core/audio/audio_buffer.hpp"

#include <cstddef>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cratesift {

// Single-threaded LRU cache used by the Preview / Loader thread (max 64 MB by default).
class PreviewCache {
public:
    explicit PreviewCache(size_t max_bytes = 64ull * 1024 * 1024) : max_bytes_(max_bytes) {}

    void setMaxBytes(size_t max_bytes) { max_bytes_ = max_bytes; evict(); }
    size_t usedBytes() const { return used_bytes_; }
    size_t entryCount() const { return entries_.size(); }

    std::shared_ptr<const AudioBuffer> peek(const std::string& path) const;
    // Loads (or returns cached) decoded audio. Returns nullptr on failure.
    std::shared_ptr<const AudioBuffer> getOrLoad(const std::string& path, std::string* error = nullptr);
    // Preloads paths that are not yet cached, stopping if the cache would grow excessively.
    void prefetch(const std::vector<std::string>& paths);
    void clear();

private:
    struct Entry {
        std::shared_ptr<const AudioBuffer> buffer;
        size_t bytes = 0;
        std::list<std::string>::iterator lru_it;
    };

    void touch(const std::string& path);
    void evict();

    size_t max_bytes_ = 64ull * 1024 * 1024;
    size_t used_bytes_ = 0;
    std::list<std::string> lru_; // front = most recently used
    std::unordered_map<std::string, Entry> entries_;
};

} // namespace cratesift
