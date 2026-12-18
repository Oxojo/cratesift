#pragma once

#include "core/audio/playback_engine.hpp"
#include "core/audio/preview_cache.hpp"
#include "plugin_vst3/messages.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cratesift::vst {

struct ServiceDawInfo {
    double bpm = 120.0;
    double project_time_music = 0.0;
    bool playing = false;
    bool tempo_valid = false;
};

// Owns decoding, LRU cache, garbage draining and offline rendering on the
// Preview / Loader thread. The only producer of PlaybackEngine commands.
class PreviewService {
public:
    using DawInfoProvider = std::function<ServiceDawInfo()>;
    using DawInfoCallback = std::function<void(const ServiceDawInfo&)>;
    using HostParamApplier = std::function<void(vstmsg::WireParams&)>;
    using RenderCallback = std::function<void(const std::string& src, const std::string& out, bool ok,
                                              int64_t generation)>;

    PreviewService(PlaybackEngine& engine, std::filesystem::path render_cache_dir,
                   DawInfoProvider daw_provider, DawInfoCallback daw_callback,
                   HostParamApplier param_applier, RenderCallback render_callback,
                   size_t preview_cache_bytes = 64ull * 1024 * 1024,
                   uint64_t render_cache_limit_bytes = 1024ull * 1024 * 1024);
    ~PreviewService();
    PreviewService(const PreviewService&) = delete;
    PreviewService& operator=(const PreviewService&) = delete;

    void start();
    void stop();

    void loadAndPlay(const std::string& path, const vstmsg::WireParams& wire);
    void updateParams(const vstmsg::WireParams& wire);
    void stopPlayback();
    void seek(uint32_t frame);
    void prefetch(const std::vector<std::string>& paths);
    void render(const std::string& path, const vstmsg::WireParams& wire, int64_t generation = 0);
    void resetEngine();

private:
    enum class TaskType { LoadAndPlay, UpdateParams, Stop, Seek, Prefetch, Render, Reset };
    struct Task {
        TaskType type = TaskType::Stop;
        std::string path;
        std::string out_path;
        std::vector<std::string> paths;
        vstmsg::WireParams wire;
        uint32_t seek_frame = 0;
        int64_t generation = 0;
    };

    void enqueue(Task&& task);
    void loop();
    void execute(const Task& task);
    void tick();
    void applyCurrentWireToEngine(bool load);
    static vstmsg::WireParams sanitizeWire(const vstmsg::WireParams& wire);

    PlaybackEngine& engine_;
    std::filesystem::path render_cache_dir_;
    DawInfoProvider daw_provider_;
    DawInfoCallback daw_callback_;
    HostParamApplier param_applier_;
    RenderCallback render_callback_;
    PreviewCache cache_{64ull * 1024 * 1024};
    uint64_t render_cache_limit_bytes_ = 1024ull * 1024 * 1024;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Task> tasks_;
    std::thread thread_;
    bool running_ = false;

    vstmsg::WireParams current_wire_;
    vstmsg::WireParams last_sent_wire_;
    std::string current_path_;
    bool has_current_ = false;
    int render_counter_ = 0;
    int tick_counter_ = 0;
};

} // namespace cratesift::vst
