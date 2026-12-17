#pragma once

#include <filesystem>
#include <string>

namespace cratesift {

// Global settings persisted as JSON in the app data directory (shared by all projects/instances).
struct AppSettings {
    int preview_cache_mb = 64;
    int render_cache_mb = 1024;
    int max_workers = 0; // 0 = auto (50% of physical cores, max 6)
    float ui_scale = 1.0f;
    std::string onnx_model_path;
    std::string onnx_runtime_path;
};

std::filesystem::path settingsFilePath();
AppSettings loadAppSettings();
bool saveAppSettings(const AppSettings& settings);

} // namespace cratesift
