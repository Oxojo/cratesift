#include "ui/renderer.hpp"

#ifndef _WIN32
#ifndef __APPLE__

namespace cratesift::ui {

struct PlatformRenderer::Impl {
    AppController* controller = nullptr;
    float scale = 1.0f;
};

PlatformRenderer::PlatformRenderer(AppController* controller, float scale)
    : impl_(std::make_unique<Impl>()) {
    impl_->controller = controller;
    impl_->scale = scale;
}
PlatformRenderer::~PlatformRenderer() = default;
bool PlatformRenderer::attach(void*, int, int) { return false; }
void PlatformRenderer::detach() {}
void PlatformRenderer::resize(int, int) {}
void PlatformRenderer::setScale(float scale) { if (impl_) impl_->scale = scale; }
bool PlatformRenderer::attached() const { return false; }
void* PlatformRenderer::nativeWindowHandle() const { return nullptr; }

} // namespace cratesift::ui

#endif
#endif
