#include "core/common/settings.hpp"

#include "core/common/paths.hpp"

#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace cratesift {

namespace fs = std::filesystem;

namespace {

std::string jsonEscape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        if (c == '\\' || c == '"') {
            out.push_back('\\');
            out.push_back(c);
        } else if (c == '\n') {
            out += "\\n";
        } else if (c != '\r') {
            out.push_back(c);
        }
    }
    return out;
}

bool findJsonValue(const std::string& text, const std::string& key, std::string& raw) {
    const std::string quoted = "\"" + key + "\"";
    size_t pos = text.find(quoted);
    if (pos == std::string::npos) return false;
    pos = text.find(':', pos + quoted.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) ++pos;
    if (pos >= text.size()) return false;
    if (text[pos] == '"') {
        ++pos;
        raw.clear();
        while (pos < text.size() && text[pos] != '"') {
            if (text[pos] == '\\' && pos + 1 < text.size()) {
                ++pos;
                if (text[pos] == 'n') raw.push_back('\n');
                else raw.push_back(text[pos]);
            } else {
                raw.push_back(text[pos]);
            }
            ++pos;
        }
        return pos < text.size();
    }
    const size_t end = text.find_first_of(",}\r\n", pos);
    raw = text.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    return true;
}

int readInt(const std::string& text, const std::string& key, int fallback) {
    std::string raw;
    if (!findJsonValue(text, key, raw)) return fallback;
    char* end = nullptr;
    long v = std::strtol(raw.c_str(), &end, 10);
    if (!end || end == raw.c_str()) return fallback;
    return static_cast<int>(v);
}

float readFloat(const std::string& text, const std::string& key, float fallback) {
    std::string raw;
    if (!findJsonValue(text, key, raw)) return fallback;
    char* end = nullptr;
    double v = std::strtod(raw.c_str(), &end);
    if (!end || end == raw.c_str()) return fallback;
    return static_cast<float>(v);
}

std::string readString(const std::string& text, const std::string& key, const std::string& fallback) {
    std::string raw;
    if (!findJsonValue(text, key, raw)) return fallback;
    return raw;
}

} // namespace

fs::path settingsFilePath() { return appDataDir() / "settings.json"; }

AppSettings loadAppSettings() {
    AppSettings settings;
    const std::string text = readTextFile(settingsFilePath());
    if (text.empty()) return settings;
    settings.preview_cache_mb = std::clamp(readInt(text, "preview_cache_mb", settings.preview_cache_mb), 8, 2048);
    settings.render_cache_mb = std::clamp(readInt(text, "render_cache_mb", settings.render_cache_mb), 32, 65536);
    settings.max_workers = std::clamp(readInt(text, "max_workers", settings.max_workers), 0, 32);
    settings.ui_scale = std::clamp(readFloat(text, "ui_scale", settings.ui_scale), 0.5f, 3.0f);
    settings.onnx_model_path = readString(text, "onnx_model_path", "");
    settings.onnx_runtime_path = readString(text, "onnx_runtime_path", "");
    return settings;
}

bool saveAppSettings(const AppSettings& s) {
    std::ostringstream out;
    out << "{\n"
        << "  \"preview_cache_mb\": " << s.preview_cache_mb << ",\n"
        << "  \"render_cache_mb\": " << s.render_cache_mb << ",\n"
        << "  \"max_workers\": " << s.max_workers << ",\n"
        << "  \"ui_scale\": " << s.ui_scale << ",\n"
        << "  \"onnx_model_path\": \"" << jsonEscape(s.onnx_model_path) << "\",\n"
        << "  \"onnx_runtime_path\": \"" << jsonEscape(s.onnx_runtime_path) << "\"\n"
        << "}\n";
    return writeTextFile(settingsFilePath(), out.str());
}

} // namespace cratesift
