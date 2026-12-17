#pragma once

#include "pluginterfaces/base/funknown.h"

namespace Steinberg::Vst {

// Stable UUIDs for Cratesift Sample Manager.
static const FUID kCratesiftProcessorUID(0x43726174, 0x65736966, 0x74330001, 0x00000001);
static const FUID kCratesiftControllerUID(0x43726174, 0x65736966, 0x74330001, 0x00000002);

static constexpr const char* kCratesiftPluginName = "Cratesift Sample Manager";
static constexpr const char* kCratesiftVendor = "Oxojo";
static constexpr const char* kCratesiftUrl = "https://github.com/Oxojo/cratesift";
static constexpr const char* kCratesiftEmail = "noreply@oxojo.dev";
static constexpr const char* kCratesiftCategory = "Fx";
static constexpr const char* kCratesiftSubCategories = "Fx|Tools";
static constexpr const char* kCratesiftVersion = "1.0.0";

} // namespace Steinberg::Vst
