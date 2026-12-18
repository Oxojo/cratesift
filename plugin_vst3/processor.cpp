#include "plugin_vst3/processor.hpp"

#include "core/common/paths.hpp"
#include "core/common/settings.hpp"
#include "plugin_vst3/cids.hpp"
#include "plugin_vst3/param_ids.hpp"
#include "plugin_vst3/preview_service.hpp"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace cratesift::vst {

using namespace Steinberg;
using namespace Steinberg::Vst;

CratesiftProcessor::CratesiftProcessor() {
    setControllerClass(kCratesiftControllerUID);
}

CratesiftProcessor::~CratesiftProcessor() {
    if (service_) service_->stop();
    engine_.reset();
}

tresult PLUGIN_API CratesiftProcessor::initialize(FUnknown* context) {
    tresult result = AudioEffect::initialize(context);
    if (result != kResultOk) return result;

    addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    processContextRequirements.needTempo().needProjectTimeMusic().needTransportState();

    const AppSettings settings = loadAppSettings();
    const size_t preview_cache_bytes =
        static_cast<size_t>(std::clamp(settings.preview_cache_mb, 8, 2048)) * 1024ull * 1024ull;
    const uint64_t render_cache_bytes =
        static_cast<uint64_t>(std::clamp(settings.render_cache_mb, 32, 65536)) * 1024ull * 1024ull;
    service_ = std::make_unique<PreviewService>(
        engine_, renderCacheDir(),
        [this]() {
            ServiceDawInfo info;
            info.bpm = daw_bpm_.load();
            info.project_time_music = daw_project_time_.load();
            info.playing = daw_playing_.load() != 0;
            info.tempo_valid = daw_tempo_valid_.load() != 0;
            return info;
        },
        [this](const ServiceDawInfo&) {
            // Sent from the UI thread in replyToPoll() instead of from the loader thread.
        },
        [this](vstmsg::WireParams& wire) { applyHostAutomation(wire); },
        [this](const std::string& src, const std::string& out, bool ok, int64_t generation) {
            sendRenderDone(src, out, ok, generation);
        },
        preview_cache_bytes, render_cache_bytes);
    service_->start();
    initialized_ = true;
    return kResultOk;
}

tresult PLUGIN_API CratesiftProcessor::terminate() {
    if (service_) {
        service_->stop();
        service_.reset();
    }
    engine_.reset();
    initialized_ = false;
    return AudioEffect::terminate();
}

tresult PLUGIN_API CratesiftProcessor::setActive(TBool state) {
    if (!state && service_) {
        service_->resetEngine();
    }
    return AudioEffect::setActive(state);
}

tresult PLUGIN_API CratesiftProcessor::setupProcessing(ProcessSetup& setup) {
    tresult result = AudioEffect::setupProcessing(setup);
    if (result != kResultOk) return result;
    engine_.prepare(setup.sampleRate, std::max<uint32_t>(1024, static_cast<uint32_t>(setup.maxSamplesPerBlock)));
    return kResultOk;
}

tresult PLUGIN_API CratesiftProcessor::setProcessing(TBool state) {
    (void)state;
    return kResultOk;
}

tresult PLUGIN_API CratesiftProcessor::setBusArrangements(SpeakerArrangement* inputs, int32 numIns,
                                                          SpeakerArrangement* outputs, int32 numOuts) {
    if (numIns != 1 || numOuts != 1) return kResultFalse;
    const SpeakerArrangement in = inputs[0];
    const SpeakerArrangement out = outputs[0];
    if (!((in == SpeakerArr::kMono && out == SpeakerArr::kMono) ||
          (in == SpeakerArr::kStereo && out == SpeakerArr::kStereo) ||
          (in == SpeakerArr::kMono && out == SpeakerArr::kStereo))) {
        return kResultFalse;
    }
    AudioBus* in_bus = getAudioInput(0);
    AudioBus* out_bus = getAudioOutput(0);
    if (!in_bus || !out_bus) return kResultFalse;
    in_bus->setArrangement(in);
    out_bus->setArrangement(out);
    return kResultTrue;
}

tresult PLUGIN_API CratesiftProcessor::canProcessSampleSize(int32 symbolicSampleSize) {
    return symbolicSampleSize == kSample32 ? kResultOk : kResultFalse;
}

uint32 PLUGIN_API CratesiftProcessor::getProcessContextRequirements() {
    return processContextRequirements.flags;
}

void CratesiftProcessor::applyWireToAtomics(const vstmsg::WireParams& wire) {
    PreviewParams p = vstmsg::decodeWire(wire);
    a_pitch_.store(p.pitch_semitones);
    a_gain_linear_.store(p.gain_linear);
    a_loop_.store(p.loop_enabled ? 1 : 0);
    a_reverse_.store(p.reverse_enabled ? 1 : 0);
    a_mono_.store(p.mono_enabled ? 1 : 0);
    a_tempo_sync_.store(static_cast<int>(p.tempo_sync_mode));
    a_key_sync_.store(p.key_sync ? 1 : 0);
    a_quantize_.store(p.quantize_start ? 1 : 0);
    a_clean_.store(p.stretch_clean_mode ? 1 : 0);
    a_project_key_.store(p.project_key);
}

void CratesiftProcessor::applyHostAutomation(vstmsg::WireParams& wire) const {
    wire.pitch_semitones = a_pitch_.load();
    wire.gain_linear = a_gain_linear_.load();
    int flags = 0;
    if (a_loop_.load()) flags |= 1;
    if (a_reverse_.load()) flags |= 2;
    if (a_mono_.load()) flags |= 4;
    if (a_key_sync_.load()) flags |= 8;
    if (a_quantize_.load()) flags |= 16;
    if (a_clean_.load()) flags |= 32;
    wire.flags = flags;
    wire.tempo_sync_mode = a_tempo_sync_.load();
    wire.project_key = a_project_key_.load();
}

void CratesiftProcessor::applyParamChange(ParamID tag, double normalized) {
    normalized = std::clamp(normalized, 0.0, 1.0);
    switch (tag) {
        case vstparam::kPitch:
            a_pitch_.store(vstparam::normalizedToPitch(normalized));
            break;
        case vstparam::kGain: {
            const float db = vstparam::normalizedToGainDb(normalized);
            a_gain_linear_.store(std::pow(10.0f, db / 20.0f));
            break;
        }
        case vstparam::kLoop: a_loop_.store(normalized >= 0.5 ? 1 : 0); break;
        case vstparam::kReverse: a_reverse_.store(normalized >= 0.5 ? 1 : 0); break;
        case vstparam::kMono: a_mono_.store(normalized >= 0.5 ? 1 : 0); break;
        case vstparam::kTempoSync:
            a_tempo_sync_.store(static_cast<int>(std::llround(normalized * 2.0)));
            break;
        case vstparam::kKeySync: a_key_sync_.store(normalized >= 0.5 ? 1 : 0); break;
        case vstparam::kQuantize: a_quantize_.store(normalized >= 0.5 ? 1 : 0); break;
        case vstparam::kCleanMode: a_clean_.store(normalized >= 0.5 ? 1 : 0); break;
        case vstparam::kProjectKey:
            a_project_key_.store(static_cast<int>(std::llround(normalized * 11.0)));
            break;
        default: break;
    }
}

tresult PLUGIN_API CratesiftProcessor::process(ProcessData& data) {
    if (data.symbolicSampleSize != kSample32) return kResultOk;
    if (data.numSamples <= 0) return kResultOk;

    // 1) Host parameter automation -> atomics (no allocation/locks).
    if (data.inputParameterChanges) {
        int32 num_params = data.inputParameterChanges->getParameterCount();
        for (int32 i = 0; i < num_params; ++i) {
            IParamValueQueue* queue = data.inputParameterChanges->getParameterData(i);
            if (!queue) continue;
            const int32 points = queue->getPointCount();
            if (points <= 0) continue;
            int32 sample_offset = 0;
            ParamValue value = 0.0;
            if (queue->getPoint(points - 1, sample_offset, value) == kResultOk) {
                applyParamChange(queue->getParameterId(), value);
            }
        }
    }

    // 2) Transport / ProcessContext.
    TransportInfo transport;
    transport.sample_rate = processSetup.sampleRate;
    if (data.processContext) {
        const ProcessContext& ctx = *data.processContext;
        transport.has_context = true;
        transport.playing = (ctx.state & ProcessContext::kPlaying) != 0;
        const bool tempo_valid = (ctx.state & ProcessContext::kTempoValid) != 0 && ctx.tempo > 0.0;
        transport.tempo_bpm = tempo_valid ? ctx.tempo : 120.0;
        transport.project_time_music = (ctx.state & ProcessContext::kProjectTimeMusicValid) != 0
                                           ? ctx.projectTimeMusic
                                           : 0.0;
        daw_tempo_valid_.store(tempo_valid ? 1 : 0);
        daw_bpm_.store(transport.tempo_bpm);
        daw_playing_.store(transport.playing ? 1 : 0);
        daw_project_time_.store(transport.project_time_music);
    } else {
        daw_tempo_valid_.store(0);
        daw_playing_.store(0);
    }

    if (data.numOutputs <= 0) return kResultOk;
    AudioBusBuffers& out_bus = data.outputs[0];
    if (out_bus.numChannels <= 0 || !out_bus.channelBuffers32) return kResultOk;
    const int32 out_channels = std::min<int32>(out_bus.numChannels, 2);
    if (!out_bus.channelBuffers32[0]) return kResultOk;

    // 3) Pass-through input -> output, then mix the preview engine on top.
    const AudioBusBuffers* in_bus = nullptr;
    int32 in_channels = 0;
    if (data.numInputs > 0 && data.inputs[0].channelBuffers32 && data.inputs[0].numChannels > 0) {
        in_bus = &data.inputs[0];
        in_channels = in_bus->numChannels;
    }
    for (int32 ch = 0; ch < out_channels; ++ch) {
        float* dst = out_bus.channelBuffers32[ch];
        if (!dst) continue;
        const float* src = nullptr;
        if (in_bus) {
            const int32 src_ch = ch < in_channels ? ch : 0;
            src = in_bus->channelBuffers32[src_ch];
        }
        if (src && src != dst) {
            std::memcpy(dst, src, static_cast<size_t>(data.numSamples) * sizeof(float));
        } else if (!src) {
            std::memset(dst, 0, static_cast<size_t>(data.numSamples) * sizeof(float));
        }
    }
    out_bus.silenceFlags = 0;

    float* out_ptrs[2] = {out_bus.channelBuffers32[0],
                          out_channels > 1 ? out_bus.channelBuffers32[1] : nullptr};
    if (!out_ptrs[1]) {
        // Mono output: still valid, engine mixes down to channel 0.
    }
    engine_.process(out_ptrs, out_channels, data.numSamples, transport);
    return kResultOk;
}

void CratesiftProcessor::sendDawInfoToController() {
    IMessage* msg = allocateMessage();
    if (!msg) return;
    msg->setMessageID(vstmsg::kDawInfo);
    IAttributeList* attrs = msg->getAttributes();
    vstmsg::setFloatAttr(attrs, "bpm", daw_bpm_.load());
    vstmsg::setFloatAttr(attrs, "time", daw_project_time_.load());
    vstmsg::setIntAttr(attrs, "playing", daw_playing_.load());
    vstmsg::setIntAttr(attrs, "tempo_valid", daw_tempo_valid_.load());
    sendMessage(msg);
    msg->release();
}

void CratesiftProcessor::sendRenderDone(const std::string& src, const std::string& out, bool ok,
                                        int64_t generation) {
    // Called on the preview/loader thread: only store the result safely.
    std::lock_guard<std::mutex> lock(render_reply_mutex_);
    render_reply_pending_ = true;
    render_reply_ok_ = ok;
    render_reply_generation_ = generation;
    render_reply_src_ = src;
    render_reply_out_ = out;
}

void CratesiftProcessor::replyToPoll() {
    // Called from notify() on the UI thread, so host connection proxies accept the messages.
    sendDawInfoToController();
    std::string src, out;
    bool ok = false;
    bool pending = false;
    int64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(render_reply_mutex_);
        pending = render_reply_pending_;
        ok = render_reply_ok_;
        generation = render_reply_generation_;
        src = render_reply_src_;
        out = render_reply_out_;
        render_reply_pending_ = false;
    }
    if (!pending) return;
    IMessage* msg = allocateMessage();
    if (!msg) return;
    msg->setMessageID(vstmsg::kRenderDone);
    IAttributeList* attrs = msg->getAttributes();
    vstmsg::setStringAttr(attrs, "src", src);
    vstmsg::setStringAttr(attrs, "out", out);
    vstmsg::setIntAttr(attrs, "ok", ok ? 1 : 0);
    vstmsg::setIntAttr(attrs, "gen", generation);
    sendMessage(msg);
    msg->release();
}

tresult PLUGIN_API CratesiftProcessor::notify(IMessage* message) {
    if (!message || !service_) return kResultFalse;
    const char* id = message->getMessageID();
    if (!id) return kResultFalse;
    IAttributeList* attrs = message->getAttributes();
    if (std::strcmp(id, vstmsg::kLoadAndPlay) == 0) {
        std::string path;
        vstmsg::WireParams wire;
        if (vstmsg::getStringAttr(attrs, "path", path) &&
            vstmsg::getBinaryAttr(attrs, "params", &wire, sizeof(wire))) {
            applyWireToAtomics(wire);
            service_->loadAndPlay(path, wire);
            return kResultOk;
        }
    } else if (std::strcmp(id, vstmsg::kUpdateParams) == 0) {
        vstmsg::WireParams wire;
        if (vstmsg::getBinaryAttr(attrs, "params", &wire, sizeof(wire))) {
            applyWireToAtomics(wire);
            service_->updateParams(wire);
            return kResultOk;
        }
    } else if (std::strcmp(id, vstmsg::kStop) == 0) {
        service_->stopPlayback();
        return kResultOk;
    } else if (std::strcmp(id, vstmsg::kSeek) == 0) {
        int64_t frame = 0;
        if (vstmsg::getIntAttr(attrs, "frame", frame)) {
            service_->seek(static_cast<uint32_t>(std::max<int64_t>(0, frame)));
            return kResultOk;
        }
    } else if (std::strcmp(id, vstmsg::kPrefetch) == 0) {
        std::string joined;
        if (vstmsg::getStringAttr(attrs, "paths", joined)) {
            service_->prefetch(splitString(joined, '\n'));
            return kResultOk;
        }
    } else if (std::strcmp(id, vstmsg::kRender) == 0) {
        std::string path;
        vstmsg::WireParams wire;
        int64_t generation = 0;
        if (vstmsg::getStringAttr(attrs, "path", path) &&
            vstmsg::getBinaryAttr(attrs, "params", &wire, sizeof(wire))) {
            vstmsg::getIntAttr(attrs, "gen", generation);
            service_->render(path, wire, generation);
            return kResultOk;
        }
    } else if (std::strcmp(id, vstmsg::kReset) == 0) {
        service_->resetEngine();
        return kResultOk;
    } else if (std::strcmp(id, vstmsg::kPoll) == 0) {
        replyToPoll();
        return kResultOk;
    }
    return AudioEffect::notify(message);
}

tresult PLUGIN_API CratesiftProcessor::getState(IBStream* state) {
    if (!state) return kResultFalse;
    vstmsg::DspState dsp;
    dsp.pitch_semitones = a_pitch_.load();
    dsp.gain_linear = a_gain_linear_.load();
    dsp.loop = a_loop_.load();
    dsp.reverse = a_reverse_.load();
    dsp.mono = a_mono_.load();
    dsp.tempo_sync_mode = a_tempo_sync_.load();
    dsp.key_sync = a_key_sync_.load();
    dsp.quantize = a_quantize_.load();
    dsp.clean_mode = a_clean_.load();
    dsp.project_key = a_project_key_.load();
    int32 written = 0;
    return state->write(&dsp, sizeof(dsp), &written) == kResultOk && written == sizeof(dsp)
               ? kResultOk
               : kResultFalse;
}

tresult PLUGIN_API CratesiftProcessor::setState(IBStream* state) {
    if (!state) return kResultFalse;
    vstmsg::DspState dsp;
    int32 read_bytes = 0;
    if (state->read(&dsp, sizeof(dsp), &read_bytes) != kResultOk || read_bytes != sizeof(dsp)) {
        return kResultFalse;
    }
    if (dsp.magic != 0x43524154u) return kResultFalse;
    a_pitch_.store(std::clamp(dsp.pitch_semitones, -24.0f, 24.0f));
    a_gain_linear_.store(std::clamp(dsp.gain_linear, 0.0f, 16.0f));
    a_loop_.store(dsp.loop ? 1 : 0);
    a_reverse_.store(dsp.reverse ? 1 : 0);
    a_mono_.store(dsp.mono ? 1 : 0);
    a_tempo_sync_.store(std::clamp(dsp.tempo_sync_mode, 0, 2));
    a_key_sync_.store(dsp.key_sync ? 1 : 0);
    a_quantize_.store(dsp.quantize ? 1 : 0);
    a_clean_.store(dsp.clean_mode ? 1 : 0);
    a_project_key_.store(std::clamp(dsp.project_key, 0, 11));
    return kResultOk;
}

} // namespace cratesift::vst
