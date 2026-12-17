#pragma once

#include "core/common/types.hpp"
#include "core/index/soa_format.hpp"

#include <array>
#include <cstdint>

namespace cratesift::ui {

// Zoomable waveform and non-destructive trim / fade editor drawn with ImDrawList.
class WaveformWidget {
public:
    void setPeaks(const std::array<PeakPair, kPeakCount>& peaks, uint32_t duration_ms, uint32_t sample_rate);
    void clear();
    bool hasPeaks() const { return has_peaks_; }

    // Returns true when the user edited trim/fade parameters this frame.
    bool draw(const char* id, PreviewParams& params, uint32_t total_frames, uint32_t sample_rate,
              float width, float height);

    void autoTrimSilence(PreviewParams& params, uint32_t total_frames) const;
    void resetZoom() { view_begin_ = 0.0f; view_end_ = 1.0f; }

private:
    float frameToX(double frame, uint32_t total_frames, float x0, float width) const;
    double xToFrame(float x, uint32_t total_frames, float x0, float width) const;

    std::array<PeakPair, kPeakCount> peaks_{};
    bool has_peaks_ = false;
    uint32_t duration_ms_ = 0;
    uint32_t sample_rate_ = 44100;
    float view_begin_ = 0.0f;
    float view_end_ = 1.0f;
    int drag_mode_ = 0; // 0 none, 1 trim start, 2 trim end, 3 fade in, 4 fade out
};

} // namespace cratesift::ui
