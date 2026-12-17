#include "core/analysis/stage1_meta.hpp"
#include "core/analysis/taxonomy.hpp"
#include "core/analysis/stage2_dsp.hpp"
#include "core/analysis/worker_pool.hpp"
#include "core/audio/decoder.hpp"
#include "core/audio/offline_renderer.hpp"
#include "core/audio/playback_engine.hpp"
#include "core/audio/preview_cache.hpp"
#include "core/common/music.hpp"
#include "core/common/paths.hpp"
#include "core/index/database.hpp"
#include "core/index/mmap_store.hpp"
#include "core/index/search_engine.hpp"
#include "core/index/soa_builder.hpp"

#include <dr_wav.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

using namespace cratesift;

namespace {

int g_failures = 0;
#define CHECK(expr)                                                                      \
    do {                                                                                 \
        if (!(expr)) {                                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                  \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

std::filesystem::path g_tmp;

float sineAt(float freq, float sr, uint32_t i, float gain = 1.0f) {
    return gain * std::sin(6.283185307179586f * freq * static_cast<float>(i) / sr);
}

void writeWavFile(const std::filesystem::path& path, uint32_t sr, uint32_t channels,
                  uint32_t frames, const std::vector<float>& interleaved) {
    drwav_data_format fmt{};
    fmt.container = drwav_container_riff;
    fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
    fmt.channels = channels;
    fmt.sampleRate = sr;
    fmt.bitsPerSample = 32;
    drwav wav{};
    void* data = nullptr;
    size_t size = 0;
    drwav_init_memory_write_sequential_pcm_frames(&wav, &data, &size, &fmt, frames, nullptr);
    drwav_write_pcm_frames(&wav, frames, interleaved.data());
    drwav_uninit(&wav);
    writeFileAtomic(path, data, size);
    drwav_free(data, nullptr);
}

AudioBuffer makeKick(uint32_t sr = 48000) {
    AudioBuffer b;
    b.sample_rate = sr;
    b.channels = 1;
    b.frames = sr / 2;
    b.data.resize(b.frames);
    for (uint32_t i = 0; i < b.frames; ++i) {
        const float t = static_cast<float>(i) / sr;
        const float env = std::exp(-t * 14.0f);
        const float pitch = 110.0f + 120.0f * std::exp(-t * 35.0f);
        b.data[i] = 0.9f * env * std::sin(6.283185307f * pitch * t);
    }
    return b;
}

AudioBuffer makeClickLoop(uint32_t sr = 44100, double bpm = 120.0, double seconds = 2.0) {
    AudioBuffer b;
    b.sample_rate = sr;
    b.channels = 2;
    b.frames = static_cast<uint32_t>(sr * seconds);
    b.data.assign(static_cast<size_t>(b.frames) * 2, 0.0f);
    const double beat = 60.0 / bpm;
    for (uint32_t i = 0; i < b.frames; ++i) {
        const double t = static_cast<double>(i) / sr;
        const double phase = std::fmod(t, beat);
        float s = 0.0f;
        if (phase < 0.03) {
            const float env = static_cast<float>(std::exp(-phase * 90.0));
            s = 0.8f * env * std::sin(6.2831853f * 180.0f * static_cast<float>(phase));
        }
        b.data[i] = s;
        b.data[static_cast<size_t>(b.frames) + i] = s;
    }
    return b;
}

void testDecodeAndAnalysis() {
    const std::filesystem::path wav_path = g_tmp / "Kick_Test_128bpm_Fm.wav";
    AudioBuffer kick = makeKick();
    std::vector<float> interleaved = kick.data;
    writeWavFile(wav_path, kick.sample_rate, 1, kick.frames, interleaved);
    DecodeResult decoded = Decoder::decodeFile(wav_path);
    CHECK(decoded.ok());
    CHECK(decoded.buffer && decoded.buffer->frames == kick.frames);
    CHECK(decoded.buffer && decoded.buffer->sample_rate == 48000);
    CHECK(decoded.buffer && decoded.buffer->channels == 1);

    Stage1Result s1 = Stage1Analyzer::analyze(wav_path);
    CHECK(s1.key_index == 5);
    CHECK(s1.scale_mode == 2);
    CHECK(s1.has_bpm && std::fabs(s1.bpm - 128.0f) < 0.1f);
    CHECK(s1.best_category == makeCategoryId(1, 1));

    Stage2Result s2 = Stage2Analyzer::analyze(*decoded.buffer, s1);
    CHECK(s2.suggested_type == static_cast<uint8_t>(SampleType::OneShot));
    CHECK(s2.key_index == 5 || s2.key_index == -1);
    bool nonzero_peak = false;
    for (const auto& p : s2.peaks) {
        if (p.max > 10) nonzero_peak = true;
    }
    CHECK(nonzero_peak);

    Stage1Result loop_meta = Stage1Analyzer::analyzeText("Synth_Loop_120bpm_C#min.wav");
    CHECK(loop_meta.type_hint == SampleType::Loop);
    CHECK(loop_meta.has_bpm && std::fabs(loop_meta.bpm - 120.0f) < 0.1f);
    CHECK(loop_meta.key_index == 1 && loop_meta.scale_mode == 2);

    AudioBuffer loop = makeClickLoop();
    Stage1Result ls1 = Stage1Analyzer::analyzeText("drum_loop_120bpm.wav");
    Stage2Result ls2 = Stage2Analyzer::analyze(loop, ls1);
    CHECK(ls2.suggested_type == static_cast<uint8_t>(SampleType::Loop));
    CHECK(ls2.has_bpm);
    if (ls2.has_bpm) CHECK(ls2.bpm > 90.0 && ls2.bpm < 150.0);

    // Minimal 16-bit mono AIFF decoder check (FORM/COMM/SSND big-endian PCM).
    {
        const uint16_t sr = 44100;
        const uint32_t frames = 128;
        std::vector<uint8_t> aiff;
        auto put32 = [&](uint32_t v) {
            aiff.push_back(static_cast<uint8_t>(v >> 24)); aiff.push_back(static_cast<uint8_t>(v >> 16));
            aiff.push_back(static_cast<uint8_t>(v >> 8)); aiff.push_back(static_cast<uint8_t>(v));
        };
        auto put16 = [&](uint16_t v) {
            aiff.push_back(static_cast<uint8_t>(v >> 8)); aiff.push_back(static_cast<uint8_t>(v));
        };
        auto putTag = [&](const char* t) { for (int i = 0; i < 4; ++i) aiff.push_back(static_cast<uint8_t>(t[i])); };
        putTag("FORM"); put32(4 + 8 + 18 + 8 + 8 + frames * 2); putTag("AIFF");
        putTag("COMM"); put32(18); put16(1); put32(frames); put16(16);
        // 80-bit extended float for 44100: exponent 0x400E, mantissa 0xAC44000000000000
        const uint8_t rate_ext[10] = {0x40, 0x0E, 0xAC, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
        for (uint8_t b : rate_ext) aiff.push_back(b);
        putTag("SSND"); put32(8 + frames * 2); put32(0); put32(0);
        for (uint32_t i = 0; i < frames; ++i) {
            const int16_t s = static_cast<int16_t>(std::sin(6.2831853f * 440.0f * i / sr) * 16000.0f);
            put16(static_cast<uint16_t>(s));
        }
        DecodeResult aiff_dec = Decoder::decodeMemory(aiff, "aiff", 0, false);
        CHECK(aiff_dec.ok());
        if (aiff_dec.ok()) {
            CHECK(aiff_dec.buffer->sample_rate == 44100);
            CHECK(aiff_dec.buffer->channels == 1);
            CHECK(aiff_dec.buffer->frames == frames);
        }
    }
}

void testIndexAndSearch() {
    const std::filesystem::path db_path = g_tmp / "library.db";
    const std::filesystem::path index_dir = g_tmp / "index";
    Database db;
    CHECK(db.open(db_path));
    int64_t folder = db.addWatchedFolder(utf8FromPath(g_tmp));
    CHECK(folder > 0);
    struct RowSpec {
        std::string name;
        uint8_t type;
        uint16_t cat;
        double bpm;
        int key;
        int scale;
        uint32_t dur;
        bool fav;
    };
    std::vector<RowSpec> specs = {
        {"kick_808_128bpm_fm.wav", 1, makeCategoryId(1, 1), 128.0, 5, 2, 400, true},
        {"snare_heavy_120.wav", 1, makeCategoryId(1, 2), 120.0, 0, 0, 300, false},
        {"synth_loop_130_am.wav", 2, makeCategoryId(3, 1), 130.0, 9, 2, 4000, true},
        {"riser_fx.wav", 2, makeCategoryId(6, 1), 0.0, -1, 0, 3500, false},
    };
    int64_t first_id = 0;
    for (const auto& spec : specs) {
        UpsertSampleInfo info;
        info.path = utf8FromPath(g_tmp / spec.name);
        info.folder_id = folder;
        info.file_name_lower = toLowerAscii(spec.name);
        info.file_size = 1000;
        info.mtime_unix = 1;
        info.content_hash = hashString64(spec.name);
        int64_t id = db.insertSample(info);
        CHECK(id > 0);
        if (first_id == 0) first_id = id;
        SampleAnalysisUpdate u;
        u.duration_ms = spec.dur;
        u.sample_rate = 44100;
        u.channels = 2;
        u.sample_type = spec.type;
        u.category_id = spec.cat;
        u.confidence = 0.8;
        u.has_bpm = spec.bpm > 0;
        u.bpm = spec.bpm;
        u.key_index = spec.key;
        u.scale_mode = spec.scale;
        u.analysis_stage = 2;
        CHECK(db.updateAnalysis(id, u));
        if (spec.fav) CHECK(db.setFavorite(id, true));
    }
    // Override protection: user category must not be overwritten by analysis.
    CHECK(db.setUserOverride(first_id, makeCategoryId(2, 1), 1));
    SampleAnalysisUpdate override_update;
    override_update.category_id = makeCategoryId(1, 9);
    override_update.sample_type = 2;
    override_update.analysis_stage = 3;
    override_update.has_bpm = true;
    override_update.bpm = 128.0;
    override_update.key_index = 5;
    override_update.scale_mode = 2;
    override_update.duration_ms = 400;
    CHECK(db.updateAnalysis(first_id, override_update));
    auto overridden = db.getSample(first_id);
    CHECK(overridden.has_value());
    if (overridden) {
        CHECK(overridden->category_id == makeCategoryId(2, 1));
        CHECK(overridden->sample_type == 1);
        CHECK(overridden->is_user_override);
        CHECK(overridden->analysis_stage == 3);
    }

    uint64_t gen = buildIndexFromDatabase(db, index_dir, 7);
    CHECK(gen == 7);
    MmapStore store(index_dir / "index.bin");
    CHECK(store.reloadIfChanged());
    auto snap = store.current();
    CHECK(snap && snap->valid());
    if (!snap || !snap->valid()) return;
    CHECK(snap->sampleCount() == 4);
    CHECK(snap->generation() == 7);
    CHECK(snap->findIndexById(static_cast<uint32_t>(first_id)) != 0xFFFFFFFFu);

    SearchEngine engine;
    auto run = [&](std::string_view q) { return engine.search(*snap, q); };
    CHECK(run("").size() == 4);
    CHECK(run("kick").size() == 1);
    CHECK(run("kick 808").size() == 1);
    CHECK(run("-loop").size() == 3);
    CHECK(run("type:oneshot").size() == 2);
    CHECK(run("type:loop").size() == 2);
    CHECK(run("bpm:120-130").size() == 3);
    CHECK(run("key:Fm").size() == 1);
    CHECK(run("key:Am").size() == 1);
    CHECK(run("fav:1").size() == 2);
    CHECK(run("cat:kick").size() == 0);
    CHECK(run("cat:drums").size() == 1);
    CHECK(run("cat:bass").size() == 1);
    CHECK(run("dur:1000-5000").size() == 2);
    CHECK(run("stage:3").size() == 1);
    CHECK(run("override:1").size() == 1);

    // Atomic rebuild with generation change should be visible to a second reload.
    uint64_t gen2 = buildIndexFromDatabase(db, index_dir, 8);
    CHECK(gen2 == 8);
    CHECK(store.reloadIfChanged());
    auto snap2 = store.current();
    CHECK(snap2 && snap2->generation() == 8);
    db.close();
}

void testPlaybackEngine() {
    auto buffer = std::make_shared<AudioBuffer>();
    buffer->sample_rate = 48000;
    buffer->channels = 1;
    buffer->frames = 48000;
    buffer->data.resize(buffer->frames);
    for (uint32_t i = 0; i < buffer->frames; ++i) buffer->data[i] = sineAt(440.0f, 48000.0f, i, 0.5f);

    PlaybackEngine engine;
    engine.prepare(48000.0, 256);
    AudioCommand cmd;
    cmd.type = AudioCmdType::LoadAndPlay;
    cmd.buffer = buffer;
    cmd.params.gain_linear = 1.0f;
    cmd.params.fade_in_frames = 16;
    cmd.params.fade_out_frames = 16;
    CHECK(engine.pushCommand(std::move(cmd)));

    TransportInfo transport;
    transport.has_context = true;
    transport.tempo_bpm = 120.0;
    transport.sample_rate = 48000;
    std::vector<float> left(256, 0.0f), right(256, 0.0f);
    float* outputs[2] = {left.data(), right.data()};
    double energy = 0.0;
    for (int block = 0; block < 20; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        engine.process(outputs, 2, 256, transport);
        for (float s : left) energy += s * s;
    }
    CHECK(engine.isPlaying());
    CHECK(energy > 1.0);

    // Tempo sync test: loop sample at 120 BPM in a 180 BPM host should finish sooner.
    auto loop_buf = std::make_shared<AudioBuffer>();
    loop_buf->sample_rate = 48000;
    loop_buf->channels = 2;
    loop_buf->frames = 48000; // 1s
    loop_buf->data.assign(static_cast<size_t>(loop_buf->frames) * 2, 0.0f);
    for (uint32_t i = 0; i < loop_buf->frames; ++i) {
        const float s = sineAt(220.0f, 48000.0f, i, 0.4f);
        loop_buf->data[i] = s;
        loop_buf->data[loop_buf->frames + i] = s;
    }
    AudioCommand loop_cmd;
    loop_cmd.type = AudioCmdType::LoadAndPlay;
    loop_cmd.buffer = loop_buf;
    loop_cmd.sample_bpm = 120.0;
    loop_cmd.sample_is_loop = true;
    loop_cmd.sample_key = 0;
    loop_cmd.params.tempo_sync_mode = TempoSyncMode::On;
    loop_cmd.params.fade_in_frames = 8;
    loop_cmd.params.fade_out_frames = 8;
    CHECK(engine.pushCommand(std::move(loop_cmd)));
    transport.tempo_bpm = 150.0; // ratio 1.25 (stays inside half/double auto-fit window)
    int blocks = 0;
    float peak = 0.0f;
    for (int block = 0; block < 300; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        engine.process(outputs, 2, 256, transport);
        for (float s : left) peak = std::max(peak, std::fabs(s));
        ++blocks;
        if (!engine.isPlaying()) break;
    }
    CHECK(peak > 0.01f);
    // At 1.25x speed, 48000 source frames should take ~150 blocks of 256 plus
    // ~12 blocks of stretcher output latency/fade.
    if (!(blocks >= 140 && blocks <= 185)) {
        std::printf("playback tempo test: blocks=%d peak=%f playing=%d\n", blocks, peak, engine.isPlaying() ? 1 : 0);
    }
    CHECK(blocks >= 140 && blocks <= 185);
    engine.drainGarbage();

    // Quantize start: with project at 0.25 quarter notes @120 BPM and 1-beat grid,
    // playback must wait 0.375s (18000 frames) before starting.
    {
        PlaybackEngine quant_engine;
        quant_engine.prepare(48000.0, 256);
        AudioCommand qcmd;
        qcmd.type = AudioCmdType::LoadAndPlay;
        qcmd.buffer = loop_buf;
        qcmd.params.quantize_start = true;
        qcmd.params.quantize_grid_beats = 1;
        qcmd.params.fade_in_frames = 8;
        CHECK(quant_engine.pushCommand(std::move(qcmd)));
        TransportInfo qtr;
        qtr.has_context = true;
        qtr.playing = true;
        qtr.tempo_bpm = 120.0;
        qtr.project_time_music = 0.25;
        std::vector<float> ql(256, 0.0f), qr(256, 0.0f);
        float* qout[2] = {ql.data(), qr.data()};
        double early_energy = 0.0, late_energy = 0.0;
        for (int b = 0; b < 100; ++b) {
            std::fill(ql.begin(), ql.end(), 0.0f);
            std::fill(qr.begin(), qr.end(), 0.0f);
            quant_engine.process(qout, 2, 256, qtr);
            double e = 0.0;
            for (float s : ql) e += s * s;
            if (b < 60) early_energy += e; else late_energy += e;
        }
        CHECK(early_energy < 1e-9);
        CHECK(late_energy > 0.01);
        quant_engine.drainGarbage();
    }

    // Stop command must fade out and stop.
    AudioCommand stop;
    stop.type = AudioCmdType::Stop;
    stop.params.fade_out_frames = 32;
    CHECK(engine.pushCommand(std::move(stop)));
    AudioCommand reload;
    reload.type = AudioCmdType::LoadAndPlay;
    reload.buffer = buffer;
    CHECK(engine.pushCommand(std::move(reload)));
    engine.pushCommand(AudioCommand{AudioCmdType::Stop, nullptr, PreviewParams{}, 0.0, -1, false, 0});
    engine.pushCommand(AudioCommand{AudioCmdType::Stop, nullptr, PreviewParams{}, 0.0, -1, false, 0});
    for (int block = 0; block < 10; ++block) {
        std::fill(left.begin(), left.end(), 0.0f);
        engine.process(outputs, 2, 256, transport);
    }
    engine.drainGarbage();
    CHECK(!engine.isPlaying());
}

void testOfflineRendererAndCache() {
    AudioBuffer src = makeKick();
    OfflineRenderSpec spec;
    spec.params.trim_start_frame = 0;
    spec.params.trim_end_frame = 0;
    spec.params.fade_in_frames = 20;
    spec.params.fade_out_frames = 200;
    spec.params.gain_linear = 0.8f;
    spec.params.pitch_semitones = 3.0f;
    spec.params.stretch_clean_mode = false; // deterministic repitch render
    spec.tempo_ratio = 1.25;
    const auto cache = g_tmp / "renders";
    std::filesystem::create_directories(cache);
    auto out_path = OfflineRenderer::makeRenderPath("C:/virtual/Kick_Test.wav", spec, src.sample_rate, cache);
    CHECK(out_path.extension() == ".wav");
    std::string error;
    CHECK(OfflineRenderer::renderToWav(src, spec, out_path, &error));
    if (!error.empty()) std::printf("render error: %s\n", error.c_str());
    DecodeResult decoded = Decoder::decodeFile(out_path);
    CHECK(decoded.ok());
    if (decoded.ok()) {
        CHECK(decoded.buffer->sample_rate == src.sample_rate);
        CHECK(decoded.buffer->channels == 2);
        CHECK(decoded.buffer->frames > 0);
    }
    // Clean stretch path.
    OfflineRenderSpec clean = spec;
    clean.params.stretch_clean_mode = true;
    clean.params.pitch_semitones = 2.0f;
    auto clean_path = OfflineRenderer::makeRenderPath("C:/virtual/Kick_Test.wav", clean, src.sample_rate, cache);
    CHECK(OfflineRenderer::renderToWav(src, clean, clean_path, &error));
    DecodeResult clean_decoded = Decoder::decodeFile(clean_path);
    CHECK(clean_decoded.ok());
    if (clean_decoded.ok()) CHECK(clean_decoded.buffer->frames > 1000);
    // Cache prune to very small budget must remove old renders.
    OfflineRenderer::pruneCache(cache, 1);
    std::error_code ec;
    uintmax_t remaining = 0;
    for (const auto& de : std::filesystem::directory_iterator(cache, ec)) {
        remaining += de.file_size(ec);
    }
    CHECK(remaining == 0);
}

void testAnalysisEngine() {
    const std::filesystem::path folder = g_tmp / "library";
    std::filesystem::create_directories(folder);
    AudioBuffer kick = makeKick();
    std::vector<float> kick_interleaved = kick.data;
    writeWavFile(folder / "Kick_Main_120bpm.wav", kick.sample_rate, 1, kick.frames, kick_interleaved);
    AudioBuffer loop = makeClickLoop();
    writeWavFile(folder / "Drum_Loop_120bpm.wav", loop.sample_rate, 2, loop.frames, loop.data);

    const auto db_path = g_tmp / "engine.db";
    const auto index_dir = g_tmp / "engine_index";
    AnalysisEngine engine(db_path, index_dir, g_tmp / "missing_model.onnx");
    CHECK(engine.start());
    const int64_t folder_id = engine.addWatchedFolder(utf8FromPath(folder));
    CHECK(folder_id > 0);
    bool done = false;
    for (int i = 0; i < 200; ++i) {
        auto p = engine.progress();
        if (!p.analyzing && p.total_jobs >= 2 && p.completed_jobs >= p.total_jobs) {
            done = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(done);
    CHECK(engine.rebuildIndexNow());
    MmapStore store(engine.indexPath());
    CHECK(store.reloadIfChanged());
    auto snap = store.current();
    CHECK(snap && snap->sampleCount() == 2);
    if (snap && snap->sampleCount() == 2) {
        for (uint32_t i = 0; i < 2; ++i) {
            CHECK(snap->stage(i) >= 2);
            CHECK(snap->durationMs(i) > 0);
            CHECK(snap->peakIndex(i) != 0xFFFFFFFFu);
            CHECK(snap->categoryId(i) != 0);
        }
        PeakStore peaks(engine.peaksPath());
        CHECK(peaks.reloadIfChanged());
        auto peak_snap = peaks.current();
        CHECK(peak_snap && peak_snap->valid());
        if (peak_snap) {
            std::array<PeakPair, kPeakCount> data{};
            CHECK(peak_snap->readPeaks(snap->peakIndex(0), data));
        }
    }
    // Rename/move detection should preserve sample ID and analysis results.
    const auto old_path = folder / "Drum_Loop_120bpm.wav";
    const auto new_path = folder / "Drum_Loop_Renamed_120bpm.wav";
    auto before = engine.database().getSampleByPath(utf8FromPath(old_path));
    CHECK(before.has_value());
    std::error_code ec;
    std::filesystem::rename(old_path, new_path, ec);
    CHECK(!ec);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    engine.requestScanFolder(folder_id, utf8FromPath(folder));
    bool moved = false;
    for (int i = 0; i < 100; ++i) {
        auto after = engine.database().getSampleByPath(utf8FromPath(new_path));
        if (after && before && after->id == before->id) { moved = true; break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    CHECK(moved);
    engine.shutdown();
}

} // namespace

int main() {
    g_tmp = std::filesystem::temp_directory_path() / "cratesift_test_workspace";
    std::error_code ec;
    std::filesystem::remove_all(g_tmp, ec);
    std::filesystem::create_directories(g_tmp, ec);

    testDecodeAndAnalysis();
    testIndexAndSearch();
    testPlaybackEngine();
    testOfflineRendererAndCache();
    testAnalysisEngine();

    std::filesystem::remove_all(g_tmp, ec);
    if (g_failures == 0) {
        std::printf("All cratesift core tests passed.\n");
        return 0;
    }
    std::printf("%d test(s) failed.\n", g_failures);
    return 1;
}
