#pragma once

#include "core/common/types.hpp"

#include "pluginterfaces/vst/ivstattributes.h"
#include "pluginterfaces/vst/ivstmessage.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace cratesift::vstmsg {

inline constexpr const char* kLoadAndPlay = "Cratesift.LoadAndPlay";
inline constexpr const char* kUpdateParams = "Cratesift.UpdateParams";
inline constexpr const char* kStop = "Cratesift.Stop";
inline constexpr const char* kSeek = "Cratesift.Seek";
inline constexpr const char* kPrefetch = "Cratesift.Prefetch";
inline constexpr const char* kRender = "Cratesift.Render";
inline constexpr const char* kRenderDone = "Cratesift.RenderDone";
inline constexpr const char* kDawInfo = "Cratesift.DawInfo";
inline constexpr const char* kReset = "Cratesift.Reset";
inline constexpr const char* kPoll = "Cratesift.Poll";

// Fixed-layout POD shared through IMessage binary attributes.
struct WireParams {
    uint32_t trim_start_frame = 0;
    uint32_t trim_end_frame = 0;
    uint32_t fade_in_frames = 48;
    uint32_t fade_out_frames = 48;
    float pitch_semitones = 0.0f;
    float gain_linear = 1.0f;
    int32_t flags = 0; // bit0 loop, bit1 reverse, bit2 mono, bit3 key_sync, bit4 quantize, bit5 clean
    int32_t tempo_sync_mode = 1;
    int32_t quantize_grid_beats = 1;
    int32_t project_key = 0;
    float sample_bpm = 0.0f;
    int32_t sample_key = -1;
    int32_t sample_is_loop = 0;
    int32_t sample_type = 0;
    float tempo_ratio = 1.0f;
    uint32_t reserved = 0;
};
static_assert(sizeof(WireParams) == 64, "WireParams must stay a compact 64-byte POD");

inline WireParams encodeWire(const PreviewParams& p, double sample_bpm, int sample_key,
                             bool sample_is_loop, uint8_t sample_type, double tempo_ratio = 1.0) {
    WireParams w;
    w.trim_start_frame = p.trim_start_frame;
    w.trim_end_frame = p.trim_end_frame;
    w.fade_in_frames = p.fade_in_frames;
    w.fade_out_frames = p.fade_out_frames;
    w.pitch_semitones = p.pitch_semitones;
    w.gain_linear = p.gain_linear;
    w.flags = (p.loop_enabled ? 1 : 0) | (p.reverse_enabled ? 2 : 0) | (p.mono_enabled ? 4 : 0) |
              (p.key_sync ? 8 : 0) | (p.quantize_start ? 16 : 0) | (p.stretch_clean_mode ? 32 : 0);
    w.tempo_sync_mode = static_cast<int32_t>(p.tempo_sync_mode);
    w.quantize_grid_beats = p.quantize_grid_beats;
    w.project_key = p.project_key;
    w.sample_bpm = static_cast<float>(sample_bpm);
    w.sample_key = sample_key;
    w.sample_is_loop = sample_is_loop ? 1 : 0;
    w.sample_type = sample_type;
    w.tempo_ratio = static_cast<float>(tempo_ratio);
    return w;
}

inline PreviewParams decodeWire(const WireParams& w, double* sample_bpm = nullptr,
                                int* sample_key = nullptr, bool* sample_is_loop = nullptr,
                                uint8_t* sample_type = nullptr, double* tempo_ratio = nullptr) {
    PreviewParams p;
    p.trim_start_frame = w.trim_start_frame;
    p.trim_end_frame = w.trim_end_frame;
    p.fade_in_frames = w.fade_in_frames;
    p.fade_out_frames = w.fade_out_frames;
    p.pitch_semitones = w.pitch_semitones;
    p.gain_linear = w.gain_linear;
    p.loop_enabled = (w.flags & 1) != 0;
    p.reverse_enabled = (w.flags & 2) != 0;
    p.mono_enabled = (w.flags & 4) != 0;
    p.key_sync = (w.flags & 8) != 0;
    p.quantize_start = (w.flags & 16) != 0;
    p.stretch_clean_mode = (w.flags & 32) != 0;
    p.tempo_sync_mode = static_cast<TempoSyncMode>(w.tempo_sync_mode);
    p.quantize_grid_beats = w.quantize_grid_beats > 0 ? w.quantize_grid_beats : 1;
    p.project_key = w.project_key;
    if (sample_bpm) *sample_bpm = w.sample_bpm;
    if (sample_key) *sample_key = w.sample_key;
    if (sample_is_loop) *sample_is_loop = w.sample_is_loop != 0;
    if (sample_type) *sample_type = static_cast<uint8_t>(w.sample_type);
    if (tempo_ratio) *tempo_ratio = w.tempo_ratio;
    return p;
}

// POD for processor getState/setState and controller setComponentState.
struct DspState {
    uint32_t magic = 0x43524154; // 'CRAT'
    uint32_t version = 1;
    float pitch_semitones = 0.0f;
    float gain_linear = 1.0f;
    int32_t loop = 0;
    int32_t reverse = 0;
    int32_t mono = 0;
    int32_t tempo_sync_mode = 1;
    int32_t key_sync = 0;
    int32_t quantize = 0;
    int32_t clean_mode = 1;
    int32_t project_key = 0;
};
static_assert(sizeof(DspState) == 48, "DspState layout changed");

inline void setBinaryAttr(Steinberg::Vst::IAttributeList* attrs, const char* id, const void* data,
                          uint32_t size) {
    if (attrs) attrs->setBinary(id, data, size);
}

inline void setStringAttr(Steinberg::Vst::IAttributeList* attrs, const char* id,
                          const std::string& value) {
    if (attrs) attrs->setBinary(id, value.data(), static_cast<uint32_t>(value.size()));
}

inline bool getBinaryAttr(Steinberg::Vst::IAttributeList* attrs, const char* id, void* dst,
                          uint32_t expected_size) {
    if (!attrs || !dst) return false;
    const void* data = nullptr;
    uint32_t size = 0;
    if (attrs->getBinary(id, data, size) != Steinberg::kResultOk) return false;
    if (!data || size < expected_size) return false;
    std::memcpy(dst, data, expected_size);
    return true;
}

inline bool getStringAttr(Steinberg::Vst::IAttributeList* attrs, const char* id,
                          std::string& out) {
    if (!attrs) return false;
    const void* data = nullptr;
    uint32_t size = 0;
    if (attrs->getBinary(id, data, size) != Steinberg::kResultOk) return false;
    if (!data || size == 0) {
        out.clear();
        return true;
    }
    out.assign(static_cast<const char*>(data), size);
    return true;
}

inline void setIntAttr(Steinberg::Vst::IAttributeList* attrs, const char* id, int64_t value) {
    if (attrs) attrs->setInt(id, value);
}

inline bool getIntAttr(Steinberg::Vst::IAttributeList* attrs, const char* id, int64_t& value) {
    if (!attrs) return false;
    return attrs->getInt(id, value) == Steinberg::kResultOk;
}

inline void setFloatAttr(Steinberg::Vst::IAttributeList* attrs, const char* id, double value) {
    if (attrs) attrs->setFloat(id, value);
}

inline bool getFloatAttr(Steinberg::Vst::IAttributeList* attrs, const char* id, double& value) {
    if (!attrs) return false;
    return attrs->getFloat(id, value) == Steinberg::kResultOk;
}

} // namespace cratesift::vstmsg
