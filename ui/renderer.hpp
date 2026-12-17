#pragma once

#include <memory>

namespace cratesift::ui {

class AppController;

// Native ImGui renderer host: Win32 + DirectX 11 on Windows, MTKView + Metal on macOS.
class PlatformRenderer {
public:
    PlatformRenderer(AppController* controller, float scale);
    ~PlatformRenderer();
    PlatformRenderer(const PlatformRenderer&) = delete;
    PlatformRenderer& operator=(const PlatformRenderer&) = delete;

    bool attach(void* parent_handle, int width, int height);
    void detach();
    void resize(int width, int height);
    void setScale(float scale);
    bool attached() const;
    void* nativeWindowHandle() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace cratesift::ui
