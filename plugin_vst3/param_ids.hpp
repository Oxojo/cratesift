#pragma once

#include "pluginterfaces/vst/vsttypes.h"

namespace cratesift::vstparam {

inline constexpr Steinberg::Vst::ParamID kPitch = 0;
inline constexpr Steinberg::Vst::ParamID kGain = 1;
inline constexpr Steinberg::Vst::ParamID kLoop = 2;
inline constexpr Steinberg::Vst::ParamID kReverse = 3;
inline constexpr Steinberg::Vst::ParamID kMono = 4;
inline constexpr Steinberg::Vst::ParamID kTempoSync = 5;
inline constexpr Steinberg::Vst::ParamID kKeySync = 6;
inline constexpr Steinberg::Vst::ParamID kQuantize = 7;
inline constexpr Steinberg::Vst::ParamID kCleanMode = 8;
inline constexpr Steinberg::Vst::ParamID kProjectKey = 9;
inline constexpr int32_t kParamCount = 10;

inline double pitchToNormalized(float semitones) {
    return (static_cast<double>(semitones) + 12.0) / 24.0;
}
inline float normalizedToPitch(double norm) {
    return static_cast<float>(norm * 24.0 - 12.0);
}
inline double gainDbToNormalized(float db) {
    return (static_cast<double>(db) + 24.0) / 36.0;
}
inline float normalizedToGainDb(double norm) {
    return static_cast<float>(norm * 36.0 - 24.0);
}

} // namespace cratesift::vstparam
