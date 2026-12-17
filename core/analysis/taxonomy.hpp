#pragma once

#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cratesift {

inline constexpr uint16_t makeCategoryId(uint8_t major, uint8_t minor) {
    return static_cast<uint16_t>((static_cast<uint16_t>(major) << 10) | minor);
}
inline constexpr uint8_t categoryMajor(uint16_t id) { return static_cast<uint8_t>(id >> 10); }
inline constexpr uint8_t categoryMinor(uint16_t id) { return static_cast<uint8_t>(id & 0x3FF); }

enum class MajorCategory : uint8_t {
    Unknown = 0,
    Drums = 1,
    Bass = 2,
    SynthKeys = 3,
    Instrument = 4,
    Vocal = 5,
    Fx = 6,
};

struct MinorCategoryDef {
    uint8_t minor;
    const char* name;
};

struct MajorCategoryDef {
    uint8_t major;
    const char* name;
    const MinorCategoryDef* minors;
    size_t minor_count;
};

inline const MajorCategoryDef* majorCategoryTable(size_t& count) {
    static constexpr MinorCategoryDef kDrums[] = {
        {1, "Kick"}, {2, "Snare"}, {3, "Clap"}, {4, "HiHat Closed"}, {5, "HiHat Open"},
        {6, "Cymbal / Crash / Ride"}, {7, "Tom"}, {8, "Rim / Sidestick"}, {9, "Percussion"},
        {10, "Drum Loop"},
    };
    static constexpr MinorCategoryDef kBass[] = {
        {1, "Sub / 808"}, {2, "Synth Bass"}, {3, "Acoustic / Electric Bass"},
    };
    static constexpr MinorCategoryDef kSynth[] = {
        {1, "Lead"}, {2, "Pad / Atmos"}, {3, "Pluck"}, {4, "Chord / Stab"},
        {5, "Piano / Keys"}, {6, "Arp"},
    };
    static constexpr MinorCategoryDef kInst[] = {
        {1, "Guitar"}, {2, "Strings"}, {3, "Brass / Woodwind"}, {4, "Mallet"},
    };
    static constexpr MinorCategoryDef kVocal[] = {
        {1, "Vocal One-Shot / Chop"}, {2, "Vocal Phrase / Loop"},
    };
    static constexpr MinorCategoryDef kFx[] = {
        {1, "Riser / Uplifter"}, {2, "Downlifter / Fall"}, {3, "Impact / Sub Drop"},
        {4, "Transition / Sweep"}, {5, "Foley / Texture"},
    };
    static const MajorCategoryDef kTable[] = {
        {1, "Drums", kDrums, std::size(kDrums)},
        {2, "Bass", kBass, std::size(kBass)},
        {3, "Synth / Keys", kSynth, std::size(kSynth)},
        {4, "Instrument", kInst, std::size(kInst)},
        {5, "Vocal", kVocal, std::size(kVocal)},
        {6, "FX / Foley", kFx, std::size(kFx)},
    };
    count = std::size(kTable);
    return kTable;
}

inline const char* majorCategoryName(uint16_t category_id) {
    uint8_t major = categoryMajor(category_id);
    if (major == 0) return "Uncategorized";
    size_t count = 0;
    const MajorCategoryDef* table = majorCategoryTable(count);
    for (size_t i = 0; i < count; ++i) {
        if (table[i].major == major) return table[i].name;
    }
    return "Uncategorized";
}

inline const char* minorCategoryName(uint16_t category_id) {
    uint8_t major = categoryMajor(category_id);
    uint8_t minor = categoryMinor(category_id);
    if (major == 0) return "Uncategorized";
    size_t count = 0;
    const MajorCategoryDef* table = majorCategoryTable(count);
    for (size_t i = 0; i < count; ++i) {
        if (table[i].major != major) continue;
        for (size_t j = 0; j < table[i].minor_count; ++j) {
            if (table[i].minors[j].minor == minor) return table[i].minors[j].name;
        }
    }
    return "Uncategorized";
}

inline std::string categoryFullName(uint16_t category_id) {
    if (category_id == 0) return "Uncategorized";
    std::string out = minorCategoryName(category_id);
    const char* maj = majorCategoryName(category_id);
    if (out.empty() || out == "Uncategorized") return maj;
    return out;
}

// Resolves UI/search category strings such as "drums/kick", "kick", "1/1", "fx".
inline std::optional<uint16_t> resolveCategory(std::string_view text) {
    std::string lower;
    lower.reserve(text.size());
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        lower.push_back(c);
    }
    if (lower.empty()) return std::nullopt;
    size_t count = 0;
    const MajorCategoryDef* table = majorCategoryTable(count);
    for (size_t i = 0; i < count; ++i) {
        const auto& major = table[i];
        for (size_t j = 0; j < major.minor_count; ++j) {
            std::string minor_lower = major.minors[j].name;
            for (char& c : minor_lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            std::string slash = std::string(major.name);
            for (char& c : slash) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            slash += "/" + minor_lower;
            if (lower == minor_lower || lower == slash) {
                return makeCategoryId(major.major, major.minors[j].minor);
            }
            // allow "hihat" to match "hihat closed"
            if (minor_lower.find(lower) == 0 && lower.size() >= 3) {
                return makeCategoryId(major.major, major.minors[j].minor);
            }
        }
        std::string major_lower = major.name;
        for (char& c : major_lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (lower == major_lower) return makeCategoryId(major.major, 0);
    }
    return std::nullopt;
}

} // namespace cratesift
