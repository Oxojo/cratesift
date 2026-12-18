#pragma once

#include "public.sdk/source/vst/vstaudioeffect.h"

#include "core/audio/playback_engine.hpp"
#include "plugin_vst3/messages.hpp"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

namespace cratesift::vst {

class PreviewService;

class CratesiftProcessor : public Steinberg::Vst::AudioEffect {
public:
    CratesiftProcessor();
    ~CratesiftProcessor() override;

    static Steinberg::FUnknown* createInstance(void* /*context*/) {
        return static_cast<Steinberg::Vst::IAudioProcessor*>(new CratesiftProcessor());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs,
                                                    Steinberg::int32 numIns,
                                                    Steinberg::Vst::SpeakerArrangement* outputs,
                                                    Steinberg::int32 numOuts) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getProcessContextRequirements() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;

private:
    void applyWireToAtomics(const vstmsg::WireParams& wire);
    void applyHostAutomation(vstmsg::WireParams& wire) const;
    void applyParamChange(Steinberg::Vst::ParamID tag, double normalized);
    void replyToPoll();
    void sendDawInfoToController();
    void sendRenderDone(const std::string& src, const std::string& out, bool ok, int64_t generation);

    PlaybackEngine engine_;
    std::unique_ptr<PreviewService> service_;

    // Real-time safe control values shared with the preview/loader thread.
    std::atomic<float> a_pitch_{0.0f};
    std::atomic<float> a_gain_linear_{1.0f};
    std::atomic<int> a_loop_{0};
    std::atomic<int> a_reverse_{0};
    std::atomic<int> a_mono_{0};
    std::atomic<int> a_tempo_sync_{1};
    std::atomic<int> a_key_sync_{0};
    std::atomic<int> a_quantize_{0};
    std::atomic<int> a_clean_{1};
    std::atomic<int> a_project_key_{0};

    // DAW transport values updated in process() and polled by the loader thread.
    std::atomic<double> daw_bpm_{120.0};
    std::atomic<double> daw_project_time_{0.0};
    std::atomic<int> daw_playing_{0};
    std::atomic<int> daw_tempo_valid_{0};

    // Offline render results are produced on the loader thread and flushed to
    // the controller from the UI thread during the next Poll notification.
    std::mutex render_reply_mutex_;
    bool render_reply_pending_ = false;
    bool render_reply_ok_ = false;
    int64_t render_reply_generation_ = 0;
    std::string render_reply_src_;
    std::string render_reply_out_;

    bool initialized_ = false;
};

} // namespace cratesift::vst
