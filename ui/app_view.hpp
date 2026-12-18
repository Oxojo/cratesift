#pragma once

#include "core/analysis/worker_pool.hpp"
#include "core/index/mmap_store.hpp"
#include "ui/app_controller.hpp"
#include "ui/waveform_widget.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace cratesift::ui {

class AppView {
public:
    explicit AppView(AppController* controller);
    ~AppView();

    // Called from the renderer each frame. native_window is HWND / NSView* for native D&D.
    void draw(float width, float height, void* native_window);
    // Returns a file drag requested during the last draw; the renderer starts the
    // blocking OS drag session after the ImGui frame has been rendered.
    std::string consumePendingDrag();

private:
    struct PendingFolders {
        std::mutex mutex;
        std::vector<std::string> paths;
    };

    void processPendingState();
    void refreshSearchAndStats(const std::shared_ptr<MmapSnapshot>& snap);
    void drawTopBar(float width, const std::shared_ptr<MmapSnapshot>& snap);
    void drawSidebar(float width, float height, const std::shared_ptr<MmapSnapshot>& snap);
    void drawSampleList(float width, float height, const std::shared_ptr<MmapSnapshot>& snap,
                        const std::shared_ptr<PeakSnapshot>& peaks, void* native_window);
    void drawWaveformDock(float width, float height, const std::shared_ptr<MmapSnapshot>& snap,
                          void* native_window);
    void drawStatusBar(float width);
    void selectRow(int row, bool play, const std::shared_ptr<MmapSnapshot>& snap);
    void handleShortcuts(const std::shared_ptr<MmapSnapshot>& snap);
    void loadWaveformPeaks(const std::shared_ptr<MmapSnapshot>& snap,
                           const std::shared_ptr<PeakSnapshot>& peaks);
    void triggerParamsUpdate();
    void drawRow(int row, uint32_t snapshot_index, float row_width,
                 const std::shared_ptr<MmapSnapshot>& snap,
                 const std::shared_ptr<PeakSnapshot>& peaks, void* native_window);

    AppController* controller_ = nullptr;
    std::shared_ptr<PendingFolders> pending_ = std::make_shared<PendingFolders>();
    WaveformWidget waveform_;

    char search_buf_[512] = {};
    std::string last_query_;
    const MmapSnapshot* last_snapshot_ptr_ = nullptr;

    int type_filter_ = 0; // 0 all, 1 one-shot, 2 loop, 3 favorites
    uint16_t category_filter_ = 0;
    int64_t folder_filter_ = -1;
    int tag_filter_bit_ = -1;
    bool query_dirty_ = true;

    std::vector<uint32_t> results_;
    int selected_row_ = -1;
    uint32_t selected_sample_id_ = 0;
    bool previewing_ = false;
    bool focus_search_ = false;

    // Cached statistics for the current snapshot.
    const MmapSnapshot* stats_snapshot_ptr_ = nullptr;
    uint32_t total_count_ = 0;
    uint32_t oneshot_count_ = 0;
    uint32_t loop_count_ = 0;
    uint32_t fav_count_ = 0;
    std::array<uint32_t, 8> major_counts_{};
    std::unordered_map<uint16_t, uint32_t> minor_counts_;

    std::vector<WatchedFolder> watched_folders_;
    std::vector<std::pair<int64_t, std::string>> tags_;
    std::unordered_map<int64_t, int> tag_bits_;
    double last_sidebar_refresh_ = -10.0;

    // Waveform dock state.
    uint32_t loaded_peak_sample_id_ = 0xFFFFFFFFu;
    const PeakSnapshot* loaded_peak_ptr_ = nullptr;
    std::array<PeakPair, kPeakCount> current_peaks_{};
    uint32_t current_duration_ms_ = 0;
    uint32_t current_sample_rate_ = 0;
    bool has_current_peaks_ = false;
    bool render_dirty_ = false;

    // Row drag / native DnD state.
    uint32_t drag_sample_index_ = 0xFFFFFFFFu;
    bool drag_started_ = false;
    bool grip_drag_started_ = false;
    bool folder_dialog_open_ = false;

    std::string pending_drag_path_;
    std::string local_status_;
    double local_status_time_ = 0.0;
    float gain_db_ui_ = 0.0f;
    bool gain_db_ui_synced_ = false;
    bool first_frame_ = true;
};

} // namespace cratesift::ui
