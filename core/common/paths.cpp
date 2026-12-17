#include "core/common/paths.hpp"

#include <xxhash.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace cratesift {

namespace fs = std::filesystem;

namespace {

std::string pathToUtf8Generic(const fs::path& path) {
#ifdef _WIN32
    const auto& native = path.native();
    if (native.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, native.c_str(), static_cast<int>(native.size()),
                                  nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, native.c_str(), static_cast<int>(native.size()),
                        out.data(), len, nullptr, nullptr);
    return out;
#else
    return path.generic_u8string().empty()
        ? std::string()
        : std::string(reinterpret_cast<const char*>(path.generic_u8string().data()),
                      path.generic_u8string().size());
#endif
}

fs::path utf8ToPathGeneric(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                  nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                        out.data(), len);
    return fs::path(out);
#else
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
#endif
}

} // namespace

std::string utf8FromPath(const fs::path& path) {
    return pathToUtf8Generic(path);
}

fs::path pathFromUtf8(const std::string& utf8) {
    return utf8ToPathGeneric(utf8);
}

fs::path appDataDir() {
#ifdef _WIN32
    wchar_t buffer[MAX_PATH] = {};
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    fs::path base;
    if (len > 0 && len < MAX_PATH) {
        base = fs::path(std::wstring(buffer, len));
    } else {
        len = GetEnvironmentVariableW(L"USERPROFILE", buffer, MAX_PATH);
        base = (len > 0 && len < MAX_PATH ? fs::path(std::wstring(buffer, len)) : fs::path(L".")) /
               L"AppData" / L"Local";
    }
    fs::path dir = base / L"SampleManager";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    fs::path dir = fs::path(home ? home : ".") / "Library" / "Application Support" / "SampleManager";
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    fs::path dir = xdg && *xdg ? fs::path(xdg) / "SampleManager"
                               : fs::path(home ? home : ".") / ".local" / "share" / "SampleManager";
#endif
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

fs::path cacheDir() {
#ifdef _WIN32
    fs::path dir = appDataDir() / "cache";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    fs::path dir = fs::path(home ? home : ".") / "Library" / "Caches" / "SampleManager";
#else
    const char* xdg = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    fs::path dir = xdg && *xdg ? fs::path(xdg) / "SampleManager"
                               : fs::path(home ? home : ".") / ".cache" / "SampleManager";
#endif
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

fs::path renderCacheDir() {
    fs::path dir = cacheDir() / "renders";
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

fs::path defaultDatabasePath() {
    return appDataDir() / "library.db";
}

fs::path defaultIndexDir() {
    return appDataDir() / "index";
}

std::string fileNameUtf8(const fs::path& path) {
    return utf8FromPath(path.filename());
}

std::string toLowerAscii(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool iequalsAscii(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

uint64_t hashBytes64(const void* data, size_t size) {
    return static_cast<uint64_t>(XXH3_64bits(data, size));
}

uint64_t hashString64(std::string_view text) {
    return static_cast<uint64_t>(XXH3_64bits(text.data(), text.size()));
}

uint64_t hashFileHead(const fs::path& path) {
    std::error_code ec;
    uint64_t size = fs::file_size(path, ec);
    if (ec) size = 0;
    std::array<uint8_t, 64 * 1024> buffer{};
    size_t read_bytes = 0;
    std::ifstream file(path, std::ios::binary);
    if (file) {
        file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
        read_bytes = static_cast<size_t>(file.gcount());
    }
    XXH3_state_t* state = XXH3_createState();
    if (!state) return 0;
    XXH3_64bits_reset(state);
    XXH3_64bits_update(state, buffer.data(), read_bytes);
    XXH3_64bits_update(state, &size, sizeof(size));
    uint64_t digest = static_cast<uint64_t>(XXH3_64bits_digest(state));
    XXH3_freeState(state);
    return digest;
}

uint64_t hashPreviewParams(const PreviewParams& p, double tempo_ratio, uint32_t sample_rate) {
    XXH3_state_t* state = XXH3_createState();
    if (!state) return 0;
    XXH3_64bits_reset(state);
    XXH3_64bits_update(state, &p.trim_start_frame, sizeof(p.trim_start_frame));
    XXH3_64bits_update(state, &p.trim_end_frame, sizeof(p.trim_end_frame));
    XXH3_64bits_update(state, &p.fade_in_frames, sizeof(p.fade_in_frames));
    XXH3_64bits_update(state, &p.fade_out_frames, sizeof(p.fade_out_frames));
    XXH3_64bits_update(state, &p.pitch_semitones, sizeof(p.pitch_semitones));
    XXH3_64bits_update(state, &p.gain_linear, sizeof(p.gain_linear));
    const uint8_t flags = static_cast<uint8_t>((p.loop_enabled ? 1 : 0) | (p.reverse_enabled ? 2 : 0) |
                                               (p.mono_enabled ? 4 : 0) | (p.stretch_clean_mode ? 8 : 0) |
                                               (p.key_sync ? 16 : 0));
    XXH3_64bits_update(state, &flags, sizeof(flags));
    XXH3_64bits_update(state, &p.project_key, sizeof(p.project_key));
    XXH3_64bits_update(state, &tempo_ratio, sizeof(tempo_ratio));
    XXH3_64bits_update(state, &sample_rate, sizeof(sample_rate));
    uint64_t digest = static_cast<uint64_t>(XXH3_64bits_digest(state));
    XXH3_freeState(state);
    return digest;
}

bool writeFileAtomic(const fs::path& path, const void* data, size_t size) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp";
#ifdef _WIN32
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t remaining = size;
    bool ok = true;
    while (remaining > 0) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1u << 20));
        DWORD written = 0;
        if (!WriteFile(h, p, chunk, &written, nullptr) || written == 0) {
            ok = false;
            break;
        }
        p += written;
        remaining -= written;
    }
    if (ok) ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
#else
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        out.flush();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
#endif
}

bool readFileBytes(const fs::path& path, std::vector<uint8_t>& out, size_t max_bytes) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) return false;
    std::streamsize size = file.tellg();
    if (size < 0) return false;
    size_t to_read = static_cast<size_t>(size);
    if (max_bytes > 0 && to_read > max_bytes) to_read = max_bytes;
    out.resize(to_read);
    file.seekg(0, std::ios::beg);
    if (to_read > 0) {
        file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(to_read));
        out.resize(static_cast<size_t>(file.gcount()));
    }
    return true;
}

bool writeTextFile(const fs::path& path, std::string_view text) {
    return writeFileAtomic(path, text.data(), text.size());
}

std::string readTextFile(const fs::path& path) {
    std::vector<uint8_t> bytes;
    if (!readFileBytes(path, bytes)) return {};
    return std::string(bytes.begin(), bytes.end());
}

std::vector<std::string> splitString(std::string_view text, char delimiter) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        size_t pos = text.find(delimiter, start);
        if (pos == std::string_view::npos) pos = text.size();
        parts.emplace_back(text.substr(start, pos - start));
        if (pos == text.size()) break;
        start = pos + 1;
    }
    return parts;
}

std::string trimAscii(std::string_view text) {
    size_t b = 0, e = text.size();
    while (b < e && (text[b] == ' ' || text[b] == '\t' || text[b] == '\r' || text[b] == '\n')) ++b;
    while (e > b && (text[e - 1] == ' ' || text[e - 1] == '\t' || text[e - 1] == '\r' || text[e - 1] == '\n')) --e;
    return std::string(text.substr(b, e - b));
}

void logInfo(const std::string& message) {
    std::fprintf(stderr, "[cratesift] %s\n", message.c_str());
}
void logWarn(const std::string& message) {
    std::fprintf(stderr, "[cratesift][warn] %s\n", message.c_str());
}
void logError(const std::string& message) {
    std::fprintf(stderr, "[cratesift][error] %s\n", message.c_str());
}

} // namespace cratesift
