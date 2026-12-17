#include "ui/app_view.hpp"

#include "core/analysis/taxonomy.hpp"
#include "core/common/music.hpp"
#include "core/common/paths.hpp"
#include "core/platform/file_dialog.hpp"
#include "core/platform/native_dnd.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cratesift::ui {

namespace {

constexpr float kRowHeight = 28.0f;
constexpr const char* kAppTitle = "CRATESIFT";
constexpr const char* kSearchHint = "Search: kick -loop bpm:120-130 key:Fm type:loop fav:1 cat:drums/kick";

ImU32 majorColor(uint8_t major) {
    switch (major) {
        case 1: return IM_COL32(240, 148, 72, 255);  // Drums
        case 2: return IM_COL32(86, 160, 240, 255);  // Bass
        case 3: return IM_COL32(178, 132, 242, 255); // Synth / Keys
        case 4: return IM_COL32(104, 200, 132, 255); // Instrument
        case 5: return IM_COL32(238, 118, 168, 255); // Vocal
        case 6: return IM_COL32(236, 102, 102, 255); // FX / Foley
        default: return IM_COL32(130, 142, 158, 255);
    }
}

std::string formatDuration(uint32_t ms) {
    char buf[48];
    if (ms < 60000) {
        std::snprintf(buf, sizeof(buf), "%.2fs", static_cast<double>(ms) / 1000.0);
    } else {
        const uint32_t total_s = ms / 1000;
        std::snprintf(buf, sizeof(buf), "%u:%02u", total_s / 60, total_s % 60);
    }
    return buf;
}

std::string fileNameFromPath(std::string_view path) {
    const size_t pos = path.find_last_of("/\\");
    if (pos == std::string_view::npos) return std::string(path);
    return std::string(path.substr(pos + 1));
}

std::string folderDisplayName(const std::string& path) {
    std::filesystem::path p = pathFromUtf8(path);
    std::string name = utf8FromPath(p.filename());
    if (name.empty()) name = path;
    return name;
}

void textClipped(ImDrawList* dl, ImVec2 pos, ImU32 color, const std::string& text, float max_width) {
    if (max_width <= 1.0f) return;
    dl->PushClipRect(pos, ImVec2(pos.x + max_width, pos.y + 1000.0f), true);
    dl->AddText(pos, color, text.c_str());
    dl->PopClipRect();
}

} // namespace

AppView::AppView(AppController* controller) : controller_(controller) {
    search_buf_[0] = '\0';
}

AppView::~AppView() = default;

void AppView::processPendingState() {
    {
        std::vector<std::string> paths;
        {
            std::lock_guard<std::mutex> lock(pending_->mutex);
            paths.swap(pending_->paths);
        }
        for (const auto& path : paths) {
            folder_dialog_open_ = false;
            if (!path.empty()) {
                AnalysisEngine* engine = controller_ ? controller_->analysisEngine() : nullptr;
                if (engine) {
                    if (engine->addWatchedFolder(path) >= 0) {
                        local_status_ = "Added folder: " + path;
                        query_dirty_ = true;
                    } else {
                        local_status_ = "Could not add folder: " + path;
                    }
                    local_status_time_ = ImGui::GetTime();
                }
            }
        }
    }
    const double now = ImGui::GetTime();
    if (now - last_sidebar_refresh_ > 1.0) {
        last_sidebar_refresh_ = now;
        if (controller_) {
            AnalysisEngine* engine = controller_->analysisEngine();
            if (engine) {
                watched_folders_ = engine->database().watchedFolders();
                tags_ = engine->database().tags();
                tag_bits_.clear();
                for (const auto& [id, bit] : engine->database().topTagBits()) {
                    tag_bits_[id] = static_cast<int>(bit);
                }
            }
        }
    }
}

void AppView::refreshSearchAndStats(const std::shared_ptr<MmapSnapshot>& snap) {
    if (!controller_) return;
    const bool has_snap = snap && snap->valid();
    if (has_snap && snap.get() != stats_snapshot_ptr_) {
        stats_snapshot_ptr_ = snap.get();
        total_count_ = oneshot_count_ = loop_count_ = fav_count_ = 0;
        major_counts_.fill(0);
        minor_counts_.clear();
        const uint32_t n = snap->sampleCount();
        for (uint32_t i = 0; i < n; ++i) {
            ++total_count_;
            const uint8_t type = snap->sampleType(i);
            if (type == static_cast<uint8_t>(SampleType::OneShot)) ++oneshot_count_;
            else if (type == static_cast<uint8_t>(SampleType::Loop)) ++loop_count_;
            if (snap->isFavorite(i)) ++fav_count_;
            const uint16_t cid = snap->categoryId(i);
            const uint8_t major = categoryMajor(cid);
            if (major > 0 && major < major_counts_.size()) ++major_counts_[major];
            if (cid != 0) ++minor_counts_[cid];
        }
    }

    const uint32_t desired_selected = controller_->session().selected_sample_id;
    if (desired_selected != selected_sample_id_) {
        selected_sample_id_ = desired_selected;
        query_dirty_ = true;
    }

    std::string query(search_buf_);
    auto append_token = [&](const std::string& token) {
        query.push_back(' ');
        query += token;
    };
    if (type_filter_ == 1) append_token("type:oneshot");
    else if (type_filter_ == 2) append_token("type:loop");
    else if (type_filter_ == 3) append_token("fav:1");
    if (category_filter_ != 0) append_token("catid:" + std::to_string(category_filter_));
    if (folder_filter_ >= 0) append_token("folder:" + std::to_string(folder_filter_));
    if (tag_filter_bit_ >= 0) append_token("tagbit:" + std::to_string(tag_filter_bit_));

    const MmapSnapshot* snap_ptr = has_snap ? snap.get() : nullptr;
    if (query_dirty_ || query != last_query_ || snap_ptr != last_snapshot_ptr_) {
        query_dirty_ = false;
        last_query_ = query;
        last_snapshot_ptr_ = snap_ptr;
        results_.clear();
        if (has_snap && controller_->searchEngine()) {
            controller_->searchEngine()->execute(*snap, query, results_);
        }
        selected_row_ = -1;
        if (has_snap && desired_selected != 0) {
            for (size_t i = 0; i < results_.size(); ++i) {
                if (snap->sampleId(results_[i]) == desired_selected) {
                    selected_row_ = static_cast<int>(i);
                    break;
                }
            }
        }
    }
}

void AppView::selectRow(int row, bool play, const std::shared_ptr<MmapSnapshot>& snap) {
    if (!controller_ || !snap || !snap->valid()) return;
    if (row < 0 || static_cast<size_t>(row) >= results_.size()) return;
    const uint32_t snapshot_index = results_[static_cast<size_t>(row)];
    if (snapshot_index >= snap->sampleCount()) return;
    selected_row_ = row;
    const uint32_t id = snap->sampleId(snapshot_index);
    if (controller_->session().selected_sample_id != id) {
        loaded_peak_sample_id_ = 0xFFFFFFFFu;
        loaded_peak_ptr_ = nullptr;
        has_current_peaks_ = false;
        waveform_.resetZoom();
    }
    controller_->session().selected_sample_id = id;
    if (play) {
        controller_->previewSelectedSample(snapshot_index, true);
        previewing_ = true;
    }
    render_dirty_ = false;
}

void AppView::loadWaveformPeaks(const std::shared_ptr<MmapSnapshot>& snap,
                                const std::shared_ptr<PeakSnapshot>& peaks) {
    if (!controller_ || !snap || !snap->valid() || selected_row_ < 0 ||
        static_cast<size_t>(selected_row_) >= results_.size()) {
        if (has_current_peaks_) {
            has_current_peaks_ = false;
            waveform_.clear();
        }
        loaded_peak_sample_id_ = 0xFFFFFFFFu;
        loaded_peak_ptr_ = nullptr;
        return;
    }
    const uint32_t si = results_[static_cast<size_t>(selected_row_)];
    if (si >= snap->sampleCount()) return;
    const uint32_t id = snap->sampleId(si);
    if (id == loaded_peak_sample_id_ && peaks.get() == loaded_peak_ptr_) return;
    loaded_peak_sample_id_ = id;
    loaded_peak_ptr_ = peaks.get();
    has_current_peaks_ = false;
    current_peaks_.fill(PeakPair{0, 0});
    current_duration_ms_ = snap->durationMs(si);
    current_sample_rate_ = 44100;
    if (auto* engine = controller_->analysisEngine()) {
        if (auto row = engine->database().getSample(static_cast<int64_t>(id))) {
            if (row->sample_rate > 0) current_sample_rate_ = row->sample_rate;
            if (row->duration_ms > 0) current_duration_ms_ = row->duration_ms;
        }
    }
    const uint32_t peak_index = snap->peakIndex(si);
    if (peaks && peaks->valid() && peak_index != 0xFFFFFFFFu &&
        peaks->readPeaks(peak_index, current_peaks_)) {
        has_current_peaks_ = true;
        waveform_.setPeaks(current_peaks_, current_duration_ms_, current_sample_rate_);
    } else {
        waveform_.clear();
    }
    waveform_.resetZoom();
}

void AppView::triggerParamsUpdate() {
    if (!controller_) return;
    controller_->updatePreviewParams();
    render_dirty_ = true;
}

void AppView::handleShortcuts(const std::shared_ptr<MmapSnapshot>& snap) {
    if (!controller_) return;
    ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        focus_search_ = true;
        return;
    }
    if (io.WantTextInput) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (search_buf_[0] != '\0') {
            search_buf_[0] = '\0';
            query_dirty_ = true;
        } else {
            selected_row_ = -1;
            controller_->session().selected_sample_id = 0;
            previewing_ = false;
        }
        return;
    }
    if (results_.empty()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && previewing_) {
            controller_->stopPreview();
            previewing_ = false;
        }
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) || ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) {
        int row = selected_row_;
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) row = row <= 0 ? 0 : row - 1;
        else row = row < 0 ? 0 : std::min<int>(static_cast<int>(results_.size()) - 1, row + 1);
        selectRow(row, true, snap);
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        if (previewing_) {
            controller_->stopPreview();
            previewing_ = false;
        } else if (selected_row_ >= 0) {
            selectRow(selected_row_, true, snap);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_R, false)) {
        if (selected_row_ >= 0) selectRow(selected_row_, true, snap);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        if (selected_row_ >= 0) controller_->toggleFavorite(results_[static_cast<size_t>(selected_row_)]);
    }
}

void AppView::drawTopBar(float width, const std::shared_ptr<MmapSnapshot>& snap) {
    (void)snap;
    if (!controller_) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 6));
    ImGui::BeginChild("##topbar", ImVec2(width, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                      ImGuiWindowFlags_NoScrollbar);

    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.25f, 0.85f, 0.78f, 1.0f));
    ImGui::TextUnformatted(kAppTitle);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::TextDisabled("Sample Manager");

    ImGui::SameLine(170.0f);
    ImGui::SetNextItemWidth(std::clamp(width * 0.30f, 190.0f, 420.0f));
    if (focus_search_) {
        ImGui::SetKeyboardFocusHere();
        focus_search_ = false;
    }
    if (ImGui::InputTextWithHint("##search", kSearchHint, search_buf_, sizeof(search_buf_))) {
        query_dirty_ = true;
    }

    ImGui::SameLine();
    if (ImGui::Button("Add Folder")) {
        if (!folder_dialog_open_) {
            folder_dialog_open_ = true;
            auto pending = pending_;
            platform::chooseFolderAsync([pending](std::string path) {
                std::lock_guard<std::mutex> lock(pending->mutex);
                pending->paths.push_back(std::move(path));
            });
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Rescan")) {
        if (auto* engine = controller_->analysisEngine()) {
            engine->rescanAll();
            local_status_ = "Rescan requested";
            local_status_time_ = ImGui::GetTime();
        }
    }

    // Row 2: DAW synchronization controls and background scan status.
    const DawInfo daw = controller_->dawInfo();
    ImGui::AlignTextToFramePadding();
    if (daw.tempo_valid) {
        ImGui::TextColored(daw.playing ? ImVec4(0.35f, 0.92f, 0.55f, 1.0f) : ImVec4(0.62f, 0.70f, 0.82f, 1.0f),
                           "DAW %.1f BPM %s", daw.bpm, daw.playing ? "PLAY" : "STOP");
    } else {
        ImGui::TextDisabled("DAW -- BPM");
    }

    ImGui::SameLine();
    PreviewParams& p = controller_->session().preview;
    ImGui::SetNextItemWidth(58.0f);
    int project_key = std::clamp(p.project_key, 0, 11);
    const char* key_items[12];
    for (int i = 0; i < 12; ++i) key_items[i] = keyName(i);
    if (ImGui::Combo("Key##proj", &project_key, key_items, 12)) {
        p.project_key = project_key;
        triggerParamsUpdate();
    }

    ImGui::SameLine();
    ImGui::SetNextItemWidth(92.0f);
    int sync_mode = static_cast<int>(p.tempo_sync_mode);
    const char* sync_items[] = {"Sync Off", "Sync Auto", "Sync On"};
    if (ImGui::Combo("Tempo##sync", &sync_mode, sync_items, 3)) {
        p.tempo_sync_mode = static_cast<TempoSyncMode>(std::clamp(sync_mode, 0, 2));
        triggerParamsUpdate();
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Key Sync", &p.key_sync)) triggerParamsUpdate();
    ImGui::SameLine();
    if (ImGui::Checkbox("Quantize", &p.quantize_start)) triggerParamsUpdate();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(64.0f);
    int grid = p.quantize_grid_beats >= 4 ? 1 : 0;
    const char* grid_items[] = {"Beat", "Bar"};
    if (ImGui::Combo("##qgrid", &grid, grid_items, 2)) {
        p.quantize_grid_beats = grid == 0 ? 1 : 4;
        triggerParamsUpdate();
    }

    ImGui::SameLine();
    AnalysisEngine* engine = controller_->analysisEngine();
    AnalysisProgress prog = engine ? engine->progress() : AnalysisProgress{};
    const bool busy = prog.analyzing || prog.paused;
    float fraction = 1.0f;
    char prog_label[64] = "Idle";
    if (prog.total_jobs > 0 && prog.completed_jobs < prog.total_jobs) {
        fraction = static_cast<float>(prog.completed_jobs) / static_cast<float>(std::max<uint64_t>(1, prog.total_jobs));
        std::snprintf(prog_label, sizeof(prog_label), "%llu / %llu",
                      static_cast<unsigned long long>(prog.completed_jobs),
                      static_cast<unsigned long long>(prog.total_jobs));
    } else if (prog.scanning) {
        fraction = 0.0f;
        std::snprintf(prog_label, sizeof(prog_label), "Scanning...");
    } else if (prog.paused) {
        std::snprintf(prog_label, sizeof(prog_label), "Paused");
    }
    ImGui::SetNextItemWidth(150.0f);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram,
                          prog.paused ? ImVec4(0.85f, 0.62f, 0.25f, 1.0f) : ImVec4(0.25f, 0.72f, 0.68f, 1.0f));
    ImGui::ProgressBar(fraction, ImVec2(150.0f, 0.0f), prog_label);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (busy) {
        if (ImGui::SmallButton(prog.paused ? "Resume" : "Pause")) {
            if (engine) {
                if (prog.paused) engine->resume();
                else engine->pause();
            }
        }
    }
    if (prog.ai_available) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.58f, 0.82f, 1.0f, 1.0f), "AI");
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void AppView::drawSidebar(float width, float height, const std::shared_ptr<MmapSnapshot>& snap) {
    (void)snap;
    if (!controller_) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 8));
    ImGui::BeginChild("##sidebar", ImVec2(width, height), ImGuiChildFlags_Borders, 0);

    auto count_major = [&](uint8_t major) -> uint32_t {
        return major < major_counts_.size() ? major_counts_[major] : 0;
    };
    auto count_minor = [&](uint16_t id) -> uint32_t {
        auto it = minor_counts_.find(id);
        return it == minor_counts_.end() ? 0 : it->second;
    };

    ImGui::TextDisabled("TYPE");
    auto filter_row = [&](const char* label, int filter, uint32_t count) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "%s (%u)", label, count);
        if (ImGui::Selectable(buf, type_filter_ == filter)) {
            type_filter_ = type_filter_ == filter && filter != 0 ? 0 : filter;
            query_dirty_ = true;
        }
    };
    filter_row("All", 0, total_count_);
    filter_row("One-Shot", 1, oneshot_count_);
    filter_row("Loop", 2, loop_count_);
    filter_row("Favorites", 3, fav_count_);

    ImGui::Separator();
    ImGui::TextDisabled("CATEGORIES");
    size_t major_count = 0;
    const MajorCategoryDef* majors = majorCategoryTable(major_count);
    for (size_t mi = 0; mi < major_count; ++mi) {
        const MajorCategoryDef& maj = majors[mi];
        const uint16_t maj_id = makeCategoryId(maj.major, 0);
        char label[128];
        std::snprintf(label, sizeof(label), "%s (%u)", maj.name, count_major(maj.major));
        if (ImGui::Selectable(label, category_filter_ == maj_id)) {
            category_filter_ = category_filter_ == maj_id ? 0 : maj_id;
            query_dirty_ = true;
        }
        ImGui::Indent(8.0f);
        for (size_t j = 0; j < maj.minor_count; ++j) {
            const uint16_t cid = makeCategoryId(maj.major, maj.minors[j].minor);
            std::snprintf(label, sizeof(label), "  %s (%u)", maj.minors[j].name, count_minor(cid));
            if (ImGui::Selectable(label, category_filter_ == cid)) {
                category_filter_ = category_filter_ == cid ? 0 : cid;
                query_dirty_ = true;
            }
        }
        ImGui::Unindent(8.0f);
    }

    ImGui::Separator();
    ImGui::TextDisabled("WATCHED FOLDERS");
    if (watched_folders_.empty()) {
        ImGui::TextDisabled("  none - click Add Folder");
    } else {
        if (ImGui::Selectable("All Folders", folder_filter_ < 0)) {
            folder_filter_ = -1;
            query_dirty_ = true;
        }
        for (const auto& folder : watched_folders_) {
            const std::string name = folderDisplayName(folder.path);
            ImGui::PushID(static_cast<int>(folder.id));
            if (ImGui::Selectable(name.c_str(), folder_filter_ == folder.id)) {
                folder_filter_ = folder_filter_ == folder.id ? -1 : folder.id;
                query_dirty_ = true;
            }
            if (ImGui::BeginPopupContextItem("##foldctx")) {
                if (ImGui::MenuItem("Remove Folder")) {
                    if (auto* engine = controller_->analysisEngine()) {
                        engine->removeWatchedFolder(folder.id);
                        if (folder_filter_ == folder.id) folder_filter_ = -1;
                        query_dirty_ = true;
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
    }

    if (!tags_.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("TAGS");
        for (const auto& [tag_id, name] : tags_) {
            auto bit_it = tag_bits_.find(tag_id);
            if (bit_it == tag_bits_.end()) continue;
            const bool selected = tag_filter_bit_ == bit_it->second;
            ImGui::PushID(static_cast<int>(tag_id));
            if (ImGui::Selectable(name.c_str(), selected)) {
                tag_filter_bit_ = selected ? -1 : bit_it->second;
                query_dirty_ = true;
            }
            ImGui::PopID();
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void AppView::drawRow(int row, uint32_t snapshot_index, float row_width,
                      const std::shared_ptr<MmapSnapshot>& snap,
                      const std::shared_ptr<PeakSnapshot>& peaks, void* native_window) {
    if (!controller_ || !snap || !snap->valid() || snapshot_index >= snap->sampleCount()) return;
    const uint32_t id = snap->sampleId(snapshot_index);

    const float fixed = 26.0f + 152.0f + 66.0f + 58.0f + 64.0f + 58.0f + 84.0f + 24.0f;
    const float name_w = std::max(140.0f, row_width - fixed - 16.0f);
    const float x_star = 4.0f;
    const float x_name = 30.0f;
    const float x_cat = x_name + name_w + 8.0f;
    const float x_type = x_cat + 152.0f;
    const float x_bpm = x_type + 66.0f;
    const float x_key = x_bpm + 58.0f;
    const float x_dur = x_key + 64.0f;
    const float x_wave = x_dur + 58.0f;

    ImGui::PushID(static_cast<int>(row));
    const ImVec2 row_pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##row", ImVec2(row_width, kRowHeight));

    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const bool selected = (selected_row_ == row);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    if (ImGui::IsItemActivated()) {
        drag_sample_index_ = snapshot_index;
        drag_started_ = false;
    }
    if (clicked) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (mouse.x >= row_pos.x && mouse.x <= row_pos.x + 26.0f) {
            controller_->toggleFavorite(snapshot_index);
        } else {
            selectRow(row, true, snap);
        }
    }
    if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !drag_started_ &&
        ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f) &&
        drag_sample_index_ == snapshot_index) {
        drag_started_ = true;
        const bool force_processed = ImGui::GetIO().KeyShift;
        std::string drag_path(snap->path(snapshot_index));
        if (force_processed) {
            std::string rendered = controller_->renderedPathFor(drag_path);
            if (!rendered.empty()) {
                drag_path = rendered;
            } else {
                controller_->requestRender();
                local_status_ = "Processed render pending - dragging original WAV";
                local_status_time_ = ImGui::GetTime();
            }
        }
        platform::startFileDrag(native_window, {drag_path}, true);
    }
    if (!active && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        drag_started_ = false;
        drag_sample_index_ = 0xFFFFFFFFu;
    }

    if (ImGui::BeginPopupContextItem("##rowctx")) {
        const uint8_t current_type = snap->sampleType(snapshot_index);
        if (ImGui::BeginMenu("Set Category Override")) {
            size_t maj_count = 0;
            const MajorCategoryDef* table = majorCategoryTable(maj_count);
            for (size_t mi = 0; mi < maj_count; ++mi) {
                const auto& maj = table[mi];
                if (ImGui::BeginMenu(maj.name)) {
                    for (size_t j = 0; j < maj.minor_count; ++j) {
                        if (ImGui::MenuItem(maj.minors[j].name)) {
                            controller_->setCategoryOverride(snapshot_index,
                                                             makeCategoryId(maj.major, maj.minors[j].minor),
                                                             current_type);
                        }
                    }
                    ImGui::EndMenu();
                }
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }

    // Row background
    const ImU32 bg = selected ? IM_COL32(25, 64, 68, 235)
                              : hovered ? IM_COL32(25, 34, 45, 220)
                                        : (row & 1) ? IM_COL32(19, 23, 30, 130) : IM_COL32(0, 0, 0, 0);
    if (bg != 0) dl->AddRectFilled(row_pos, ImVec2(row_pos.x + row_width, row_pos.y + kRowHeight), bg);
    if (selected) {
        dl->AddRectFilled(row_pos, ImVec2(row_pos.x + 3.0f, row_pos.y + kRowHeight), IM_COL32(82, 220, 200, 255));
    }

    // Favorite circle
    const bool fav = snap->isFavorite(snapshot_index);
    const ImVec2 star_center(row_pos.x + x_star + 8.0f, row_pos.y + kRowHeight * 0.5f);
    if (fav) dl->AddCircleFilled(star_center, 5.0f, IM_COL32(250, 200, 80, 255));
    else dl->AddCircle(star_center, 5.0f, hovered ? IM_COL32(160, 172, 190, 230) : IM_COL32(90, 102, 120, 200), 12, 1.2f);

    // Filename (original case from real path)
    const std::string file_name = fileNameFromPath(snap->path(snapshot_index));
    textClipped(dl, ImVec2(row_pos.x + x_name, row_pos.y + 6.0f),
                selected ? IM_COL32(238, 248, 248, 255) : IM_COL32(214, 222, 234, 255), file_name, name_w - 4.0f);

    // Category badge
    const uint16_t cat = snap->categoryId(snapshot_index);
    const ImU32 badge_col = majorColor(categoryMajor(cat));
    std::string cat_name = cat == 0 ? "Uncategorized" : categoryFullName(cat);
    const ImVec2 badge_min(row_pos.x + x_cat, row_pos.y + 4.0f);
    const ImVec2 badge_max(row_pos.x + x_cat + 146.0f, row_pos.y + kRowHeight - 4.0f);
    dl->AddRectFilled(badge_min, badge_max, IM_COL32(20, 26, 34, 255), 4.0f);
    dl->AddRect(badge_min, badge_max, badge_col, 4.0f, 0, 1.0f);
    textClipped(dl, ImVec2(badge_min.x + 6.0f, row_pos.y + 6.0f), IM_COL32(224, 232, 244, 255), cat_name, 134.0f);

    // Type
    const uint8_t type = snap->sampleType(snapshot_index);
    const char* type_text = type == 1 ? "OneShot" : type == 2 ? "Loop" : "-";
    const ImU32 type_col = type == 2 ? IM_COL32(120, 214, 190, 255)
                                     : type == 1 ? IM_COL32(230, 190, 120, 255)
                                                 : IM_COL32(130, 142, 158, 255);
    textClipped(dl, ImVec2(row_pos.x + x_type, row_pos.y + 6.0f), type_col, type_text, 64.0f);

    // BPM
    const uint16_t bpm_x10 = snap->bpmX10(snapshot_index);
    std::string bpm_text = "-";
    if (bpm_x10 > 0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f", static_cast<double>(bpm_x10) / 10.0);
        bpm_text = buf;
    }
    textClipped(dl, ImVec2(row_pos.x + x_bpm, row_pos.y + 6.0f), IM_COL32(198, 210, 226, 255), bpm_text, 56.0f);

    // Key
    const int key_index = snap->keyIndex(snapshot_index);
    std::string key_text = key_index >= 0 ? keyFullName(key_index, snap->scaleMode(snapshot_index)) : "-";
    textClipped(dl, ImVec2(row_pos.x + x_key, row_pos.y + 6.0f), IM_COL32(198, 210, 226, 255), key_text, 62.0f);

    // Duration
    const std::string dur_text = formatDuration(snap->durationMs(snapshot_index));
    textClipped(dl, ImVec2(row_pos.x + x_dur, row_pos.y + 6.0f), IM_COL32(170, 184, 204, 255), dur_text, 55.0f);

    // Mini waveform from peaks.bin
    if (peaks && peaks->valid() && snap->peakIndex(snapshot_index) != 0xFFFFFFFFu) {
        std::array<PeakPair, kPeakCount> row_peaks{};
        if (peaks->readPeaks(snap->peakIndex(snapshot_index), row_peaks)) {
            const float wave_w = 78.0f;
            const float mid = row_pos.y + kRowHeight * 0.5f;
            const float half = 9.0f;
            const float base_x = row_pos.x + x_wave;
            const ImU32 wave_col = selected ? IM_COL32(108, 226, 208, 235) : IM_COL32(92, 138, 148, 220);
            for (uint32_t p = 0; p < kPeakCount; p += 2) {
                const float min_v = std::min(static_cast<float>(row_peaks[p].min), static_cast<float>(row_peaks[p + 1].min));
                const float max_v = std::max(static_cast<float>(row_peaks[p].max), static_cast<float>(row_peaks[p + 1].max));
                const float x = base_x + (static_cast<float>(p) / static_cast<float>(kPeakCount)) * wave_w;
                const float y0 = mid - (max_v / 127.0f) * half;
                const float y1 = mid - (min_v / 127.0f) * half;
                dl->AddLine(ImVec2(x, y0), ImVec2(x, std::max(y1, y0 + 1.0f)), wave_col, 1.0f);
            }
        }
    }

    if (hovered && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        const std::string full_path(snap->path(snapshot_index));
        ImGui::SetTooltip("%s\n%s | %s | Stage %u%s", full_path.c_str(),
                          cat_name.c_str(), type_text, snap->stage(snapshot_index),
                          snap->isUserOverride(snapshot_index) ? " | USER OVERRIDE" : "");
    }
    ImGui::PopID();
}

void AppView::drawSampleList(float width, float height, const std::shared_ptr<MmapSnapshot>& snap,
                             const std::shared_ptr<PeakSnapshot>& peaks, void* native_window) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 6));
    ImGui::BeginChild("##listpanel", ImVec2(width, height), ImGuiChildFlags_Borders, 0);

    const float row_width = std::max(400.0f, width - 12.0f - 14.0f);
    const float fixed = 26.0f + 152.0f + 66.0f + 58.0f + 64.0f + 58.0f + 84.0f + 24.0f;
    const float name_w = std::max(140.0f, row_width - fixed - 16.0f);
    const float x_name = 30.0f;
    const float x_cat = x_name + name_w + 8.0f;
    const float x_type = x_cat + 152.0f;
    const float x_bpm = x_type + 66.0f;
    const float x_key = x_bpm + 58.0f;
    const float x_dur = x_key + 64.0f;
    const float x_wave = x_dur + 58.0f;

    const ImVec2 header_pos = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 header_col = IM_COL32(128, 144, 166, 255);
    dl->AddText(ImVec2(header_pos.x + x_name, header_pos.y + 2.0f), header_col, "Name");
    dl->AddText(ImVec2(header_pos.x + x_cat, header_pos.y + 2.0f), header_col, "Category");
    dl->AddText(ImVec2(header_pos.x + x_type, header_pos.y + 2.0f), header_col, "Type");
    dl->AddText(ImVec2(header_pos.x + x_bpm, header_pos.y + 2.0f), header_col, "BPM");
    dl->AddText(ImVec2(header_pos.x + x_key, header_pos.y + 2.0f), header_col, "Key");
    dl->AddText(ImVec2(header_pos.x + x_dur, header_pos.y + 2.0f), header_col, "Length");
    dl->AddText(ImVec2(header_pos.x + x_wave, header_pos.y + 2.0f), header_col, "Wave");
    dl->AddLine(ImVec2(header_pos.x, header_pos.y + 22.0f),
                ImVec2(header_pos.x + row_width, header_pos.y + 22.0f), IM_COL32(48, 58, 74, 255), 1.0f);
    ImGui::Dummy(ImVec2(1.0f, 24.0f));

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##rows", ImVec2(0, 0), ImGuiChildFlags_None, 0);
    const ImVec2 child_pos = ImGui::GetWindowPos();
    const ImVec2 child_size = ImGui::GetWindowSize();
    dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(child_pos, ImVec2(child_pos.x + child_size.x, child_pos.y + child_size.y), true);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));

    if (results_.empty()) {
        const char* msg = snap && snap->valid() && snap->sampleCount() > 0
                              ? "No samples match the current search / filters."
                              : "Library is empty. Click Add Folder to index audio samples.";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2(child_pos.x + std::max(10.0f, (child_size.x - ts.x) * 0.5f),
                           child_pos.y + std::max(40.0f, (child_size.y - ts.y) * 0.5f)),
                    IM_COL32(120, 136, 158, 255), msg);
    } else {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(results_.size()), kRowHeight);
        while (clipper.Step()) {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                if (row < 0 || static_cast<size_t>(row) >= results_.size()) continue;
                ImGui::SetCursorPos(ImVec2(0.0f, static_cast<float>(row) * kRowHeight));
                drawRow(row, results_[static_cast<size_t>(row)], row_width, snap, peaks, native_window);
            }
        }
    }

    ImGui::PopStyleVar(); // ItemSpacing
    dl->PopClipRect();
    ImGui::EndChild();
    ImGui::PopStyleVar(); // WindowPadding rows
    ImGui::EndChild();
    ImGui::PopStyleVar(); // WindowPadding outer
}

void AppView::drawWaveformDock(float width, float height, const std::shared_ptr<MmapSnapshot>& snap,
                               void* native_window) {
    if (!controller_) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 6));
    ImGui::BeginChild("##dock", ImVec2(width, height), ImGuiChildFlags_Borders, 0);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) grip_drag_started_ = false;

    PreviewParams& p = controller_->session().preview;
    const bool has_selection = snap && snap->valid() && selected_row_ >= 0 &&
                               static_cast<size_t>(selected_row_) < results_.size() &&
                               results_[static_cast<size_t>(selected_row_)] < snap->sampleCount();
    uint32_t sel_si = has_selection ? results_[static_cast<size_t>(selected_row_)] : 0xFFFFFFFFu;

    bool params_changed = false;
    if (has_selection) {
        const std::string file_name = fileNameFromPath(snap->path(sel_si));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.93f, 0.95f, 0.98f, 1.0f));
        ImGui::TextUnformatted(file_name.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
        const std::string info = std::string(categoryFullName(snap->categoryId(sel_si))) + "  |  " +
                                 formatDuration(snap->durationMs(sel_si)) + "  |  " +
                                 (snap->bpmX10(sel_si) > 0
                                      ? (std::to_string(static_cast<double>(snap->bpmX10(sel_si)) / 10.0).substr(0, 5) + " BPM")
                                      : "-") +
                                 " " + (snap->keyIndex(sel_si) >= 0
                                            ? keyFullName(snap->keyIndex(sel_si), snap->scaleMode(sel_si))
                                            : "");
        ImGui::TextDisabled("%s", info.c_str());
    } else {
        ImGui::TextDisabled("No sample selected - choose a sample above to preview and trim.");
    }

    ImGui::BeginDisabled(!has_selection);

    // Control row 1: toggles and trim buttons.
    if (ImGui::Button("Auto-Trim Silence")) {
        if (has_selection) {
            const uint32_t sr = current_sample_rate_ > 0 ? current_sample_rate_ : 44100;
            uint32_t total_frames = current_duration_ms_ > 0
                                        ? static_cast<uint32_t>(static_cast<uint64_t>(current_duration_ms_) * sr / 1000)
                                        : 1;
            if (total_frames < 1) total_frames = 1;
            waveform_.autoTrimSilence(p, total_frames);
            params_changed = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset Trim")) {
        p.trim_start_frame = 0;
        p.trim_end_frame = 0;
        p.fade_in_frames = kDefaultFadeFrames;
        p.fade_out_frames = kDefaultFadeFrames;
        waveform_.resetZoom();
        params_changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Loop", &p.loop_enabled)) params_changed = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Reverse", &p.reverse_enabled)) params_changed = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Mono", &p.mono_enabled)) params_changed = true;
    ImGui::SameLine();
    if (ImGui::Checkbox("Clean Stretch", &p.stretch_clean_mode)) params_changed = true;

    // Control row 2: sliders.
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::SliderFloat("Pitch", &p.pitch_semitones, -12.0f, 12.0f, "%.1f st")) params_changed = true;
    ImGui::SameLine();
    float gain_db = p.gain_linear > 1e-6f ? 20.0f * std::log10(p.gain_linear) : -24.0f;
    ImGui::SetNextItemWidth(150.0f);
    if (ImGui::SliderFloat("Gain", &gain_db, -24.0f, 12.0f, "%.1f dB")) {
        p.gain_linear = std::pow(10.0f, gain_db / 20.0f);
        params_changed = true;
    }
    const float sr_f = static_cast<float>(current_sample_rate_ > 0 ? current_sample_rate_ : 44100);
    ImGui::SameLine();
    float fade_in_ms = static_cast<float>(p.fade_in_frames) * 1000.0f / sr_f;
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::SliderFloat("Fade In", &fade_in_ms, 0.0f, 2000.0f, "%.0f ms")) {
        p.fade_in_frames = static_cast<uint32_t>(std::max(0.0f, fade_in_ms) * sr_f / 1000.0f);
        params_changed = true;
    }
    ImGui::SameLine();
    float fade_out_ms = static_cast<float>(p.fade_out_frames) * 1000.0f / sr_f;
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::SliderFloat("Fade Out", &fade_out_ms, 0.0f, 2000.0f, "%.0f ms")) {
        p.fade_out_frames = static_cast<uint32_t>(std::max(0.0f, fade_out_ms) * sr_f / 1000.0f);
        params_changed = true;
    }

    ImGui::SameLine();
    auto drag_grip = [&](const char* label, bool processed) {
        if (ImGui::Button(label)) {}
        if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !grip_drag_started_ &&
            ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f) && has_selection) {
            grip_drag_started_ = true;
            const std::string original(snap->path(sel_si));
            std::string path = original;
            if (processed) {
                std::string rendered = controller_->renderedPathFor(original);
                if (!rendered.empty()) {
                    path = rendered;
                } else {
                    controller_->requestRender();
                    local_status_ = "Processed render pending - try dragging again in a moment";
                    local_status_time_ = ImGui::GetTime();
                    path.clear();
                }
            }
            if (!path.empty()) platform::startFileDrag(native_window, {path}, true);
        }
    };
    drag_grip("Drag Original", false);
    ImGui::SameLine();
    drag_grip("Drag Processed", true);

    ImGui::EndDisabled();

    // Waveform area.
    const float wave_h = std::max(56.0f, ImGui::GetContentRegionAvail().y - 2.0f);
    const uint32_t sr = current_sample_rate_ > 0 ? current_sample_rate_ : 44100;
    uint32_t total_frames = current_duration_ms_ > 0
                                ? static_cast<uint32_t>(static_cast<uint64_t>(current_duration_ms_) * sr / 1000)
                                : 1;
    if (total_frames < 1) total_frames = 1;
    if (waveform_.draw("##waveform", p, total_frames, sr, std::max(100.0f, width - 16.0f), wave_h)) {
        params_changed = true;
    }

    if (params_changed) {
        triggerParamsUpdate();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void AppView::drawStatusBar(float width) {
    if (!controller_) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 2));
    ImGui::BeginChild("##statusbar", ImVec2(width, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar);
    AnalysisEngine* engine = controller_->analysisEngine();
    AnalysisProgress prog = engine ? engine->progress() : AnalysisProgress{};
    ImGui::TextDisabled("Samples: %u   Results: %zu   Gen: %llu   %s   %s",
                        total_count_, results_.size(),
                        static_cast<unsigned long long>(prog.generation),
                        prog.ai_available ? "AI ready" : "Stage1/2 only",
                        engine ? engine->lastError().c_str() : "");
    std::string msg = controller_->statusText();
    if (!local_status_.empty() && ImGui::GetTime() - local_status_time_ < 6.0) {
        if (!msg.empty()) msg += "   |   ";
        msg += local_status_;
    }
    if (!msg.empty()) {
        ImGui::SameLine();
        float maxw = std::max(80.0f, width - ImGui::GetCursorPosX() - 20.0f);
        textClipped(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(),
                    IM_COL32(150, 168, 190, 230), msg, maxw);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void AppView::draw(float width, float height, void* native_window) {
    if (!controller_) return;
    if (width < 10.0f || height < 10.0f) return;

    if (first_frame_) {
        const std::string& saved_query = controller_->session().search_query;
        if (!saved_query.empty()) {
            std::snprintf(search_buf_, sizeof(search_buf_), "%s", saved_query.c_str());
        }
    }
    controller_->pollProcessor();
    controller_->indexStore()->reloadIfChanged();
    controller_->peakStore()->reloadIfChanged();
    auto snap = controller_->indexStore()->current();
    auto peaks = controller_->peakStore()->current();

    processPendingState();
    refreshSearchAndStats(snap);
    handleShortcuts(snap);
    loadWaveformPeaks(snap, peaks);

    SessionState& session = controller_->session();
    session.window_width = width;
    session.window_height = height;
    session.search_query = search_buf_;
    selected_sample_id_ = session.selected_sample_id;

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##cratesift_root", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoCollapse);

    const float margin = 6.0f;
    const float inner_w = width - margin * 2.0f;
    const float top_h = 78.0f;
    const float status_h = 24.0f;
    const float dock_h = 232.0f;
    const float gap = 6.0f;
    const float sidebar_w = 208.0f;
    const float work_h = std::max(140.0f, height - top_h - dock_h - status_h - gap * 3.0f - margin * 2.0f);
    const float center_w = std::max(320.0f, inner_w - sidebar_w - gap);

    ImGui::SetCursorPos(ImVec2(margin, margin));
    drawTopBar(inner_w, snap);

    const float work_y = margin + top_h + gap;
    ImGui::SetCursorPos(ImVec2(margin, work_y));
    drawSidebar(sidebar_w, work_h, snap);
    ImGui::SameLine(0.0f, gap);
    ImGui::SetCursorPos(ImVec2(margin + sidebar_w + gap, work_y));
    drawSampleList(center_w, work_h, snap, peaks, native_window);

    const float dock_y = work_y + work_h + gap;
    ImGui::SetCursorPos(ImVec2(margin, dock_y));
    drawWaveformDock(inner_w, dock_h, snap, native_window);

    const float status_y = dock_y + dock_h + gap;
    ImGui::SetCursorPos(ImVec2(margin, status_y));
    drawStatusBar(inner_w);

    ImGui::End();
    ImGui::PopStyleVar(3);

    if (render_dirty_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsAnyItemActive()) {
        controller_->requestRender();
        render_dirty_ = false;
    }
    first_frame_ = false;
}

} // namespace cratesift::ui
