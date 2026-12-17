#include "plugin_vst3/cids.hpp"
#include "plugin_vst3/controller.hpp"
#include "plugin_vst3/processor.hpp"

#include "public.sdk/source/main/pluginfactory.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

#if SMTG_OS_WINDOWS
#define CRATESIFT_EXPORT extern "C" __declspec(dllexport)
#else
#define CRATESIFT_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// Export the VST3 factory under the undecorated name expected by hosts on every platform.
CRATESIFT_EXPORT IPluginFactory* PLUGIN_API GetPluginFactory() {
    if (!gPluginFactory) {
        static PFactoryInfo factoryInfo(kCratesiftVendor, kCratesiftUrl, kCratesiftEmail,
                                        PFactoryInfo::kNoFlags);
        gPluginFactory = new CPluginFactory(factoryInfo);

        DEF_CLASS2(INLINE_UID_FROM_FUID(kCratesiftProcessorUID),
                   PClassInfo::kManyInstances,
                   kVstAudioEffectClass,
                   kCratesiftPluginName,
                   Vst::kDistributable,
                   kCratesiftSubCategories,
                   kCratesiftVersion,
                   kVstVersionString,
                   cratesift::vst::CratesiftProcessor::createInstance)

        DEF_CLASS2(INLINE_UID_FROM_FUID(kCratesiftControllerUID),
                   PClassInfo::kManyInstances,
                   kVstComponentControllerClass,
                   "Cratesift Sample Manager Controller",
                   0,
                   "",
                   kCratesiftVersion,
                   kVstVersionString,
                   cratesift::vst::CratesiftController::createInstance)
    } else {
        gPluginFactory->addRef();
    }
    return gPluginFactory;
}
