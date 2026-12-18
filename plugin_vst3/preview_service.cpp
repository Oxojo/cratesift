#include "plugin_vst3/preview_service.hpp"

#include "core/audio/decoder.hpp"
#include "core/audio/offline_renderer.hpp"
#include "core/common/paths.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace cratesift::vst {

PreviewService::PreviewService(PlaybackEngine& engine, std::filesystem::path render_cache_dir,
                               DawInfoProvider daw_provider, DawInfoCallback daw_callback,
                               HostParamApplier param_applier, RenderCallback render_callback,
                               size_t preview_cache_bytes, uint64_t render_cache_limit_bytes)
    : engine_(engine),
      render_cache_dir_(std::move(render_cache_dir)),
      daw_provider_(std::move(daw_provider)),
      daw_callback_(std::move(daw_callback)),
      param_applier_(std::move(param_applier)),
      render_callback_(std::move(render_callback)),
      render_cache_limit_bytes_(render_cache_limit_bytes) {
    if (render_cache_dir_.empty()) render_cache_dir_ = renderCacheDir();
    if (preview_cache_bytes >= 8ull * 1024 * 1024) cache_.setMaxBytes(preview_cache_bytes);
}

PreviewService::~PreviewService() { stop(); }

void PreviewService::start() {
    if (running_) return;
    OfflineRenderer::pruneCache(render_cache_dir_, render_cache_limit_bytes_);
    running_ = true;
    thread_ = std::thread([this]() { loop(); });
}

void PreviewService::stop() {
    if (!running_) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        tasks_.clear();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

vstmsg::WireParams PreviewService::sanitizeWire(const vstmsg::WireParams& wire) {
    vstmsg::WireParams w = wire;
    if (w.fade_in_frames > 10'000'000u) w.fade_in_frames = 48;
    if (w.fade_out_frames > 10'000'000u) w.fade_out_frames = 48;
    if (w.quantize_grid_beats <= 0) w.quantize_grid_beats = 1;
    if (!(w.gain_linear >= 0.0f && w.gain_linear <= 16.0f)) w.gain_linear = 1.0f;
    if (!(w.pitch_semitones >= -24.0f && w.pitch_semitones <= 24.0f)) w.pitch_semitones = 0.0f;
    if (!(w.tempo_ratio >= 0.25f && w.tempo_ratio <= 4.0f)) w.tempo_ratio = 1.0f;
    return w;
}

void PreviewService::enqueue(Task&& task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        tasks_.push_back(std::move(task));
    }
    cv_.notify_one();
}

void PreviewService::loadAndPlay(const std::string& path, const vstmsg::WireParams& wire) {
    Task t;
    t.type = TaskType::LoadAndPlay;
    t.path = path;
    t.wire = sanitizeWire(wire);
    enqueue(std::move(t));
}

void PreviewService::updateParams(const vstmsg::WireParams& wire) {
    Task t;
    t.type = TaskType::UpdateParams;
    t.wire = sanitizeWire(wire);
    enqueue(std::move(t));
}

void PreviewService::stopPlayback() {
    Task t;
    t.type = TaskType::Stop;
    enqueue(std::move(t));
}

void PreviewService::seek(uint32_t frame) {
    Task t;
    t.type = TaskType::Seek;
    t.seek_frame = frame;
    enqueue(std::move(t));
}

void PreviewService::prefetch(const std::vector<std::string>& paths) {
    Task t;
    t.type = TaskType::Prefetch;
    t.paths = paths;
    enqueue(std::move(t));
}

void PreviewService::render(const std::string& path, const vstmsg::WireParams& wire,
                            int64_t generation) {
    Task t;
    t.type = TaskType::Render;
    t.path = path;
    t.wire = sanitizeWire(wire);
    t.generation = generation;
    // Coalesce pending renders: only the newest request matters for D&D.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) return;
        tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
                                    [](const Task& existing) { return existing.type == TaskType::Render; }),
                     tasks_.end());
        tasks_.push_back(std::move(t));
    }
    cv_.notify_one();
}

void PreviewService::resetEngine() {
    Task t;
    t.type = TaskType::Reset;
    enqueue(std::move(t));
}

void PreviewService::loop() {
    while (true) {
        Task task;
        bool has_task = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(50),
                         [this]() { return !running_ || !tasks_.empty(); });
            if (!running_) break;
            if (!tasks_.empty()) {
                task = std::move(tasks_.front());
                tasks_.pop_front();
                has_task = true;
            }
        }
        if (has_task) execute(task);
        tick();
    }
}

void PreviewService::applyCurrentWireToEngine(bool /*load*/) {
    if (!has_current_ && current_path_.empty()) return;
    AudioCommand cmd;
    cmd.type = AudioCmdType::UpdateParams;
    int sample_key = -1;
    cmd.params = vstmsg::decodeWire(current_wire_, &cmd.sample_bpm, &sample_key,
                                    &cmd.sample_is_loop, nullptr, nullptr);
    cmd.sample_key = static_cast<int8_t>(sample_key);
    engine_.pushCommand(std::move(cmd));
    last_sent_wire_ = current_wire_;
}

void PreviewService::execute(const Task& task) {
    switch (task.type) {
        case TaskType::LoadAndPlay: {
            std::string error;
            auto buffer = cache_.getOrLoad(task.path, &error);
            if (!buffer) {
                logWarn("preview decode failed: " + error + " (" + task.path + ")");
                return;
            }
            current_path_ = task.path;
            current_wire_ = task.wire;
            has_current_ = true;
            AudioCommand cmd;
            cmd.type = AudioCmdType::LoadAndPlay;
            cmd.buffer = buffer;
            int sample_key = -1;
            cmd.params = vstmsg::decodeWire(task.wire, &cmd.sample_bpm, &sample_key,
                                            &cmd.sample_is_loop, nullptr, nullptr);
            cmd.sample_key = static_cast<int8_t>(sample_key);
            engine_.pushCommand(std::move(cmd));
            last_sent_wire_ = current_wire_;
            break;
        }
        case TaskType::UpdateParams: {
            current_wire_ = task.wire;
            if (has_current_) applyCurrentWireToEngine(false);
            break;
        }
        case TaskType::Stop: {
            PreviewParams p = vstmsg::decodeWire(current_wire_);
            AudioCommand cmd;
            cmd.type = AudioCmdType::Stop;
            cmd.params = p;
            engine_.pushCommand(std::move(cmd));
            break;
        }
        case TaskType::Seek: {
            AudioCommand cmd;
            cmd.type = AudioCmdType::Seek;
            cmd.params = vstmsg::decodeWire(current_wire_);
            cmd.seek_frame = task.seek_frame;
            engine_.pushCommand(std::move(cmd));
            break;
        }
        case TaskType::Prefetch: {
            cache_.prefetch(task.paths);
            break;
        }
        case TaskType::Render: {
            std::string error;
            auto buffer = cache_.getOrLoad(task.path, &error);
            if (!buffer) {
                if (render_callback_) render_callback_(task.path, {}, false, task.generation);
                break;
            }
            OfflineRenderSpec spec;
            spec.params = vstmsg::decodeWire(task.wire);
            spec.tempo_ratio = task.wire.tempo_ratio > 0.0f ? task.wire.tempo_ratio : 1.0;
            spec.sample_key = task.wire.sample_key;
            std::filesystem::path out = OfflineRenderer::makeRenderPath(
                pathFromUtf8(task.path), spec, buffer->sample_rate, render_cache_dir_);
            bool ok = OfflineRenderer::renderToWav(*buffer, spec, out, &error);
            if (!ok) logWarn("offline render failed: " + error);
            if (render_callback_) {
                render_callback_(task.path, ok ? utf8FromPath(out) : std::string(), ok, task.generation);
            }
            if (++render_counter_ % 16 == 0) {
                OfflineRenderer::pruneCache(render_cache_dir_, render_cache_limit_bytes_);
            }
            break;
        }
        case TaskType::Reset: {
            engine_.reset();
            break;
        }
    }
}

void PreviewService::tick() {
    engine_.drainGarbage();
    if (daw_provider_ && daw_callback_ && (tick_counter_++ % 2 == 0)) {
        daw_callback_(daw_provider_());
    }
    // Merge host-automated plugin parameters into the current preview settings.
    if (has_current_ && param_applier_) {
        vstmsg::WireParams updated = current_wire_;
        param_applier_(updated);
        updated = sanitizeWire(updated);
        if (std::memcmp(&updated, &current_wire_, sizeof(updated)) != 0) {
            current_wire_ = updated;
            applyCurrentWireToEngine(false);
        }
    }
}

} // namespace cratesift::vst
