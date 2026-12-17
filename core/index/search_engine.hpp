#pragma once

#include "core/index/mmap_store.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cratesift {

// Fast SoA filter + string-arena query engine.
// Supported syntax:
//   kick 808            AND substring search (filename/path, case-insensitive)
//   -loop               exclude substring
//   bpm:120-130         BPM range (decimal allowed)
//   key:Fm | key:C#maj  key filter (scale optional)
//   type:oneshot|loop   sample type
//   fav:1 | fav:0       favorite flag
//   cat:drums/kick      category (major or minor)
//   catid:1025          raw category id ((major<<10)|minor, minor 0 = major)
//   folder:3            watched folder id
//   dur:100-2000        duration range in ms
//   stage:0..3          analysis stage
//   override:1          user override flag
//   tagbit:5            tag bit filter
class SearchEngine {
public:
    void execute(const MmapSnapshot& snapshot, std::string_view query,
                 std::vector<uint32_t>& out_indices) const;

    // Convenience helper for callers that want indices immediately.
    std::vector<uint32_t> search(const MmapSnapshot& snapshot, std::string_view query) const {
        std::vector<uint32_t> out;
        execute(snapshot, query, out);
        return out;
    }
};

} // namespace cratesift
