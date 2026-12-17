#pragma once

#include "core/common/types.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace cratesift {

std::filesystem::path appDataDir();
std::filesystem::path cacheDir();
std::filesystem::path renderCacheDir();
std::filesystem::path defaultDatabasePath();
std::filesystem::path defaultIndexDir();

std::string utf8FromPath(const std::filesystem::path& path);
std::filesystem::path pathFromUtf8(const std::string& utf8);
std::string fileNameUtf8(const std::filesystem::path& path);
std::string toLowerAscii(std::string_view text);
bool iequalsAscii(std::string_view a, std::string_view b);

// XXH3_64bits of the first 64 KiB plus the file size.
uint64_t hashFileHead(const std::filesystem::path& path);
uint64_t hashBytes64(const void* data, size_t size);
uint64_t hashString64(std::string_view text);
uint64_t hashPreviewParams(const PreviewParams& params, double tempo_ratio, uint32_t sample_rate);

bool writeFileAtomic(const std::filesystem::path& path, const void* data, size_t size);
bool readFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& out, size_t max_bytes = 0);
bool writeTextFile(const std::filesystem::path& path, std::string_view text);
std::string readTextFile(const std::filesystem::path& path);

std::vector<std::string> splitString(std::string_view text, char delimiter);
std::string trimAscii(std::string_view text);

// Simple logging helpers (stderr / debugger). Never called from the audio thread.
void logInfo(const std::string& message);
void logWarn(const std::string& message);
void logError(const std::string& message);

} // namespace cratesift
