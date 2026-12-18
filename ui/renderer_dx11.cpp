#include "ui/renderer.hpp"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "core/platform/native_dnd.hpp"
#include "ui/app_view.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <memory>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam,
                                                             LPARAM lParam);

namespace cratesift::ui {

struct PlatformRenderer::Impl {
    AppController* controller = nullptr;
    float scale = 1.0f;

    HWND parent = nullptr;
    HWND hwnd = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain* swap_chain = nullptr;
    ID3D11RenderTargetView* render_target = nullptr;
    int width = 0;
    int height = 0;
    bool imgui_dx11_ready = false;
    bool imgui_win32_ready = false;
    bool context_ready = false;
    bool running = false;
    bool rendering = false; // reentrancy guard for WM_TIMER during modal drag loops
    std::unique_ptr<AppView> view;

    bool create_render_target() {
        ID3D11Texture2D* back_buffer = nullptr;
        if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) || !back_buffer) return false;
        HRESULT hr = device->CreateRenderTargetView(back_buffer, nullptr, &render_target);
        back_buffer->Release();
        return SUCCEEDED(hr);
    }

    void cleanup_render_target() {
        if (render_target) {
            render_target->Release();
            render_target = nullptr;
        }
    }

    bool create_device(HWND window, int w, int h) {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Width = static_cast<UINT>(std::max(1, w));
        sd.BufferDesc.Height = static_cast<UINT>(std::max(1, h));
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = window;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL obtained = D3D_FEATURE_LEVEL_11_0;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
            &swap_chain, &device, &obtained, &context);
        if (hr == DXGI_ERROR_UNSUPPORTED) {
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &sd,
                &swap_chain, &device, &obtained, &context);
        }
        if (FAILED(hr)) {
            if (swap_chain) { swap_chain->Release(); swap_chain = nullptr; }
            if (context) { context->Release(); context = nullptr; }
            if (device) { device->Release(); device = nullptr; }
            return false;
        }
        width = w;
        height = h;
        return create_render_target();
    }

    void release_device() {
        cleanup_render_target();
        if (swap_chain) { swap_chain->Release(); swap_chain = nullptr; }
        if (context) { context->Release(); context = nullptr; }
        if (device) { device->Release(); device = nullptr; }
    }

    void resize(int w, int h) {
        if (!swap_chain || !device || w <= 0 || h <= 0) return;
        if (w == width && h == height && render_target) return;
        width = w;
        height = h;
        if (context) {
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->Flush();
        }
        cleanup_render_target();
        if (FAILED(swap_chain->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h),
                                             DXGI_FORMAT_UNKNOWN, 0))) {
            return;
        }
        create_render_target();
    }

    void render_frame() {
        // Native OLE drag sessions pump a modal message loop; never re-enter an ImGui frame.
        if (rendering) return;
        if (!running || !swap_chain || !render_target || !view || !hwnd || !context_ready) return;
        // Do not burn GPU/CPU while the editor is hidden/minimized or its host is iconic.
        if (!IsWindowVisible(hwnd)) return;
        HWND owner = GetParent(hwnd);
        if (owner && IsIconic(owner)) return;
        rendering = true;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        const ImGuiIO& io = ImGui::GetIO();
        view->draw(io.DisplaySize.x, io.DisplaySize.y, hwnd);

        ImGui::Render();
        const float clear_color[4] = {0.055f, 0.065f, 0.085f, 1.0f};
        context->OMSetRenderTargets(1, &render_target, nullptr);
        context->ClearRenderTargetView(render_target, clear_color);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        // Non-blocking present: never stall the DAW UI thread on vsync.
        const HRESULT hr = swap_chain->Present(0, 0);
        if (FAILED(hr)) {
            // Device removed/reset: stop drawing instead of spinning on a broken swap chain.
            running = false;
        }
        // Start any OS drag AFTER the frame is complete and with rendering=true so
        // WM_TIMER messages pumped inside DoDragDrop are ignored.
        const std::string drag_path = view ? view->consumePendingDrag() : std::string();
        if (!drag_path.empty() && hwnd) {
            cratesift::platform::startFileDrag(hwnd, {drag_path}, true);
            if (ImGui::GetCurrentContext() != nullptr) {
                ImGui::GetIO().AddMouseButtonEvent(0, false);
            }
        }
        rendering = false;
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCDESTROY) {
            if (self) self->hwnd = nullptr;
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        if (self && self->context_ready && self->running && !self->rendering &&
            (msg == WM_LBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_RBUTTONDOWN)) {
            SetFocus(hwnd);
        }
        if (self && self->context_ready && !self->rendering &&
            ImGui::GetCurrentContext() != nullptr) {
            if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) return TRUE;
        }
        switch (msg) {
            case WM_SIZE:
                if (self && self->running && wParam != SIZE_MINIMIZED) {
                    const int w = static_cast<int>(LOWORD(lParam));
                    const int h = static_cast<int>(HIWORD(lParam));
                    if (w > 0 && h > 0) self->resize(w, h);
                }
                return 0;
            case WM_TIMER:
                if (self && wParam == 1) {
                    self->render_frame();
                    return 0;
                }
                break;
            case WM_ERASEBKGND:
                return 1;
            case WM_DESTROY:
                return 0;
            default:
                break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
};

PlatformRenderer::PlatformRenderer(AppController* controller, float scale)
    : impl_(std::make_unique<Impl>()) {
    impl_->controller = controller;
    impl_->scale = scale > 0.1f ? scale : 1.0f;
}

PlatformRenderer::~PlatformRenderer() { detach(); }

bool PlatformRenderer::attach(void* parent_handle, int width, int height) {
    if (!impl_ || !parent_handle || impl_->hwnd) return impl_ && impl_->hwnd != nullptr;
    Impl& d = *impl_;
    d.parent = static_cast<HWND>(parent_handle);

    static bool class_registered = false;
    static const wchar_t* kClassName = L"CratesiftImGuiView";
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!class_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_CLASSDC;
        wc.lpfnWndProc = Impl::wnd_proc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
        wc.lpszClassName = kClassName;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        class_registered = true;
    }

    RECT parent_rect{};
    if (GetClientRect(d.parent, &parent_rect)) {
        const int pw = parent_rect.right - parent_rect.left;
        const int ph = parent_rect.bottom - parent_rect.top;
        if (pw > 1 && ph > 1) {
            width = pw;
            height = ph;
        }
    }
    width = std::max(1, width);
    height = std::max(1, height);

    d.hwnd = CreateWindowExW(0, kClassName, L"Cratesift", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                             0, 0, width, height, d.parent, nullptr, instance, &d);
    if (!d.hwnd) return false;

    if (!d.create_device(d.hwnd, width, height)) {
        DestroyWindow(d.hwnd);
        d.hwnd = nullptr;
        return false;
    }

    ImGui::CreateContext();
    d.context_ready = true;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    applyFonts(d.scale);
    applyTheme(d.scale);
    ImGui_ImplWin32_Init(d.hwnd);
    d.imgui_win32_ready = true;
    ImGui_ImplDX11_Init(d.device, d.context);
    d.imgui_dx11_ready = true;
    d.view = std::make_unique<AppView>(d.controller);
    d.running = true;
    ShowWindow(d.hwnd, SW_SHOW);
    UpdateWindow(d.hwnd);
    SetTimer(d.hwnd, 1, 16, nullptr);
    return true;
}

void PlatformRenderer::detach() {
    if (!impl_) return;
    Impl& d = *impl_;
    d.running = false;
    if (d.hwnd) {
        KillTimer(d.hwnd, 1);
        SetWindowLongPtrW(d.hwnd, GWLP_USERDATA, 0);
    }
    d.view.reset();
    if (d.imgui_dx11_ready) {
        ImGui_ImplDX11_Shutdown();
        d.imgui_dx11_ready = false;
    }
    if (d.imgui_win32_ready) {
        ImGui_ImplWin32_Shutdown();
        d.imgui_win32_ready = false;
    }
    if (d.context_ready) {
        d.context_ready = false;
        ImGui::DestroyContext();
    }
    d.release_device();
    if (d.hwnd) {
        DestroyWindow(d.hwnd);
        d.hwnd = nullptr;
    }
    d.parent = nullptr;
}

void PlatformRenderer::resize(int width, int height) {
    if (!impl_) return;
    impl_->resize(width, height);
    if (impl_->hwnd) {
        RECT rc{};
        if (GetClientRect(impl_->parent, &rc)) {
            MoveWindow(impl_->hwnd, 0, 0, std::max(1, width), std::max(1, height), TRUE);
        }
    }
}

void PlatformRenderer::setScale(float scale) {
    if (!impl_ || !(scale > 0.1f)) return;
    impl_->scale = scale;
    if (impl_->context_ready) applyTheme(scale);
}

bool PlatformRenderer::attached() const { return impl_ && impl_->hwnd != nullptr; }

void* PlatformRenderer::nativeWindowHandle() const { return impl_ ? impl_->hwnd : nullptr; }

} // namespace cratesift::ui

#endif
