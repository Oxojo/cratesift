#include "core/index/search_engine.hpp"

#include "core/index/text_bloom.hpp"
#include "core/analysis/taxonomy.hpp"
#include "core/common/music.hpp"
#include "core/common/paths.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace cratesift {

namespace {

enum class CondKind : uint8_t {
    NumericType,
    NumericFav,
    NumericBpm,
    NumericKey,
    NumericCategory,
    NumericDuration,
    NumericStage,
    NumericOverride,
    NumericTagBit,
    NumericFolder,
    Text,
};

struct Condition {
    CondKind kind = CondKind::Text;
    bool negate = false;
    // numeric payload
    uint32_t value = 0;
    uint32_t value2 = 0;
    uint32_t min_u = 0;
    uint32_t max_u = 0xFFFFFFFFu;
    int key_index = -1;
    int scale_mode = 0;
    uint16_t category_id = 0;
    uint64_t bit_mask = 0;
    // text payload
    std::string text;
    uint64_t text_bloom_mask = 0;
};

bool parseBoolValue(std::string_view s, bool& out) {
    std::string v = toLowerAscii(s);
    if (v == "1" || v == "true" || v == "yes" || v == "on") {
        out = true;
        return true;
    }
    if (v == "0" || v == "false" || v == "no" || v == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parseFloatStrict(std::string_view s, double& out) {
    if (s.empty()) return false;
    std::string tmp(s);
    char* end = nullptr;
    out = std::strtod(tmp.c_str(), &end);
    return end && end != tmp.c_str() && *end == '\0';
}

bool parseUIntStrict(std::string_view s, long long& out) {
    if (s.empty()) return false;
    std::string tmp(s);
    char* end = nullptr;
    out = std::strtoll(tmp.c_str(), &end, 10);
    return end && end != tmp.c_str() && *end == '\0';
}

bool parseRange(std::string_view rhs, double& min_v, double& max_v) {
    // Accept "120-130", "120..130", ">=120", "<=130", single value "120".
    std::string s = trimAscii(rhs);
    if (s.rfind(">=", 0) == 0) {
        double v;
        if (!parseFloatStrict(s.substr(2), v)) return false;
        min_v = v; max_v = 1e12; return true;
    }
    if (s.rfind("<=", 0) == 0) {
        double v;
        if (!parseFloatStrict(s.substr(2), v)) return false;
        min_v = 0; max_v = v; return true;
    }
    size_t sep = s.find("..");
    if (sep != std::string::npos) {
        double a, b;
        if (!parseFloatStrict(s.substr(0, sep), a) || !parseFloatStrict(s.substr(sep + 2), b)) return false;
        min_v = std::min(a, b); max_v = std::max(a, b); return true;
    }
    // Avoid splitting a leading minus sign.
    sep = s.find('-', 1);
    if (sep != std::string::npos) {
        double a, b;
        if (!parseFloatStrict(s.substr(0, sep), a) || !parseFloatStrict(s.substr(sep + 1), b)) return false;
        min_v = std::min(a, b); max_v = std::max(a, b); return true;
    }
    double v;
    if (!parseFloatStrict(s, v)) return false;
    min_v = max_v = v;
    return true;
}

std::vector<Condition> parseQuery(std::string_view query) {
    std::vector<Condition> conds;
    size_t pos = 0;
    while (pos < query.size()) {
        while (pos < query.size() && (query[pos] == ' ' || query[pos] == '\t' || query[pos] == '\r' || query[pos] == '\n')) ++pos;
        if (pos >= query.size()) break;
        size_t start = pos;
        if (query[pos] == '"') {
            ++pos;
            start = pos;
            while (pos < query.size() && query[pos] != '"') ++pos;
            std::string term(query.substr(start, pos - start));
            if (pos < query.size()) ++pos;
            if (!term.empty()) {
                Condition c;
                c.kind = CondKind::Text;
                c.text = toLowerAscii(term);
                conds.push_back(std::move(c));
            }
            continue;
        }
        while (pos < query.size() && query[pos] != ' ' && query[pos] != '\t' && query[pos] != '\r' && query[pos] != '\n') ++pos;
        std::string token(query.substr(start, pos - start));
        if (token.empty()) continue;
        Condition c;
        if (token[0] == '-' && token.size() > 1) {
            c.negate = true;
            token.erase(token.begin());
        }
        size_t colon = token.find(':');
        bool structured = false;
        if (colon != std::string::npos && colon > 0) {
            std::string key = toLowerAscii(std::string_view(token).substr(0, colon));
            std::string_view value = std::string_view(token).substr(colon + 1);
            if (key == "bpm") {
                double a, b;
                if (parseRange(value, a, b)) {
                    c.kind = CondKind::NumericBpm;
                    long long amin = static_cast<long long>(std::llround(a * 10.0));
                    long long bmax = static_cast<long long>(std::llround(b * 10.0));
                    c.min_u = static_cast<uint32_t>(std::max(0LL, amin));
                    c.max_u = static_cast<uint32_t>(std::min(65535LL, bmax));
                    structured = true;
                }
            } else if (key == "key") {
                if (auto parsed = parseKeyToken(value)) {
                    c.kind = CondKind::NumericKey;
                    c.key_index = parsed->key_index;
                    c.scale_mode = parsed->scale_mode;
                    structured = true;
                }
            } else if (key == "type") {
                std::string v = toLowerAscii(value);
                if (v == "oneshot" || v == "one-shot" || v == "one_shot" || v == "os") {
                    c.kind = CondKind::NumericType; c.value = 1; structured = true;
                } else if (v == "loop" || v == "lp") {
                    c.kind = CondKind::NumericType; c.value = 2; structured = true;
                } else if (v == "unknown" || v == "0") {
                    c.kind = CondKind::NumericType; c.value = 0; structured = true;
                }
            } else if (key == "fav" || key == "favorite") {
                bool b;
                if (parseBoolValue(value, b)) {
                    c.kind = CondKind::NumericFav; c.value = b ? 1 : 0; structured = true;
                }
            } else if (key == "cat" || key == "category") {
                if (auto cat = resolveCategory(value)) {
                    c.kind = CondKind::NumericCategory;
                    c.category_id = *cat;
                    structured = true;
                }
            } else if (key == "catid") {
                long long v;
                if (parseUIntStrict(value, v) && v >= 0 && v <= 65535) {
                    c.kind = CondKind::NumericCategory;
                    c.category_id = static_cast<uint16_t>(v);
                    structured = true;
                }
            } else if (key == "folder") {
                long long v;
                if (parseUIntStrict(value, v) && v >= 0) {
                    c.kind = CondKind::NumericFolder;
                    c.value = static_cast<uint32_t>(v);
                    structured = true;
                }
            } else if (key == "dur") {
                double a, b;
                if (parseRange(value, a, b)) {
                    c.kind = CondKind::NumericDuration;
                    c.min_u = static_cast<uint32_t>(std::max(0.0, a));
                    c.max_u = static_cast<uint32_t>(std::min(1e9, b));
                    structured = true;
                }
            } else if (key == "stage") {
                long long v;
                if (parseUIntStrict(value, v)) {
                    c.kind = CondKind::NumericStage;
                    c.value = static_cast<uint32_t>(std::clamp<long long>(v, 0, 3));
                    structured = true;
                }
            } else if (key == "override") {
                bool b;
                if (parseBoolValue(value, b)) {
                    c.kind = CondKind::NumericOverride; c.value = b ? 1 : 0; structured = true;
                }
            } else if (key == "tagbit") {
                long long v;
                if (parseUIntStrict(value, v) && v >= 0 && v < 64) {
                    c.kind = CondKind::NumericTagBit;
                    c.bit_mask = 1ULL << v;
                    structured = true;
                }
            }
        }
        if (!structured) {
            c.kind = CondKind::Text;
            c.text = toLowerAscii(std::string_view(token));
            if (c.text.empty()) continue;
            c.text_bloom_mask = queryTextBloomMask(c.text);
        }
        conds.push_back(std::move(c));
    }
    return conds;
}

inline bool isNumeric(CondKind k) { return k != CondKind::Text; }

bool containsLowerFast(std::string_view lower_haystack, const char* needle, size_t needle_len) {
    if (needle_len == 0) return true;
    if (lower_haystack.size() < needle_len) return false;
    const char* base = lower_haystack.data();
    const size_t limit = lower_haystack.size() - needle_len;
    const char first = needle[0];
    size_t offset = 0;
    while (offset <= limit) {
        const void* hit = std::memchr(base + offset, first, limit - offset + 1);
        if (!hit) return false;
        const char* candidate = static_cast<const char*>(hit);
        if (needle_len == 1 || std::memcmp(candidate, needle, needle_len) == 0) return true;
        offset = static_cast<size_t>(candidate - base) + 1;
    }
    return false;
}

bool matchText(const MmapSnapshot& snap, uint32_t i, const std::string& needle) {
    const std::string_view name = snap.nameLower(i);
    if (containsLowerFast(name, needle.data(), needle.size())) return true;
    const std::string_view path = snap.pathLower(i);
    // If the path ends with "/<name>", the filename part has already been checked.
    if (path.size() > name.size() &&
        path.substr(path.size() - name.size()) == name) {
        const size_t prefix_len = path.size() - name.size() - 1;
        return containsLowerFast(path.substr(0, prefix_len), needle.data(), needle.size());
    }
    return containsLowerFast(path, needle.data(), needle.size());
}

bool matchNumeric(const MmapSnapshot& snap, uint32_t i, const Condition& c) {
    bool ok = false;
    switch (c.kind) {
        case CondKind::NumericType:
            ok = snap.sampleType(i) == c.value;
            break;
        case CondKind::NumericFav:
            ok = (snap.isFavorite(i) ? 1u : 0u) == c.value;
            break;
        case CondKind::NumericBpm: {
            uint16_t bpm_x10 = snap.bpmX10(i);
            ok = bpm_x10 != 0 && bpm_x10 >= c.min_u && bpm_x10 <= c.max_u;
            break;
        }
        case CondKind::NumericKey: {
            int key = snap.keyIndex(i);
            ok = key == c.key_index;
            if (ok && c.scale_mode != 0) ok = snap.scaleMode(i) == c.scale_mode;
            break;
        }
        case CondKind::NumericCategory: {
            uint16_t cid = snap.categoryId(i);
            uint8_t major = categoryMajor(c.category_id);
            uint8_t minor = categoryMinor(c.category_id);
            ok = categoryMajor(cid) == major && (minor == 0 || categoryMinor(cid) == minor);
            break;
        }
        case CondKind::NumericDuration: {
            uint32_t d = snap.durationMs(i);
            ok = d >= c.min_u && d <= c.max_u;
            break;
        }
        case CondKind::NumericStage:
            ok = snap.stage(i) == c.value;
            break;
        case CondKind::NumericOverride:
            ok = (snap.isUserOverride(i) ? 1u : 0u) == c.value;
            break;
        case CondKind::NumericTagBit:
            ok = (snap.tagBitset(i) & c.bit_mask) != 0;
            break;
        case CondKind::NumericFolder:
            ok = snap.folderId(i) == c.value;
            break;
        case CondKind::Text:
            break;
    }
    return c.negate ? !ok : ok;
}

bool matchTextCond(const MmapSnapshot& snap, uint32_t i, const Condition& c) {
    // Bloom prefilter: if any required bloom bit is missing, the substring
    // definitely cannot be present in either filename or path.
    if ((snap.textSignature(i) & c.text_bloom_mask) != c.text_bloom_mask) {
        return c.negate ? true : false;
    }
    bool found = matchText(snap, i, c.text);
    return c.negate ? !found : found;
}

} // namespace

void SearchEngine::execute(const MmapSnapshot& snapshot, std::string_view query,
                           std::vector<uint32_t>& out_indices) const {
    out_indices.clear();
    if (!snapshot.valid() || snapshot.sampleCount() == 0) return;
    std::vector<Condition> conds = parseQuery(query);
    if (conds.empty()) {
        out_indices.reserve(snapshot.sampleCount());
        for (uint32_t i = 0; i < snapshot.sampleCount(); ++i) out_indices.push_back(i);
        return;
    }
    // Evaluate cheap numeric/flag conditions first, then string searches.
    std::vector<const Condition*> numeric;
    std::vector<const Condition*> text;
    numeric.reserve(conds.size());
    text.reserve(conds.size());
    for (const auto& c : conds) {
        if (isNumeric(c.kind)) numeric.push_back(&c);
        else text.push_back(&c);
    }
    const uint32_t n = snapshot.sampleCount();
    for (uint32_t i = 0; i < n; ++i) {
        bool pass = true;
        for (const Condition* c : numeric) {
            if (!matchNumeric(snapshot, i, *c)) {
                pass = false;
                break;
            }
        }
        if (!pass) continue;
        for (const Condition* c : text) {
            if (!matchTextCond(snapshot, i, *c)) {
                pass = false;
                break;
            }
        }
        if (pass) out_indices.push_back(i);
    }
}

} // namespace cratesift
