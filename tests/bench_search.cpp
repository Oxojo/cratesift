#include "core/analysis/taxonomy.hpp"
#include "core/index/mmap_store.hpp"
#include "core/index/search_engine.hpp"
#include "core/index/soa_builder.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace cratesift;

namespace {
double msSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}
} // namespace

int main(int argc, char** argv) {
    const uint32_t count = argc > 1 ? static_cast<uint32_t>(std::max(1, std::atoi(argv[1]))) : 100000;
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("cratesift_bench_" + std::to_string(count));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    static const char* kAdjectives[] = {"deep", "warm", "tight", "wide", "dark", "clean", "lofi", "punchy"};
    static const char* kNames[] = {"kick", "snare", "hihat", "clap", "perc", "bass", "synth", "pad",
                                   "pluck", "lead", "vocal", "fx", "riser", "impact", "loop", "808"};
    static const char* kKeys[] = {"C", "C#m", "Dm", "Em", "Fm", "Gm", "Am", "Bm"};

    std::vector<IndexSampleRow> rows;
    rows.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        IndexSampleRow r;
        r.id = i + 1;
        r.sample_type = static_cast<uint8_t>((i % 3 == 0) ? 2 : 1);
        uint8_t major = static_cast<uint8_t>(1 + (i % 6));
        uint8_t minor = static_cast<uint8_t>(1 + ((i / 6) % 5));
        r.category_id = makeCategoryId(major, minor);
        r.bpm_x10 = (i % 4 == 0) ? 0 : static_cast<uint16_t>(900 + (i % 80) * 10);
        r.key_index = static_cast<int8_t>(i % 12);
        r.scale_mode = static_cast<uint8_t>(1 + (i % 2));
        r.flags = static_cast<uint8_t>(((i % 17) == 0 ? kFlagFavorite : 0) | stageToFlags(3));
        r.duration_ms = 150 + (i % 5000);
        r.folder_id = 1 + (i % 4);
        r.peak_index = i;
        r.tag_bitset = (i % 23 == 0) ? (1ULL << (i % 64)) : 0;
        r.name_lower = std::string(kAdjectives[i % 8]) + "_" + kNames[(i / 8) % 16] + "_" +
                       std::to_string(60 + (i % 140)) + "bpm_" + kKeys[i % 8] + "_" +
                       std::to_string(i) + ".wav";
        r.path = "C:/samples/pack" + std::to_string(i % 4) + "/" + r.name_lower;
        rows.push_back(std::move(r));
    }

    auto t0 = std::chrono::steady_clock::now();
    uint64_t gen = buildIndexFromRows(rows, dir, 1);
    const double build_ms = msSince(t0);
    if (gen == 0) {
        std::printf("failed to build benchmark index\n");
        return 1;
    }

    MmapStore store(dir / "index.bin");
    t0 = std::chrono::steady_clock::now();
    const bool loaded = store.reloadIfChanged();
    const double mmap_ms = msSince(t0);
    auto snap = store.current();
    if (!loaded || !snap || snap->sampleCount() != count) {
        std::printf("failed to mmap benchmark index\n");
        return 1;
    }

    SearchEngine engine;
    std::vector<uint32_t> results;
    results.reserve(count);

    const char* attr_queries[] = {"type:loop", "fav:1", "bpm:120-140", "cat:drums", "key:Fm",
                                  "type:oneshot bpm:128-135 fav:1"};
    const char* text_queries[] = {"kick", "deep bass 120", "snare_loop_128", "-loop kick"};

    std::printf("Cratesift search benchmark: %u samples, index %.2f MB\n", count,
                static_cast<double>(snap->sizeBytes()) / (1024.0 * 1024.0));
    std::printf("  index build : %.2f ms\n", build_ms);
    std::printf("  mmap open   : %.3f ms\n", mmap_ms);

    double worst_attr = 0.0;
    for (const char* q : attr_queries) {
        engine.execute(*snap, q, results); // warm
        constexpr int kRuns = 200;
        t0 = std::chrono::steady_clock::now();
        size_t hits = 0;
        for (int r = 0; r < kRuns; ++r) {
            engine.execute(*snap, q, results);
            hits = results.size();
        }
        const double avg = msSince(t0) / kRuns;
        worst_attr = std::max(worst_attr, avg);
        std::printf("  attr  %-32s %7.3f ms  (%zu hits)\n", q, avg, hits);
    }
    double worst_text = 0.0;
    for (const char* q : text_queries) {
        engine.execute(*snap, q, results);
        constexpr int kRuns = 100;
        t0 = std::chrono::steady_clock::now();
        size_t hits = 0;
        for (int r = 0; r < kRuns; ++r) {
            engine.execute(*snap, q, results);
            hits = results.size();
        }
        const double avg = msSince(t0) / kRuns;
        worst_text = std::max(worst_text, avg);
        std::printf("  text  %-32s %7.3f ms  (%zu hits)\n", q, avg, hits);
    }
    std::printf("  worst attribute filter: %.3f ms, worst text search: %.3f ms\n", worst_attr, worst_text);

    std::filesystem::remove_all(dir, ec);
    // Loose sanity threshold to catch catastrophic regressions on slow CI machines.
    if (count >= 100000 && (worst_attr > 5.0 || worst_text > 20.0)) {
        std::printf("benchmark regression: expected < 0.5ms attribute / < 2ms text targets on desktop CPUs\n");
        return 2;
    }
    return 0;
}
