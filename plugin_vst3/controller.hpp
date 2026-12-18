#pragma once

#include "public.sdk/source/vst/vsteditcontroller.h"

#include "core/analysis/worker_pool.hpp"
#include "core/index/mmap_store.hpp"
#include "core/index/search_engine.hpp"
#include "plugin_vst3/messages.hpp"
#include "ui/app_controller.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace cratesift::vst {

class CratesiftController : public Steinberg::Vst::EditControllerEx1, public ui::AppController {
public:
    CratesiftController();
    ~CratesiftController() override;

    static Steinberg::FUnknown* createInstance(void* /*context*/) {
        return static_cast<Steinberg::Vst::IEditController*>(new CratesiftController());
    }

    //--- IPluginBase / EditController ----------------------------------------
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag,
                                                     Steinberg::Vst::ParamValue value) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) SMTG_OVERRIDE;

    // Starts the shared background engine lazily (called when the editor attaches).
    void ensureEngineStarted();

    //--- ui::AppController ----------------------------------------------------
    ui::AppController* asAppController() { return this; }
    AnalysisEngine* analysisEngine() override;
    MmapStore* indexStore() override { return &index_store_; }
    PeakStore* peakStore() override { return &peak_store_; }
    SearchEngine* searchEngine() override { return &search_engine_; }
    ui::DawInfo dawInfo() const override;
    ui::SessionState& session() override { return session_; }

    void previewSelectedSample(uint32_t snapshot_index, bool retrigger) override;
    void stopPreview() override;
    void pollProcessor() override;
    void updatePreviewParams() override;
    void requestPrefetch(const std::vector<std::string>& utf8_paths) override;
    void requestRender() override;
    std::string renderedPathFor(const std::string& original_path) override;
    void toggleFavorite(uint32_t snapshot_index) override;
    void setCategoryOverride(uint32_t snapshot_index, uint16_t category_id,
                             uint8_t sample_type) override;
    std::string statusText() const override;

    //--- internal helpers -----------------------------------------------------
    std::shared_ptr<MmapSnapshot> snapshot() const { return index_store_.current(); }
    uint32_t selectedSnapshotIndex() const;
    void setStatus(const std::string& text);

private:
    vstmsg::WireParams buildWire() const;
    double computeTempoRatio() const;
    void sendToProcessor(const char* message_id,
                         const std::function<void(Steinberg::Vst::IAttributeList*)>& fill);
    void invalidateProcessedRenders();
    void pushSessionToParameters();
    void applyParamToSession(Steinberg::Vst::ParamID tag, double normalized);
    void rememberSampleMetadata(uint32_t snapshot_index);

    std::shared_ptr<AnalysisEngine> analysis_engine_;
    MmapStore index_store_;
    PeakStore peak_store_;
    SearchEngine search_engine_;
    ui::SessionState session_;

    std::atomic<double> daw_bpm_{120.0};
    std::atomic<double> daw_time_{0.0};
    std::atomic<int> daw_playing_{0};
    std::atomic<int> daw_tempo_valid_{0};

    std::string current_source_path_;
    double sample_bpm_ = 0.0;
    int sample_key_ = -1;
    bool sample_is_loop_ = false;
    uint8_t sample_type_ = 0;

    mutable std::mutex render_mutex_;
    std::unordered_map<std::string, std::string> rendered_paths_;
    std::string last_render_request_signature_;
    std::atomic<uint64_t> render_generation_{0};

    mutable std::mutex status_mutex_;
    std::string status_text_;
    std::mutex engine_mutex_;
    std::atomic<bool> engine_ready_{false};
    std::atomic<bool> terminated_{false};
    std::chrono::steady_clock::time_point last_poll_{};
};

} // namespace cratesift::vst
