#pragma once

#include "core/index/database.hpp"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace cratesift {

// Writes <index_dir>/index.bin from SQLite in an atomic, mmap-ready SoA layout.
// If the target cannot be replaced because another instance has it mmap'd on
// Windows, writes index_<gen>.bin and atomically updates index.current.
// Returns the generation number written, or 0 on failure.
uint64_t buildIndexFromDatabase(Database& db, const std::filesystem::path& index_dir,
                                uint64_t generation = 0);

// Same as above but from pre-exported rows (used by benchmarks/tests).
uint64_t buildIndexFromRows(const std::vector<IndexSampleRow>& rows,
                            const std::filesystem::path& index_dir, uint64_t generation = 0);

} // namespace cratesift
