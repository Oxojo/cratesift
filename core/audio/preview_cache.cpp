#include "core/audio/preview_cache.hpp"

#include "core/audio/decoder.hpp"
#include "core/common/paths.hpp"

namespace cratesift {

std::shared_ptr<const AudioBuffer> PreviewCache::peek(const std::string& path) const {
    auto it = entries_.find(path);
    return it == entries_.end() ? nullptr : it->second.buffer;
}

void PreviewCache::touch(const std::string& path) {
    auto it = entries_.find(path);
    if (it == entries_.end()) return;
    lru_.splice(lru_.begin(), lru_, it->second.lru_it);
    it->second.lru_it = lru_.begin();
}

std::shared_ptr<const AudioBuffer> PreviewCache::getOrLoad(const std::string& path, std::string* error) {
    auto it = entries_.find(path);
    if (it != entries_.end()) {
        touch(path);
        return it->second.buffer;
    }
    // Cap decoded preview length (~125 s at 48 kHz, 48 MB stereo) to protect DAW memory.
    constexpr uint32_t kMaxPreviewFrames = 6'000'000;
    DecodeResult decoded = Decoder::decodeFile(pathFromUtf8(path), kMaxPreviewFrames);
    if (!decoded.ok()) {
        if (error) *error = decoded.error;
        return nullptr;
    }
    std::shared_ptr<const AudioBuffer> buffer = decoded.buffer;
    const size_t bytes = buffer->memoryBytes();
    // If a single buffer exceeds the cache, return it without caching so audio still plays.
    if (bytes > max_bytes_) return buffer;

    lru_.push_front(path);
    Entry entry;
    entry.buffer = buffer;
    entry.bytes = bytes;
    entry.lru_it = lru_.begin();
    entries_.emplace(path, std::move(entry));
    used_bytes_ += bytes;
    evict();
    // evict() never removes the just-inserted front entry unless the cache is zero-sized.
    return buffer;
}

void PreviewCache::prefetch(const std::vector<std::string>& paths) {
    for (const auto& path : paths) {
        if (path.empty()) continue;
        if (entries_.find(path) != entries_.end()) continue;
        // Keep headroom for the selected sample: don't let prefetch crowd out everything.
        if (used_bytes_ > max_bytes_ * 3 / 4) break;
        getOrLoad(path);
    }
}

void PreviewCache::evict() {
    while (used_bytes_ > max_bytes_ && !lru_.empty()) {
        const std::string victim = lru_.back();
        lru_.pop_back();
        auto it = entries_.find(victim);
        if (it == entries_.end()) continue;
        used_bytes_ -= it->second.bytes;
        entries_.erase(it);
    }
}

void PreviewCache::clear() {
    entries_.clear();
    lru_.clear();
    used_bytes_ = 0;
}

} // namespace cratesift
