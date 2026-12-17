#pragma once

#include "core/analysis/worker_pool.hpp"
#include "core/common/types.hpp"
#include "core/index/mmap_store.hpp"
#include "core/index/search_engine.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace cratesift::ui {

struct DawInfo {
    double bpm = 120.0;
    double project_time_music = 0.0;
    bool playing = false;
    bool tempo_valid = false;
};

struct SessionState {
    PreviewParams preview;
    uint32_t selected_sample_id = 0;
    float window_width = 1200.0f;
    float window_height = 780.0f;
    std::string search_query;
};

// Decouples the Dear ImGui view from the VST3 controller.
class AppController {
public:
    virtual ~AppController() = default;

    virtual AnalysisEngine* analysisEngine() = 0;
    virtual MmapStore* indexStore() = 0;
    virtual PeakStore* peakStore() = 0;
    virtual SearchEngine* searchEngine() = 0;
    virtual DawInfo dawInfo() const = 0;
    virtual SessionState& session() = 0;
    // Polls processor/loader state from the UI thread (throttled internally).
    virtual void pollProcessor() = 0;

    // Loads the sample at snapshot index and starts immediate (or quantized) preview.
    virtual void previewSelectedSample(uint32_t snapshot_index, bool retrigger) = 0;
    virtual void stopPreview() = 0;
    // Call after mutating session().preview parameters.
    virtual void updatePreviewParams() = 0;
    virtual void requestPrefetch(const std::vector<std::string>& utf8_paths) = 0;
    // Requests an async offline render of the selected sample with current parameters.
    virtual void requestRender() = 0;
    // Returns the most recent finished processed WAV path for the original path, or empty.
    virtual std::string renderedPathFor(const std::string& original_path) = 0;

    virtual void toggleFavorite(uint32_t snapshot_index) = 0;
    virtual void setCategoryOverride(uint32_t snapshot_index, uint16_t category_id,
                                     uint8_t sample_type) = 0;
    virtual std::string statusText() const = 0;
};

} // namespace cratesift::ui
