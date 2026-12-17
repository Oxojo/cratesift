#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace cratesift {

inline constexpr int kKeyCount = 12;

inline const char* keyName(int key_index) {
    static constexpr const char* kNames[12] = {"C", "C#", "D", "D#", "E", "F",
                                               "F#", "G", "G#", "A", "A#", "B"};
    if (key_index < 0 || key_index >= 12) return "?";
    return kNames[key_index];
}

inline const char* scaleName(int scale_mode) {
    switch (scale_mode) {
        case 1: return "maj";
        case 2: return "min";
        default: return "";
    }
}

inline std::string keyFullName(int key_index, int scale_mode) {
    if (key_index < 0 || key_index >= 12) return "?";
    std::string out = keyName(key_index);
    if (scale_mode == 1) out += "maj";
    else if (scale_mode == 2) out += "min";
    return out;
}

struct ParsedKey {
    int key_index = -1; // 0..11
    int scale_mode = 0; // 0 unknown, 1 major, 2 minor
};

// Parses tokens such as C, C#m, Dbm, Fm, Amaj, C#min, Aminor, F minor.
inline std::optional<ParsedKey> parseKeyToken(std::string_view token) {
    if (token.size() < 1 || token.size() > 10) return std::nullopt;
    char root = token[0];
    int base = -1;
    switch (root) {
        case 'c': case 'C': base = 0; break;
        case 'd': case 'D': base = 2; break;
        case 'e': case 'E': base = 4; break;
        case 'f': case 'F': base = 5; break;
        case 'g': case 'G': base = 7; break;
        case 'a': case 'A': base = 9; break;
        case 'b': case 'B': base = 11; break;
        default: return std::nullopt;
    }
    size_t pos = 1;
    int accidental = 0;
    if (pos < token.size() && (token[pos] == '#' || token[pos] == 's')) {
        accidental = 1;
        ++pos;
    } else if (pos < token.size() && token[pos] == 'b' && token.size() > 2) {
        accidental = -1;
        ++pos;
    }
    // Reject plain words that merely begin with a note letter ("bar", "open", ...).
    if (pos >= token.size()) {
        // Single note letter is interpreted as a key only if it was upper-case or
        // came from structured key: query; this parser is also used by filenames
        // where a single letter token is a weak signal, so allow it here.
        ParsedKey k;
        k.key_index = (base + 12) % 12;
        return k;
    }
    std::string suffix;
    suffix.reserve(token.size() - pos);
    for (size_t i = pos; i < token.size(); ++i) {
        char c = token[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        suffix.push_back(c);
    }
    ParsedKey k;
    k.key_index = ((base + accidental) % 12 + 12) % 12;
    if (suffix == "m" || suffix == "min" || suffix == "minor" || suffix == "mi") {
        k.scale_mode = 2;
    } else if (suffix == "maj" || suffix == "major" || suffix == "ma") {
        k.scale_mode = 1;
    } else {
        return std::nullopt;
    }
    return k;
}

// Shortest pitch-class distance in [-6, +5] to move `from_key` to `to_key`.
inline int shortestKeyDelta(int from_key, int to_key) {
    if (from_key < 0 || to_key < 0) return 0;
    int d = (to_key - from_key) % 12;
    if (d > 6) d -= 12;
    if (d <= -6) d += 12;
    return d;
}

} // namespace cratesift
