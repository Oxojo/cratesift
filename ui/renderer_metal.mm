#include "ui/renderer.hpp"

#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include "imgui.h"
#include "imgui_impl_metal.h"
#include "imgui_impl_osx.h"
#include "ui/app_view.hpp"
#include "ui/theme.hpp"

#include <algorithm>
#include <memory>

namespace cratesift::ui {

} // namespace cratesift::ui

@interface CratesiftMTKDelegate : NSObject <MTKViewDelegate>
@property(nonatomic, assign) cratesift::ui::AppController* controller;
@property(nonatomic, assign) float uiScale;
@property(nonatomic, assign) BOOL imguiReady;
@end

@implementation CratesiftMTKDelegate {
    std::unique_ptr<cratesift::ui::AppView> _view;
}

- (void)drawInMTKView:(nonnull MTKView*)view {
    if (!self.imguiReady) return;
    @autoreleasepool {
        ImGui_ImplMetal_NewFrame(view.currentRenderPassDescriptor);
        ImGui_ImplOSX_NewFrame(view);
        ImGui::NewFrame();
        ImGuiIO& io = ImGui::GetIO();
        if (!_view) _view = std::make_unique<cratesift::ui::AppView>(self.controller);
        _view->draw(io.DisplaySize.x, io.DisplaySize.y, (__bridge void*)view);

        ImGui::Render();
        id<MTLCommandQueue> queue = view.device.newCommandQueue;
        id<MTLCommandBuffer> commandBuffer = [queue commandBuffer];
        MTLRenderPassDescriptor* descriptor = view.currentRenderPassDescriptor;
        if (descriptor && view.currentDrawable) {
            id<MTLRenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:descriptor];
            ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), commandBuffer, encoder);
            [encoder endEncoding];
            [commandBuffer presentDrawable:view.currentDrawable];
        }
        [commandBuffer commit];
    }
}

- (void)mtkView:(nonnull MTKView*)view drawableSizeWillChange:(CGSize)size {
    (void)view;
    (void)size;
}

@end

namespace cratesift::ui {

struct PlatformRenderer::Impl {
    AppController* controller = nullptr;
    float scale = 1.0f;
    __strong MTKView* mtk_view = nil;
    __strong CratesiftMTKDelegate* delegate = nil;
    __strong NSView* parent = nil;
    bool imgui_ready = false;
    bool context_ready = false;

    void cleanup() {
        if (delegate) {
            delegate.imguiReady = NO;
            if (mtk_view) {
                mtk_view.delegate = nil;
                [mtk_view removeFromSuperview];
                mtk_view = nil;
            }
            delegate = nil;
        }
        if (imgui_ready) {
            ImGui_ImplMetal_Shutdown();
            ImGui_ImplOSX_Shutdown();
            imgui_ready = false;
        }
        if (context_ready) {
            ImGui::DestroyContext();
            context_ready = false;
        }
    }
};

PlatformRenderer::PlatformRenderer(AppController* controller, float scale)
    : impl_(std::make_unique<Impl>()) {
    impl_->controller = controller;
    impl_->scale = scale > 0.1f ? scale : 1.0f;
}

PlatformRenderer::~PlatformRenderer() { detach(); }

bool PlatformRenderer::attach(void* parent_handle, int width, int height) {
    if (!impl_ || !parent_handle) return false;
    Impl& d = *impl_;
    if (d.mtk_view) return true;
    NSView* parent = (__bridge NSView*)parent_handle;
    d.parent = parent;
    NSRect frame = NSMakeRect(0, 0, std::max(1, width), std::max(1, height));

    MTKView* view = [[MTKView alloc] initWithFrame:frame device:MTLCreateSystemDefaultDevice()];
    if (!view || !view.device) return false;
    view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    view.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
    view.depthStencilPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
    view.clearColor = MTLClearColorMake(0.055, 0.065, 0.085, 1.0);
    view.preferredFramesPerSecond = 60;
    view.enableSetNeedsDisplay = NO;
    view.paused = NO;
    d.mtk_view = view;

    CratesiftMTKDelegate* delegate = [[CratesiftMTKDelegate alloc] init];
    delegate.controller = d.controller;
    delegate.uiScale = d.scale;
    d.delegate = delegate;
    view.delegate = delegate;
    [parent addSubview:view];

    ImGui::CreateContext();
    d.context_ready = true;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    applyFonts(d.scale);
    applyTheme(d.scale);
    ImGui_ImplMetal_Init(view.device);
    ImGui_ImplOSX_Init(view);
    delegate.imguiReady = YES;
    return true;
}

void PlatformRenderer::detach() {
    if (!impl_) return;
    impl_->cleanup();
}

void PlatformRenderer::resize(int width, int height) {
    if (!impl_ || !impl_->mtk_view) return;
    [impl_->mtk_view setFrameSize:NSMakeSize(std::max(1, width), std::max(1, height))];
}

void PlatformRenderer::setScale(float scale) {
    if (!impl_ || !(scale > 0.1f)) return;
    impl_->scale = scale;
    if (impl_->delegate) impl_->delegate.uiScale = scale;
    if (impl_->context_ready) applyTheme(scale);
}

bool PlatformRenderer::attached() const { return impl_ && impl_->mtk_view != nil; }

void* PlatformRenderer::nativeWindowHandle() const {
    return impl_ && impl_->mtk_view ? (__bridge void*)impl_->mtk_view : nullptr;
}

} // namespace cratesift::ui

#endif
