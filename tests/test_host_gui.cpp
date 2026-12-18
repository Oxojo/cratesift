// Host-side end-to-end integration test: loads the built VST3 bundle through the
// official hosting module, connects processor/controller, prepares a temporary
// library, attaches the real Dear ImGui view to a Win32 window, pumps the message
// loop, clicks a sample row in the UI and verifies that preview audio reaches the
// processor output.
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/connectionproxy.h"

#include "pluginterfaces/base/ipluginbase.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include "core/common/paths.hpp"
#include "core/index/database.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

template <typename T>
T* query_interface(FUnknown* obj) {
    if (!obj) return nullptr;
    T* out = nullptr;
    if (obj->queryInterface(T::iid, reinterpret_cast<void**>(&out)) != kResultOk) return nullptr;
    return out;
}

LRESULT CALLBACK host_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void writeWavFloat32(const std::filesystem::path& path, uint32_t sr, uint16_t channels,
                     const std::vector<float>& interleaved) {
    const uint32_t frames = static_cast<uint32_t>(interleaved.size() / channels);
    const uint32_t data_bytes = static_cast<uint32_t>(interleaved.size() * sizeof(float));
    std::vector<uint8_t> bytes;
    auto push32 = [&](uint32_t v) {
        bytes.push_back(static_cast<uint8_t>(v)); bytes.push_back(static_cast<uint8_t>(v >> 8));
        bytes.push_back(static_cast<uint8_t>(v >> 16)); bytes.push_back(static_cast<uint8_t>(v >> 24));
    };
    auto push16 = [&](uint16_t v) {
        bytes.push_back(static_cast<uint8_t>(v)); bytes.push_back(static_cast<uint8_t>(v >> 8));
    };
    auto tag = [&](const char* t) { for (int i = 0; i < 4; ++i) bytes.push_back(static_cast<uint8_t>(t[i])); };
    tag("RIFF"); push32(36 + data_bytes); tag("WAVE");
    tag("fmt "); push32(16); push16(3); push16(channels); push32(sr);
    push32(sr * channels * 4); push16(channels * 4); push16(32);
    tag("data"); push32(data_bytes);
    const uint8_t* raw = reinterpret_cast<const uint8_t*>(interleaved.data());
    bytes.insert(bytes.end(), raw, raw + data_bytes);
    (void)frames;
    FILE* f = nullptr;
    _wfopen_s(&f, path.c_str(), L"wb");
    if (f) {
        fwrite(bytes.data(), 1, bytes.size(), f);
        fclose(f);
    }
}

std::vector<float> makeTone(double seconds, uint32_t sr, float freq, float gain) {
    const uint32_t frames = static_cast<uint32_t>(seconds * sr);
    std::vector<float> mono(frames);
    for (uint32_t i = 0; i < frames; ++i) {
        mono[i] = gain * std::sin(6.28318530718f * freq * static_cast<float>(i) / sr);
    }
    return mono;
}

void pump_messages(int milliseconds) {
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() < milliseconds) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(4);
    }
}

} // namespace

int main(int argc, char** argv) {
    if (HWND console = GetConsoleWindow()) ShowWindow(console, SW_HIDE);
#ifdef CRATESIFT_TEST_BUNDLE_DIR
    std::string bundle = argc > 1 ? argv[1] : CRATESIFT_TEST_BUNDLE_DIR;
#else
    std::string bundle = argc > 1 ? argv[1] : "build/VST3/Cratesift.vst3";
#endif
    const int run_seconds = argc > 2 ? std::max(1, std::atoi(argv[2])) : 2;

    // Isolate app data and create a small library before loading the plugin.
    namespace fs = std::filesystem;
    const fs::path app_root = std::filesystem::temp_directory_path() / "cratesift_gui_test_appdata";
    std::error_code ec;
    fs::remove_all(app_root, ec);
    const fs::path library_dir = app_root / "library";
    fs::create_directories(library_dir, ec);
    SetEnvironmentVariableW(L"LOCALAPPDATA", app_root.c_str());

    constexpr uint32_t kSr = 48000;
    const auto kick_mono = makeTone(0.5, kSr, 110.0f, 0.8f);
    writeWavFloat32(library_dir / "Kick_GuiTest_120bpm.wav", kSr, 1, kick_mono);
    const auto loop_mono = makeTone(1.0, kSr, 220.0f, 0.6f);
    std::vector<float> loop_stereo;
    loop_stereo.reserve(loop_mono.size() * 2);
    for (float s : loop_mono) { loop_stereo.push_back(s); loop_stereo.push_back(s); }
    writeWavFloat32(library_dir / "Synth_Loop_GuiTest_120bpm.wav", kSr, 2, loop_stereo);

    {
        cratesift::Database db;
        if (db.open(app_root / "SampleManager" / "library.db")) {
            db.addWatchedFolder(cratesift::utf8FromPath(library_dir));
            db.close();
        }
    }

    std::string error;
    auto module = VST3::Hosting::Module::create(bundle, error);
    if (!module) {
        std::printf("Module::create failed: %s\n", error.c_str());
        return 1;
    }
    auto* host_app = new HostApplication();
    const auto& factory = module->getFactory();
    factory.setHostContext(host_app);

    IPtr<IComponent> component;
    IPtr<IEditController> controller;
    for (const auto& info : factory.classInfos()) {
        if (info.category() == "Audio Module Class") {
            component = factory.createInstance<IComponent>(info.ID());
        } else if (info.category() == "Component Controller Class") {
            controller = factory.createInstance<IEditController>(info.ID());
        }
    }
    if (!component || !controller) {
        std::printf("failed to instantiate component/controller\n");
        return 1;
    }
    auto* comp_base = query_interface<IPluginBase>(component.get());
    auto* ctrl_base = query_interface<IPluginBase>(controller.get());
    auto* audio_proc = query_interface<IAudioProcessor>(component.get());
    if (!comp_base || !ctrl_base || !audio_proc) {
        std::printf("missing base interfaces\n");
        return 1;
    }
    if (comp_base->initialize(host_app) != kResultOk ||
        ctrl_base->initialize(host_app) != kResultOk) {
        std::printf("initialize failed\n");
        return 1;
    }

    auto* comp_icp = query_interface<IConnectionPoint>(component.get());
    auto* ctrl_icp = query_interface<IConnectionPoint>(controller.get());
    auto* comp_proxy = new ConnectionProxy(comp_icp);
    auto* ctrl_proxy = new ConnectionProxy(ctrl_icp);
    comp_proxy->connect(ctrl_icp);
    ctrl_proxy->connect(comp_icp);

    ProcessSetup setup{};
    setup.processMode = kRealtime;
    setup.symbolicSampleSize = kSample32;
    setup.maxSamplesPerBlock = 512;
    setup.sampleRate = 48000.0;
    audio_proc->setupProcessing(setup);
    component->setActive(true);
    audio_proc->setProcessing(true);

    ProcessContext ctx{};
    ctx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid |
                ProcessContext::kProjectTimeMusicValid;
    ctx.sampleRate = 48000.0;
    ctx.tempo = 128.0;
    ctx.projectTimeMusic = 2.5;
    float left[512] = {};
    float right[512] = {};
    float* channels[2] = {left, right};
    AudioBusBuffers in_bus{};
    in_bus.numChannels = 2;
    in_bus.channelBuffers32 = channels;
    AudioBusBuffers out_bus{};
    out_bus.numChannels = 2;
    out_bus.channelBuffers32 = channels;
    ProcessData data{};
    data.processMode = kRealtime;
    data.symbolicSampleSize = kSample32;
    data.numSamples = 512;
    data.numInputs = 1;
    data.inputs = &in_bus;
    data.numOutputs = 1;
    data.outputs = &out_bus;
    data.processContext = &ctx;

    // Create parent window for the plugin view. The background engine starts lazily
    // when the editor attaches (editor-open only), so attach before waiting for indexing.
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = host_wnd_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"CratesiftHostTestWindow";
    RegisterClassExW(&wc);
    HWND parent = CreateWindowExW(0, wc.lpszClassName, L"Cratesift Host Test", WS_POPUP | WS_VISIBLE,
                                  40, 40, 1280, 820, nullptr, nullptr, wc.hInstance, nullptr);
    if (!parent) {
        std::printf("failed to create host window\n");
        return 1;
    }

    IPlugView* view = controller->createView(ViewType::kEditor);
    if (!view) {
        std::printf("createView failed\n");
        return 1;
    }
    if (view->isPlatformTypeSupported(kPlatformTypeHWND) != kResultTrue) {
        std::printf("HWND platform type not supported\n");
        return 1;
    }
    ViewRect vr{};
    view->getSize(&vr);
    MoveWindow(parent, 40, 40, vr.right - vr.left, vr.bottom - vr.top, TRUE);
    tresult attach_res = view->attached(parent, kPlatformTypeHWND);
    if (attach_res != kResultOk) {
        std::printf("view attached failed: %d\n", static_cast<int>(attach_res));
        return 1;
    }
    SetWindowPos(parent, HWND_TOPMOST, 40, 40, vr.right - vr.left, vr.bottom - vr.top, SWP_SHOWWINDOW);
    SetForegroundWindow(parent);

    // Wait up to ~8 s for the delayed initial scan and the two analysis jobs to finish.
    bool indexed = false;
    for (int attempt = 0; attempt < 160; ++attempt) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        cratesift::Database db;
        if (db.open(app_root / "SampleManager" / "library.db")) {
            auto ids = db.allSampleIds();
            if (ids.size() >= 2) {
                bool all_done = true;
                for (int64_t id : ids) {
                    auto row = db.getSample(id);
                    if (!row || row->analysis_stage < 2) { all_done = false; break; }
                }
                if (all_done) indexed = true;
            }
            db.close();
        }
        if (indexed) break;
        pump_messages(50);
    }
    if (!indexed) {
        std::printf("background analysis did not finish in time\n");
        return 1;
    }
    // Let the debounced index rebuild settle.
    pump_messages(700);

    // Find the child renderer window and click the first sample row.
    HWND child = GetWindow(parent, GW_CHILD);
    bool audio_observed = false;
    int frames = 0;
    const auto start = std::chrono::steady_clock::now();
    bool clicked = false;
    while (std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count() < run_seconds) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        if (child && !audio_observed && (elapsed_ms % 400) < 20 && elapsed_ms > 200) {
            RECT cr{};
            GetClientRect(child, &cr);
            static bool printed_rect = false;
            if (!printed_rect) {
                std::printf("clicking child window %dx%d at t=%lld ms\n",
                            static_cast<int>(cr.right - cr.left), static_cast<int>(cr.bottom - cr.top),
                            static_cast<long long>(elapsed_ms));
                printed_rect = true;
            }
            // Retry the first sample row (center of row 0 in the list panel).
            // Move the real cursor too so ImGui's TrackMouseEvent does not emit WM_MOUSELEAVE.
            POINT cursor_pos{430, 134};
            ClientToScreen(child, &cursor_pos);
            SetCursorPos(cursor_pos.x, cursor_pos.y);
            LPARAM pos = MAKELPARAM(430, 134);
            SendMessageW(child, WM_MOUSEMOVE, 0, pos);
            pump_messages(30);
            SendMessageW(child, WM_LBUTTONDOWN, MK_LBUTTON, pos);
            pump_messages(40);
            SendMessageW(child, WM_LBUTTONUP, 0, pos);
            pump_messages(60);
        }
        // Process audio and check for non-zero preview output after selection.
        std::memset(left, 0, sizeof(left));
        std::memset(right, 0, sizeof(right));
        audio_proc->process(data);
        double energy = 0.0;
        for (int i = 0; i < 512; ++i) energy += left[i] * left[i] + right[i] * right[i];
        if (energy > 1e-5) audio_observed = true;
        ctx.projectTimeMusic += 512.0 / 48000.0 * (128.0 / 60.0);
        Sleep(4);
        ++frames;
    }
    std::printf("GUI test pumped %d iterations with view attached (preview audio observed: %s)\n",
                frames, audio_observed ? "yes" : "no");

    view->removed();
    view->release();
    audio_proc->setProcessing(false);
    component->setActive(false);
    comp_proxy->disconnect();
    ctrl_proxy->disconnect();
    comp_proxy->release();
    ctrl_proxy->release();
    comp_icp->release();
    ctrl_icp->release();
    ctrl_base->terminate();
    comp_base->terminate();
    ctrl_base->release();
    comp_base->release();
    audio_proc->release();
    controller = nullptr;
    component = nullptr;
    DestroyWindow(parent);
    host_app->release();
    module.reset();
    fs::remove_all(app_root, ec);

    if (!audio_observed) {
        std::printf("GUI integration test FAILED: no preview audio observed after row click\n");
        return 1;
    }
    std::printf("GUI integration test passed.\n");
    return 0;
}
