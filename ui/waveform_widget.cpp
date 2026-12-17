#include "ui/waveform_widget.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cratesift::ui {

void WaveformWidget::setPeaks(const std::array<PeakPair, kPeakCount>& peaks, uint32_t duration_ms,
                              uint32_t sample_rate) {
    peaks_ = peaks;
    has_peaks_ = true;
    duration_ms_ = duration_ms;
    sample_rate_ = sample_rate > 0 ? sample_rate : 44100;
}

void WaveformWidget::clear() {
    has_peaks_ = false;
    peaks_.fill(PeakPair{0, 0});
    duration_ms_ = 0;
    drag_mode_ = 0;
    resetZoom();
}

float WaveformWidget::frameToX(double frame, uint32_t total_frames, float x0, float width) const {
    const double norm = static_cast<double>(frame) / static_cast<double>(std::max<uint32_t>(1, total_frames));
    const double span = std::max(1e-6, static_cast<double>(view_end_ - view_begin_));
    return x0 + static_cast<float>((norm - view_begin_) / span) * width;
}

double WaveformWidget::xToFrame(float x, uint32_t total_frames, float x0, float width) const {
    const double t = std::clamp(static_cast<double>(x - x0) / std::max(1.0, static_cast<double>(width)), 0.0, 1.0);
    const double norm = static_cast<double>(view_begin_) + t * static_cast<double>(view_end_ - view_begin_);
    return std::clamp(norm * static_cast<double>(std::max<uint32_t>(1, total_frames)), 0.0,
                      static_cast<double>(total_frames));
}

void WaveformWidget::autoTrimSilence(PreviewParams& params, uint32_t total_frames) const {
    if (!has_peaks_ || total_frames == 0) return;
    int first = -1, last = -1;
    for (uint32_t i = 0; i < kPeakCount; ++i) {
        const int amp = std::max(std::abs(static_cast<int>(peaks_[i].min)),
                                 std::abs(static_cast<int>(peaks_[i].max)));
        if (amp > 2) {
            if (first < 0) first = static_cast<int>(i);
            last = static_cast<int>(i);
        }
    }
    if (first < 0) {
        params.trim_start_frame = 0;
        params.trim_end_frame = 0;
        return;
    }
    const uint32_t start = static_cast<uint32_t>(static_cast<uint64_t>(first) * total_frames / kPeakCount);
    uint32_t end = static_cast<uint32_t>(static_cast<uint64_t>(last + 1) * total_frames / kPeakCount);
    if (end <= start) end = std::min(total_frames, start + 1);
    params.trim_start_frame = start;
    params.trim_end_frame = end >= total_frames ? 0 : end;
    const uint32_t length = (params.trim_end_frame == 0 ? total_frames : params.trim_end_frame) - start;
    params.fade_in_frames = std::min(params.fade_in_frames, length);
    params.fade_out_frames = std::min(params.fade_out_frames, length);
}

bool WaveformWidget::draw(const char* id, PreviewParams& params, uint32_t total_frames,
                          uint32_t sample_rate, float width, float height) {
    if (total_frames == 0) total_frames = 1;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(64.0f, width), std::max(64.0f, height));
    ImDrawList* dl = ImGui::GetWindowDrawList();

    dl->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(13, 17, 23, 255), 5.0f);
    dl->AddRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), IM_COL32(42, 52, 66, 255), 5.0f);

    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();

    // Wheel zoom around the cursor position.
    if (hovered && io.MouseWheel != 0.0f) {
        const float mx = std::clamp((io.MousePos.x - origin.x) / size.x, 0.0f, 1.0f);
        const float center = view_begin_ + mx * (view_end_ - view_begin_);
        const float factor = io.MouseWheel > 0.0f ? 0.82f : 1.0f / 0.82f;
        float span = std::clamp((view_end_ - view_begin_) * factor, 0.02f, 1.0f);
        view_begin_ = center - mx * span;
        view_end_ = view_begin_ + span;
        if (view_begin_ < 0.0f) { view_end_ -= view_begin_; view_begin_ = 0.0f; }
        if (view_end_ > 1.0f) { view_begin_ -= (view_end_ - 1.0f); view_end_ = 1.0f; view_begin_ = std::max(0.0f, view_begin_); }
    }

    const uint32_t frame_end = params.trim_end_frame == 0 ? total_frames
                                                          : std::min<uint32_t>(params.trim_end_frame, total_frames);
    const uint32_t frame_start = std::min<uint32_t>(params.trim_start_frame, frame_end > 0 ? frame_end - 1 : 0);
    const float x_start = frameToX(frame_start, total_frames, origin.x, size.x);
    const float x_end = frameToX(frame_end, total_frames, origin.x, size.x);
    const float x_fade_in = frameToX(std::min<double>(frame_start + params.fade_in_frames, total_frames), total_frames, origin.x, size.x);
    const float x_fade_out = frameToX(std::max<double>(static_cast<double>(frame_end) - params.fade_out_frames, 0.0), total_frames, origin.x, size.x);

    const float mid_y = origin.y + size.y * 0.5f;
    const float half_h = size.y * 0.42f;

    // Waveform peaks (only visible part of the zoom window).
    if (has_peaks_) {
        for (uint32_t p = 0; p < kPeakCount; ++p) {
            const double p0 = static_cast<double>(p) / kPeakCount;
            const double p1 = static_cast<double>(p + 1) / kPeakCount;
            if (p1 < view_begin_ || p0 > view_end_) continue;
            const float x0 = origin.x + static_cast<float>((p0 - view_begin_) / (view_end_ - view_begin_)) * size.x;
            const float x1 = origin.x + static_cast<float>((p1 - view_begin_) / (view_end_ - view_begin_)) * size.x;
            const float xa = std::max(origin.x, std::min(x0, origin.x + size.x));
            const float xb = std::max(origin.x + 1.0f, std::min(x1, origin.x + size.x));
            const float y_max = mid_y - (static_cast<float>(peaks_[p].max) / 127.0f) * half_h;
            const float y_min = mid_y - (static_cast<float>(peaks_[p].min) / 127.0f) * half_h;
            const bool in_trim = (p1 * total_frames >= frame_start && p0 * total_frames <= frame_end);
            const ImU32 color = in_trim ? IM_COL32(64, 196, 178, 235) : IM_COL32(74, 86, 104, 170);
            const float y0 = std::min(y_min, y_max);
            const float y1 = std::max(y_min, y_max);
            dl->AddRectFilled(ImVec2(xa, y0), ImVec2(std::max(xa + 1.0f, xb - 0.5f), std::max(y1, y0 + 1.0f)), color, 1.0f);
        }
    } else {
        const char* msg = "Select a sample to view waveform";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(origin.x + (size.x - ts.x) * 0.5f, origin.y + (size.y - ts.y) * 0.5f),
                    IM_COL32(110, 122, 140, 255), msg);
    }

    // Center line.
    dl->AddLine(ImVec2(origin.x, mid_y), ImVec2(origin.x + size.x, mid_y), IM_COL32(42, 52, 66, 130), 1.0f);

    // Dim regions outside the trim selection.
    const ImU32 shade = IM_COL32(6, 8, 12, 150);
    if (x_start > origin.x) dl->AddRectFilled(origin, ImVec2(std::clamp(x_start, origin.x, origin.x + size.x), origin.y + size.y), shade);
    if (x_end < origin.x + size.x) dl->AddRectFilled(ImVec2(std::clamp(x_end, origin.x, origin.x + size.x), origin.y), ImVec2(origin.x + size.x, origin.y + size.y), shade);

    // Trim and fade handles.
    const ImU32 trim_color = IM_COL32(110, 231, 213, 255);
    const ImU32 fade_color = IM_COL32(250, 180, 80, 235);
    auto draw_handle = [&](float x, ImU32 color, const char* label, bool top) {
        const float cx = std::clamp(x, origin.x + 1.0f, origin.x + size.x - 1.0f);
        dl->AddLine(ImVec2(cx, origin.y), ImVec2(cx, origin.y + size.y), color, 2.0f);
        const ImVec2 p0(cx, origin.y + (top ? 0.0f : size.y));
        const ImVec2 p1(cx - 5.0f, origin.y + (top ? 9.0f : size.y - 9.0f));
        const ImVec2 p2(cx + 5.0f, origin.y + (top ? 9.0f : size.y - 9.0f));
        dl->AddTriangleFilled(p0, p1, p2, color);
        if (label) dl->AddText(ImVec2(cx + 4.0f, top ? origin.y + 8.0f : origin.y + size.y - 22.0f), color, label);
    };
    draw_handle(x_start, trim_color, "S", true);
    draw_handle(x_end, trim_color, "E", true);
    draw_handle(x_fade_in, fade_color, "FI", false);
    draw_handle(x_fade_out, fade_color, "FO", false);

    // Start / continue handle dragging.
    const ImVec2 mouse = io.MousePos;
    if (ImGui::IsItemActivated()) {
        if (std::fabs(mouse.x - x_start) <= 8.0f) drag_mode_ = 1;
        else if (std::fabs(mouse.x - x_end) <= 8.0f) drag_mode_ = 2;
        else if (std::fabs(mouse.x - x_fade_in) <= 8.0f) drag_mode_ = 3;
        else if (std::fabs(mouse.x - x_fade_out) <= 8.0f) drag_mode_ = 4;
        else drag_mode_ = 0;
    }
    if (!ImGui::IsItemActive()) drag_mode_ = 0;

    bool changed = false;
    if (drag_mode_ != 0 && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const uint32_t min_gap = std::max<uint32_t>(1, sample_rate_ / 1000);
        const uint32_t frame = static_cast<uint32_t>(std::clamp(xToFrame(mouse.x, total_frames, origin.x, size.x), 0.0,
                                                                static_cast<double>(total_frames)));
        const uint32_t cur_end = frame_end;
        if (drag_mode_ == 1) {
            const uint32_t new_start = std::min(frame, cur_end > min_gap ? cur_end - min_gap : 0);
            if (new_start != params.trim_start_frame) { params.trim_start_frame = new_start; changed = true; }
            const uint32_t len = cur_end - params.trim_start_frame;
            params.fade_in_frames = std::min(params.fade_in_frames, len);
            params.fade_out_frames = std::min(params.fade_out_frames, len);
        } else if (drag_mode_ == 2) {
            uint32_t new_end = std::max(frame, frame_start + min_gap);
            new_end = std::min(new_end, total_frames);
            const uint32_t stored = new_end >= total_frames ? 0 : new_end;
            if (stored != params.trim_end_frame) { params.trim_end_frame = stored; changed = true; }
            const uint32_t len = (stored == 0 ? total_frames : stored) - frame_start;
            params.fade_in_frames = std::min(params.fade_in_frames, len);
            params.fade_out_frames = std::min(params.fade_out_frames, len);
        } else if (drag_mode_ == 3) {
            const uint32_t len = cur_end - frame_start;
            const uint32_t new_fade = std::min<uint32_t>(frame > frame_start ? frame - frame_start : 0, len);
            if (new_fade != params.fade_in_frames) { params.fade_in_frames = new_fade; changed = true; }
        } else if (drag_mode_ == 4) {
            const uint32_t len = cur_end - frame_start;
            const uint32_t new_fade = std::min<uint32_t>(frame < cur_end ? cur_end - frame : 0, len);
            if (new_fade != params.fade_out_frames) { params.fade_out_frames = new_fade; changed = true; }
        }
    }

    // Timer readout in the corner.
    char info[96];
    const double len_sec = static_cast<double>(frame_end - frame_start) / std::max<uint32_t>(1, sample_rate);
    std::snprintf(info, sizeof(info), "%.2fs  zoom %.0f%%  (wheel to zoom)", len_sec,
                  100.0f / std::max(0.01f, view_end_ - view_begin_));
    dl->AddText(ImVec2(origin.x + 8.0f, origin.y + size.y - 20.0f), IM_COL32(140, 155, 175, 220), info);
    return changed;
}

} // namespace cratesift::ui
