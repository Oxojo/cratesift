#include "plugin_vst3/plug_view.hpp"

#include "plugin_vst3/controller.hpp"
#include "ui/renderer.hpp"

#include "pluginterfaces/gui/iplugview.h"

#include <algorithm>
#include <cstring>

namespace cratesift::vst {

using namespace Steinberg;

struct RendererHolder {
    std::unique_ptr<ui::PlatformRenderer> renderer;
};

namespace {
constexpr int kMinLogicalWidth = 900;
constexpr int kMinLogicalHeight = 560;
constexpr int kDefaultLogicalWidth = 1200;
constexpr int kDefaultLogicalHeight = 780;
} // namespace

PlugView::PlugView(CratesiftController* controller) : controller_(controller) {
    if (controller_) controller_->addRef();
    float w = static_cast<float>(kDefaultLogicalWidth);
    float h = static_cast<float>(kDefaultLogicalHeight);
    if (controller_) {
        const auto& session = controller_->session();
        w = std::clamp(session.window_width, static_cast<float>(kMinLogicalWidth), 3000.0f);
        h = std::clamp(session.window_height, static_cast<float>(kMinLogicalHeight), 2000.0f);
    }
    rect_.left = 0;
    rect_.top = 0;
    rect_.right = static_cast<int32>(w);
    rect_.bottom = static_cast<int32>(h);
}

PlugView::~PlugView() {
    removed();
    if (controller_) {
        controller_->release();
        controller_ = nullptr;
    }
}

tresult PLUGIN_API PlugView::isPlatformTypeSupported(FIDString type) {
    if (!type) return kResultFalse;
#ifdef _WIN32
    if (std::strcmp(type, kPlatformTypeHWND) == 0) return kResultTrue;
#elif defined(__APPLE__)
    if (std::strcmp(type, kPlatformTypeNSView) == 0) return kResultTrue;
#endif
    return kResultFalse;
}

tresult PLUGIN_API PlugView::attached(void* parent, FIDString type) {
    if (!controller_ || !parent) return kResultFalse;
    if (isPlatformTypeSupported(type) != kResultTrue) return kResultFalse;
    removed();
    // Start indexing/lazy scanning only when the editor is actually opened.
    controller_->ensureEngineStarted();
    renderer_ = std::make_unique<RendererHolder>();
    renderer_->renderer = std::make_unique<ui::PlatformRenderer>(
        static_cast<ui::AppController*>(controller_), scale_);
    const int width = std::max(1, rect_.right - rect_.left);
    const int height = std::max(1, rect_.bottom - rect_.top);
    if (!renderer_->renderer->attach(parent, width, height)) {
        renderer_.reset();
        return kResultFalse;
    }
    attached_ = true;
    return kResultOk;
}

tresult PLUGIN_API PlugView::removed() {
    if (renderer_) {
        if (renderer_->renderer) renderer_->renderer->detach();
        renderer_.reset();
    }
    attached_ = false;
    return kResultOk;
}

tresult PLUGIN_API PlugView::onWheel(float) { return kResultFalse; }

tresult PLUGIN_API PlugView::onKeyDown(char16, int16, int16) { return kResultFalse; }

tresult PLUGIN_API PlugView::onKeyUp(char16, int16, int16) { return kResultFalse; }

tresult PLUGIN_API PlugView::getSize(ViewRect* size) {
    if (!size) return kResultFalse;
    *size = rect_;
    return kResultOk;
}

tresult PLUGIN_API PlugView::onSize(ViewRect* newSize) {
    if (!newSize) return kResultFalse;
    const int w = std::max(1, newSize->right - newSize->left);
    const int h = std::max(1, newSize->bottom - newSize->top);
    rect_ = *newSize;
    rect_.left = rect_.top = 0;
    rect_.right = w;
    rect_.bottom = h;
    if (controller_) {
        const float inv_scale = scale_ > 0.0f ? 1.0f / scale_ : 1.0f;
        controller_->session().window_width = static_cast<float>(w) * inv_scale;
        controller_->session().window_height = static_cast<float>(h) * inv_scale;
    }
    if (renderer_ && renderer_->renderer) renderer_->renderer->resize(w, h);
    return kResultOk;
}

tresult PLUGIN_API PlugView::onFocus(TBool) { return kResultFalse; }

tresult PLUGIN_API PlugView::setFrame(IPlugFrame* frame) {
    frame_ = frame;
    return kResultOk;
}

tresult PLUGIN_API PlugView::canResize() { return kResultTrue; }

tresult PLUGIN_API PlugView::checkSizeConstraint(ViewRect* rect) {
    if (!rect) return kResultFalse;
    const int min_w = static_cast<int>(kMinLogicalWidth * scale_);
    const int min_h = static_cast<int>(kMinLogicalHeight * scale_);
    const int w = std::max(min_w, rect->right - rect->left);
    const int h = std::max(min_h, rect->bottom - rect->top);
    rect->left = rect->top = 0;
    rect->right = w;
    rect->bottom = h;
    return kResultTrue;
}

tresult PLUGIN_API PlugView::setContentScaleFactor(ScaleFactor factor) {
    if (!(factor > 0.1f && factor <= 4.0f)) return kResultFalse;
    const float old_scale = scale_ > 0.0f ? scale_ : 1.0f;
    // session.window_width/height are logical DIP values updated by onSize().
    const float logical_w = controller_ && controller_->session().window_width > 0.0f
                                ? controller_->session().window_width
                                : static_cast<float>(rect_.right - rect_.left) / old_scale;
    const float logical_h = controller_ && controller_->session().window_height > 0.0f
                                ? controller_->session().window_height
                                : static_cast<float>(rect_.bottom - rect_.top) / old_scale;
    scale_ = factor;
    const int new_w = std::max(kMinLogicalWidth, static_cast<int>(logical_w * factor + 0.5f));
    const int new_h = std::max(kMinLogicalHeight, static_cast<int>(logical_h * factor + 0.5f));
    if (renderer_ && renderer_->renderer) renderer_->renderer->setScale(scale_);
    if (frame_) {
        ViewRect new_rect{0, 0, new_w, new_h};
        frame_->resizeView(this, &new_rect);
    } else {
        rect_ = ViewRect{0, 0, new_w, new_h};
    }
    return kResultTrue;
}

} // namespace cratesift::vst
