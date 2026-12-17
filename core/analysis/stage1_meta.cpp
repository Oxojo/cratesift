#include "core/analysis/stage1_meta.hpp"

#include "core/analysis/taxonomy.hpp"
#include "core/common/music.hpp"
#include "core/common/paths.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <unordered_map>

namespace cratesift {

namespace fs = std::filesystem;

namespace {

struct LexiconEntry {
    const char* token;
    uint8_t major;
    uint8_t minor;
    float weight;
};

// Normalised instrument/type dictionary (tokens are lowercase ASCII).
constexpr LexiconEntry kLexicon[] = {
    // Drums
    {"kick", 1, 1, 3.0f}, {"kik", 1, 1, 3.0f}, {"kck", 1, 1, 2.5f}, {"bd", 1, 1, 2.5f},
    {"bassdrum", 1, 1, 3.0f}, {"bassdrum", 1, 1, 3.0f}, {"thump", 1, 1, 1.5f},
    {"snare", 1, 2, 3.0f}, {"snr", 1, 2, 3.0f}, {"sd", 1, 2, 2.0f}, {"snap", 1, 2, 1.0f},
    {"clap", 1, 3, 3.0f}, {"clp", 1, 3, 2.5f}, {"handclap", 1, 3, 2.5f},
    {"hat", 1, 4, 2.0f}, {"hh", 1, 4, 2.5f}, {"hihat", 1, 4, 3.0f}, {"chh", 1, 4, 3.0f},
    {"closedhat", 1, 4, 3.0f}, {"closedhh", 1, 4, 3.0f}, {"hatclosed", 1, 4, 3.0f},
    {"oh", 1, 5, 2.5f}, {"ohh", 1, 5, 3.0f}, {"openhat", 1, 5, 3.0f}, {"openhh", 1, 5, 3.0f},
    {"hatopen", 1, 5, 3.0f}, {"hihatopen", 1, 5, 3.0f},
    {"crash", 1, 6, 3.0f}, {"ride", 1, 6, 3.0f}, {"cym", 1, 6, 2.0f}, {"cymbal", 1, 6, 3.0f},
    {"splash", 1, 6, 2.0f}, {"china", 1, 6, 1.5f},
    {"tom", 1, 7, 3.0f}, {"toms", 1, 7, 3.0f}, {"floortom", 1, 7, 3.0f}, {"lowtom", 1, 7, 3.0f},
    {"hightom", 1, 7, 3.0f},
    {"rim", 1, 8, 2.5f}, {"sidestick", 1, 8, 3.0f}, {"cross", 1, 8, 1.0f}, {"crossstick", 1, 8, 3.0f},
    {"perc", 1, 9, 2.5f}, {"percussion", 1, 9, 3.0f}, {"shaker", 1, 9, 2.5f}, {"tambourine", 1, 9, 2.5f},
    {"conga", 1, 9, 2.5f}, {"bongo", 1, 9, 2.5f}, {"cowbell", 1, 9, 2.5f}, {"clave", 1, 9, 2.5f},
    {"woodblock", 1, 9, 2.5f}, {"triangle", 1, 9, 1.5f}, {"cabasa", 1, 9, 2.5f}, {"guiro", 1, 9, 2.5f},
    {"drumloop", 1, 10, 3.0f}, {"breakbeat", 1, 10, 2.5f}, {"break", 1, 10, 1.5f},
    // Bass
    {"sub", 2, 1, 2.5f}, {"808", 2, 1, 2.5f}, {"subbass", 2, 1, 3.0f}, {"sub808", 2, 1, 3.0f},
    {"synthbass", 2, 2, 3.0f}, {"synbass", 2, 2, 2.5f}, {"sbass", 2, 2, 2.0f},
    {"reese", 2, 2, 2.0f}, {"acidbass", 2, 2, 2.5f}, {"bass", 2, 2, 1.5f},
    {"ebass", 2, 3, 2.5f}, {"electricbass", 2, 3, 2.5f}, {"upright", 2, 3, 2.0f},
    {"contrabass", 2, 3, 2.5f}, {"doublebass", 2, 3, 2.5f},
    // Synth / Keys
    {"lead", 3, 1, 2.5f}, {"ld", 3, 1, 1.5f}, {"synthlead", 3, 1, 3.0f}, {"sawlead", 3, 1, 2.5f},
    {"pad", 3, 2, 2.5f}, {"atmos", 3, 2, 2.5f}, {"atmosphere", 3, 2, 2.5f}, {"ambient", 3, 2, 1.5f},
    {"padloop", 3, 2, 2.5f}, {"chordpad", 3, 2, 2.5f},
    {"pluck", 3, 3, 2.5f}, {"plk", 3, 3, 2.0f}, {"plucked", 3, 3, 2.0f},
    {"chord", 3, 4, 2.0f}, {"chords", 3, 4, 2.0f}, {"stab", 3, 4, 2.5f}, {"stabs", 3, 4, 2.5f},
    {"piano", 3, 5, 2.5f}, {"keys", 3, 5, 2.0f}, {"key", 3, 5, 0.8f}, {"ep", 3, 5, 1.5f},
    {"rhodes", 3, 5, 2.5f}, {"wurli", 3, 5, 2.5f}, {"wurlitzer", 3, 5, 2.5f}, {"organ", 3, 5, 2.5f},
    {"clav", 3, 5, 2.0f}, {"arp", 3, 6, 2.5f}, {"arpeggio", 3, 6, 2.5f}, {"arpeggiated", 3, 6, 2.5f},
    // Instruments
    {"guitar", 4, 1, 2.5f}, {"gtr", 4, 1, 2.0f}, {"guit", 4, 1, 1.5f}, {"egtr", 4, 1, 2.0f},
    {"acousticguitar", 4, 1, 2.5f}, {"strings", 4, 2, 2.5f}, {"violin", 4, 2, 2.5f},
    {"viola", 4, 2, 2.0f}, {"cello", 4, 2, 2.5f}, {"harp", 4, 2, 1.5f},
    {"brass", 4, 3, 2.5f}, {"trumpet", 4, 3, 2.5f}, {"horn", 4, 3, 1.5f}, {"trombone", 4, 3, 2.5f},
    {"sax", 4, 3, 2.5f}, {"saxophone", 4, 3, 2.5f}, {"flute", 4, 3, 2.5f}, {"clarinet", 4, 3, 2.5f},
    {"oboe", 4, 3, 2.5f}, {"woodwind", 4, 3, 2.5f}, {"bassoon", 4, 3, 2.0f},
    {"mallet", 4, 4, 2.5f}, {"marimba", 4, 4, 2.5f}, {"vibes", 4, 4, 2.5f}, {"vibraphone", 4, 4, 2.5f},
    {"xylophone", 4, 4, 2.5f}, {"glockenspiel", 4, 4, 2.5f}, {"kalimba", 4, 4, 2.0f},
    // Vocal
    {"vocal", 5, 1, 2.0f}, {"vox", 5, 1, 2.0f}, {"voice", 5, 1, 1.5f}, {"chop", 5, 1, 2.0f},
    {"vocalchop", 5, 1, 3.0f}, {"acapella", 5, 1, 2.0f}, {"acappella", 5, 1, 2.0f},
    {"vocalphrase", 5, 2, 3.0f},
    // FX / Foley
    {"riser", 6, 1, 3.0f}, {"rise", 6, 1, 1.2f}, {"uplift", 6, 1, 2.5f}, {"uplifter", 6, 1, 3.0f},
    {"buildup", 6, 1, 2.0f}, {"build", 6, 1, 0.8f},
    {"downlifter", 6, 2, 3.0f}, {"downlift", 6, 2, 2.5f}, {"fall", 6, 2, 1.5f}, {"faller", 6, 2, 2.0f},
    {"impact", 6, 3, 3.0f}, {"boom", 6, 3, 2.0f}, {"subdrop", 6, 3, 3.0f}, {"drop", 6, 3, 0.8f},
    {"transition", 6, 4, 2.5f}, {"sweep", 6, 4, 2.0f}, {"whoosh", 6, 4, 2.5f},
    {"sweepdown", 6, 4, 2.5f}, {"sweepup", 6, 4, 2.5f},
    {"foley", 6, 5, 3.0f}, {"texture", 6, 5, 2.5f}, {"noise", 6, 5, 1.5f}, {"rain", 6, 5, 1.5f},
    {"wind", 6, 5, 1.5f}, {"field", 6, 5, 1.0f},
};

bool isAlnumAscii(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

std::vector<std::string> tokenizePathText(const std::string& raw) {
    std::vector<std::string> tokens;
    std::string current;
    auto flush = [&]() {
        if (!current.empty()) {
            tokens.push_back(current);
            current.clear();
        }
    };
    for (size_t i = 0; i < raw.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (!isAlnumAscii(static_cast<char>(c))) {
            flush();
            continue;
        }
        // CamelCase boundary: lower/digit followed by upper -> split.
        if (!current.empty() && raw[i] >= 'A' && raw[i] <= 'Z' &&
            ((raw[i - 1] >= 'a' && raw[i - 1] <= 'z') || (raw[i - 1] >= '0' && raw[i - 1] <= '9'))) {
            flush();
        }
        current.push_back(static_cast<char>(std::tolower(c)));
    }
    flush();
    return tokens;
}

struct BpmKeyScan {
    bool has_bpm = false;
    float bpm = 0.0f;
    bool bpm_explicit = false;
    int key_index = -1;
    int scale_mode = 0;
    bool key_explicit_scale = false;
};

void scanBpmAndKey(const std::string& raw, BpmKeyScan& out) {
    // Split into tokens preserving original case, also keep separator-delimited numeric tokens.
    std::vector<std::string> raw_tokens;
    {
        std::string cur;
        for (char ch : raw) {
            if (isAlnumAscii(ch) || ch == '#') {
                cur.push_back(ch);
            } else {
                if (!cur.empty()) { raw_tokens.push_back(cur); cur.clear(); }
            }
        }
        if (!cur.empty()) raw_tokens.push_back(cur);
    }
    for (size_t i = 0; i < raw_tokens.size(); ++i) {
        const std::string& tok = raw_tokens[i];
        std::string lower = toLowerAscii(tok);
        // Number with explicit bpm suffix (128bpm / 128_bpm split into "128","bpm").
        if (lower.size() > 3 && lower.substr(lower.size() - 3) == "bpm") {
            std::string num = lower.substr(0, lower.size() - 3);
            while (!num.empty() && !std::isdigit(static_cast<unsigned char>(num.back())) && num.back() != '.') num.pop_back();
            if (!num.empty()) {
                double v = std::atof(num.c_str());
                if (v >= 40.0 && v <= 300.0) {
                    if (!out.bpm_explicit) { out.has_bpm = true; out.bpm = static_cast<float>(v); out.bpm_explicit = true; }
                }
            }
        }
        bool next_is_bpm = (i + 1 < raw_tokens.size() && toLowerAscii(raw_tokens[i + 1]) == "bpm");
        bool prev_is_bpm = (i > 0 && toLowerAscii(raw_tokens[i - 1]) == "bpm");
        if (next_is_bpm || prev_is_bpm) {
            double v = std::atof(lower.c_str());
            if (v >= 40.0 && v <= 300.0 && !out.bpm_explicit) {
                out.has_bpm = true; out.bpm = static_cast<float>(v); out.bpm_explicit = true;
            }
        }
        // Standalone numeric token in 60..200 range (e.g. SynthLoop_04_128).
        if (!out.bpm_explicit || !out.has_bpm) {
            char* end = nullptr;
            double v = std::strtod(lower.c_str(), &end);
            if (end && end != lower.c_str() && *end == '\0' && v >= 60.0 && v <= 200.0) {
                if (!out.has_bpm) { out.has_bpm = true; out.bpm = static_cast<float>(v); }
            }
        }
        // Key token: only accept reasonable note-like tokens.
        if (tok.size() <= 10) {
            bool allowed_form = true;
            if (tok.size() == 1) {
                // Single note letter only when uppercase (C, D, E, ...).
                allowed_form = tok[0] >= 'A' && tok[0] <= 'G';
            } else {
                // Must begin with a note letter followed by #/b or suffix.
                allowed_form = (tok[0] >= 'A' && tok[0] <= 'G') || (tok[0] >= 'a' && tok[0] <= 'g');
            }
            if (allowed_form) {
                if (auto parsed = parseKeyToken(tok)) {
                    const bool has_scale = parsed->scale_mode != 0;
                    if (has_scale || (tok.size() == 1 && tok[0] >= 'A' && tok[0] <= 'G') ||
                        (tok.size() <= 3 && tok.find('#') != std::string::npos)) {
                        if (out.key_index < 0 || (has_scale && !out.key_explicit_scale)) {
                            out.key_index = parsed->key_index;
                            out.scale_mode = parsed->scale_mode;
                            out.key_explicit_scale = has_scale;
                        }
                    }
                }
            }
        }
    }
}

struct FileRange {
    std::ifstream file;
    uint64_t size = 0;

    bool open(const fs::path& path) {
        file.open(path, std::ios::binary);
        if (!file) return false;
        file.seekg(0, std::ios::end);
        std::streamoff end = file.tellg();
        if (end < 0) return false;
        size = static_cast<uint64_t>(end);
        return true;
    }
    bool readAt(uint64_t offset, void* dst, size_t bytes) {
        if (offset > size || bytes > size - offset) return false;
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        file.read(static_cast<char*>(dst), static_cast<std::streamsize>(bytes));
        return static_cast<size_t>(file.gcount()) == bytes;
    }
};

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint32_t be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

void parseWavChunks(FileRange& file, ChunkInfo& info) {
    uint8_t riff[12];
    if (!file.readAt(0, riff, 12)) return;
    if (std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return;
    uint64_t pos = 12;
    int guard = 0;
    while (pos + 8 <= file.size && guard++ < 256) {
        uint8_t hdr[8];
        if (!file.readAt(pos, hdr, 8)) break;
        uint32_t chunk_size = le32(hdr + 4);
        uint64_t data_pos = pos + 8;
        if (std::memcmp(hdr, "fmt ", 4) == 0 && chunk_size >= 16) {
            uint8_t fmt[16];
            if (file.readAt(data_pos, fmt, 16)) {
                info.channels = le16(fmt + 2);
                info.sample_rate = static_cast<int>(le32(fmt + 4));
            }
        } else if (std::memcmp(hdr, "acid", 4) == 0 && chunk_size >= 20) {
            uint8_t data[32] = {};
            size_t to_read = std::min<size_t>(chunk_size, sizeof(data));
            if (file.readAt(data_pos, data, to_read)) {
                info.has_acid = true;
                uint32_t flags = le32(data + 0);
                info.acid_loop = (flags & 1u) != 0;
                info.acid_root_note = static_cast<int>(le16(data + 4));
                info.acid_beats = le32(data + 8);
                float tempo = 0.0f;
                if (to_read >= 24) std::memcpy(&tempo, data + 20, 4);
                else if (to_read >= 20) std::memcpy(&tempo, data + 16, 4);
                if (std::isfinite(tempo) && tempo > 20.0f && tempo < 400.0f) info.acid_bpm = tempo;
            }
        } else if (std::memcmp(hdr, "smpl", 4) == 0 && chunk_size >= 36) {
            uint8_t data[64] = {};
            size_t to_read = std::min<size_t>(chunk_size, sizeof(data));
            if (file.readAt(data_pos, data, to_read)) {
                info.has_smpl = true;
                info.midi_unity_note = static_cast<int>(le32(data + 12));
                info.loop_count = le32(data + 28);
                if (to_read >= 48 && info.loop_count > 0) {
                    info.loop_start = le32(data + 44);
                    info.loop_end = le32(data + 48);
                }
            }
        } else if (std::memcmp(hdr, "cue ", 4) == 0 && chunk_size >= 4) {
            uint8_t count[4];
            if (file.readAt(data_pos, count, 4)) {
                info.has_cue = true;
                info.cue_count = le32(count);
            }
        }
        uint64_t next = data_pos + chunk_size + (chunk_size & 1u);
        if (next <= pos) break;
        pos = next;
        if (std::memcmp(hdr, "data", 4) == 0 && chunk_size > (1u << 24)) {
            // Keep scanning for trailing metadata chunks (acid/smpl/cue).
        }
    }
}

void parseFlacComments(FileRange& file, ChunkInfo& info) {
    uint8_t magic[4];
    if (!file.readAt(0, magic, 4) || std::memcmp(magic, "fLaC", 4) != 0) return;
    uint64_t pos = 4;
    int guard = 0;
    while (pos + 4 <= file.size && guard++ < 64) {
        uint8_t hdr[4];
        if (!file.readAt(pos, hdr, 4)) break;
        bool last = (hdr[0] & 0x80) != 0;
        uint8_t type = hdr[0] & 0x7F;
        uint32_t length = (static_cast<uint32_t>(hdr[1]) << 16) | (static_cast<uint32_t>(hdr[2]) << 8) | hdr[3];
        uint64_t body = pos + 4;
        if (type == 0 && length >= 34) {
            uint8_t si[18];
            if (file.readAt(body, si, 18)) {
                uint32_t rate = (static_cast<uint32_t>(si[10]) << 12) | (static_cast<uint32_t>(si[11]) << 4) |
                                (static_cast<uint32_t>(si[12]) >> 4);
                uint32_t ch = ((si[12] >> 1) & 0x07) + 1;
                info.sample_rate = static_cast<int>(rate);
                info.channels = static_cast<int>(ch);
            }
        } else if (type == 4 && length > 8 && length < (1u << 20)) {
            std::vector<uint8_t> buf(length);
            if (file.readAt(body, buf.data(), length)) {
                size_t off = 0;
                uint32_t vendor_len = le32(buf.data());
                off = 4 + vendor_len;
                if (off + 4 <= buf.size()) {
                    uint32_t count = le32(buf.data() + off);
                    off += 4;
                    for (uint32_t i = 0; i < count && off + 4 <= buf.size(); ++i) {
                        uint32_t len = le32(buf.data() + off);
                        off += 4;
                        if (off + len > buf.size()) break;
                        std::string comment(reinterpret_cast<const char*>(buf.data() + off), len);
                        info.comment_text += comment;
                        info.comment_text.push_back(' ');
                        off += len;
                    }
                }
            }
        }
        pos = body + length;
        if (last) break;
    }
}

void parseAiffComments(FileRange& file, ChunkInfo& info) {
    uint8_t hdr[12];
    if (!file.readAt(0, hdr, 12) || std::memcmp(hdr, "FORM", 4) != 0) return;
    uint64_t pos = 12;
    int guard = 0;
    while (pos + 8 <= file.size && guard++ < 256) {
        uint8_t ch[8];
        if (!file.readAt(pos, ch, 8)) break;
        uint32_t size = be32(ch + 4);
        uint64_t body = pos + 8;
        if (std::memcmp(ch, "COMM", 4) == 0 && size >= 18) {
            uint8_t data[18];
            if (file.readAt(body, data, 18)) {
                info.channels = (data[0] << 8) | data[1];
                // sample rate is an 80-bit extended float at offset 8; a quick approximation
                // from the first two bytes (exponent) is not needed here because decoding
                // provides the authoritative value.
            }
        } else if ((std::memcmp(ch, "NAME", 4) == 0 || std::memcmp(ch, "AUTH", 4) == 0 ||
                    std::memcmp(ch, "ANNO", 4) == 0 || std::memcmp(ch, "(c) ", 4) == 0) &&
                   size > 0 && size < 65536) {
            std::vector<uint8_t> text(size);
            if (file.readAt(body, text.data(), size)) {
                info.comment_text.append(reinterpret_cast<const char*>(text.data()), text.size());
                info.comment_text.push_back(' ');
            }
        }
        uint64_t next = body + size + (size & 1u);
        if (next <= pos) break;
        pos = next;
    }
}

} // namespace

Stage1Result Stage1Analyzer::analyzeText(const std::string& text, bool allow_bare_key) {
    Stage1Result result;
    const std::string lower = toLowerAscii(text);
    std::vector<std::string> tokens = tokenizePathText(text);

    std::unordered_map<uint16_t, double> scores;
    auto add_score = [&](uint8_t major, uint8_t minor, double weight) {
        uint16_t id = makeCategoryId(major, minor);
        scores[id] += weight;
    };

    for (const auto& tok : tokens) {
        if (tok == "loop" || tok == "lp" || tok == "top" || tok == "breakbeat" || tok == "drumloop") {
            result.loop_score += (tok == "loop" || tok == "drumloop") ? 2.5 : 1.5;
        }
        if (tok == "oneshot" || tok == "hit" || tok == "shot" || tok == "os") {
            result.oneshot_score += (tok == "oneshot") ? 2.5 : 1.0;
        }
        if (tok == "one" && lower.find("one_shot") != std::string::npos) result.oneshot_score += 2.0;
        for (const auto& entry : kLexicon) {
            if (tok == entry.token) {
                add_score(entry.major, entry.minor, entry.weight);
                if (entry.major == 1 && entry.minor == 10) result.loop_score += 2.0;
                if (entry.major == 5 && result.loop_score > 0.0) {
                    add_score(5, 2, 2.0);
                }
            } else if (tok.size() > std::string_view(entry.token).size() + 1 &&
                       tok.rfind(entry.token, 0) == 0) {
                // Numeric suffix such as kick01, hat2, tom3.
                bool rest_digits = true;
                const size_t token_len = std::string_view(entry.token).size();
                for (size_t k = token_len; k < tok.size(); ++k) {
                    if (!std::isdigit(static_cast<unsigned char>(tok[k]))) { rest_digits = false; break; }
                }
                if (rest_digits) add_score(entry.major, entry.minor, entry.weight * 0.85f);
            }
        }
    }
    // Multi-token combinations.
    for (size_t i = 0; i + 1 < tokens.size(); ++i) {
        const std::string& a = tokens[i];
        const std::string& b = tokens[i + 1];
        if (a == "hi" && b == "hat") add_score(1, 4, 2.0);
        if (a == "open" && (b == "hat" || b == "hh")) add_score(1, 5, 2.5);
        if (a == "closed" && (b == "hat" || b == "hh")) add_score(1, 4, 2.5);
        if (a == "drum" && b == "loop") { add_score(1, 10, 2.5); result.loop_score += 2.0; }
        if (a == "bass" && b == "loop") result.loop_score += 1.0;
        if (a == "one" && b == "shot") result.oneshot_score += 2.5;
        if (a == "hihat" && b == "open") add_score(1, 5, 2.5);
    }

    if (!scores.empty()) {
        auto best = std::max_element(scores.begin(), scores.end(),
                                     [](const auto& x, const auto& y) { return x.second < y.second; });
        result.best_category = best->first;
        result.best_category_score = best->second;
        result.category_priors.assign(scores.begin(), scores.end());
    }

    BpmKeyScan scan;
    scanBpmAndKey(text, scan);
    if (!allow_bare_key && scan.key_index >= 0 && !scan.key_explicit_scale) {
        // structured query context: bare note letter is still valid
    }
    result.has_bpm = scan.has_bpm;
    result.bpm = scan.bpm;
    result.key_index = scan.key_index;
    result.scale_mode = scan.scale_mode;

    if (result.loop_score > result.oneshot_score && result.loop_score > 0.5) {
        result.type_hint = SampleType::Loop;
        result.type_confidence = std::clamp(result.loop_score / (result.loop_score + result.oneshot_score + 2.0), 0.1, 0.9);
    } else if (result.oneshot_score > result.loop_score && result.oneshot_score > 0.5) {
        result.type_hint = SampleType::OneShot;
        result.type_confidence = std::clamp(result.oneshot_score / (result.loop_score + result.oneshot_score + 2.0), 0.1, 0.9);
    }
    return result;
}

Stage1Result Stage1Analyzer::analyze(const fs::path& path) {
    const std::string filename = fileNameUtf8(path);
    Stage1Result result = analyzeText(filename, true);

    // Add parent folder hints with slightly lower weight without overriding filename.
    const std::string parent = utf8FromPath(path.parent_path().filename());
    if (!parent.empty()) {
        Stage1Result folder = analyzeText(parent, true);
        std::unordered_map<uint16_t, double> merged;
        for (const auto& [id, score] : result.category_priors) merged[id] += score;
        for (const auto& [id, score] : folder.category_priors) merged[id] += score * 0.5;
        if (!merged.empty()) {
            auto best = std::max_element(merged.begin(), merged.end(),
                                         [](const auto& x, const auto& y) { return x.second < y.second; });
            result.best_category = best->first;
            result.best_category_score = best->second;
            result.category_priors.clear();
            for (const auto& kv : merged) result.category_priors.push_back(kv);
        }
        result.loop_score += folder.loop_score * 0.5;
        result.oneshot_score += folder.oneshot_score * 0.5;
        if (!result.has_bpm && folder.has_bpm) {
            result.has_bpm = true;
            result.bpm = folder.bpm;
        }
        if (result.key_index < 0 && folder.key_index >= 0) {
            result.key_index = folder.key_index;
            result.scale_mode = folder.scale_mode;
        }
    }

    // Chunk / metadata parsing.
    FileRange file;
    if (file.open(path)) {
        std::string ext = toLowerAscii(utf8FromPath(path.extension()));
        if (!ext.empty() && ext[0] == '.') ext.erase(ext.begin());
        if (ext == "wav") parseWavChunks(file, result.chunk);
        else if (ext == "flac") parseFlacComments(file, result.chunk);
        else if (ext == "aiff" || ext == "aif" || ext == "aifc") parseAiffComments(file, result.chunk);
    }
    const ChunkInfo& chunk = result.chunk;
    if (!chunk.comment_text.empty()) {
        Stage1Result comment = analyzeText(chunk.comment_text, true);
        // Pull BPM/KEY out of tags first (e.g. "BPM=128 KEY=Fm").
        if (!result.has_bpm && comment.has_bpm) {
            result.has_bpm = true;
            result.bpm = comment.bpm;
        }
        if (result.key_index < 0 && comment.key_index >= 0) {
            result.key_index = comment.key_index;
            result.scale_mode = comment.scale_mode;
        }
        // Comment keywords can reinforce category priors at lower weight.
        for (const auto& [id, score] : comment.category_priors) {
            bool found = false;
            for (auto& [existing_id, existing_score] : result.category_priors) {
                if (existing_id == id) { existing_score += score * 0.4; found = true; break; }
            }
            if (!found) result.category_priors.emplace_back(id, score * 0.4);
        }
        if (!result.category_priors.empty()) {
            auto best = std::max_element(result.category_priors.begin(), result.category_priors.end(),
                                         [](const auto& x, const auto& y) { return x.second < y.second; });
            if (best->second > result.best_category_score) {
                result.best_category = best->first;
                result.best_category_score = best->second;
            }
        }
    }
    if (chunk.has_acid) {
        if (chunk.acid_loop) {
            result.type_hint = SampleType::Loop;
            result.type_confidence = 0.95;
            result.loop_score += 4.0;
            if (result.best_category == 0 || categoryMajor(result.best_category) != 1) {
                if (result.best_category == 0) result.best_category = makeCategoryId(1, 10);
            } else if (categoryMajor(result.best_category) == 1 && categoryMinor(result.best_category) != 10) {
                // A drum loop hint was present; ACID loop flag reinforces Drum Loop.
                double drum_score = 0.0;
                for (const auto& [id, score] : result.category_priors) if (id == result.best_category) drum_score = score;
                if (drum_score > 0.0) {
                    double existing = 0.0;
                    for (const auto& [id, score] : result.category_priors) if (id == makeCategoryId(1, 10)) existing = score;
                    if (existing + 1.5 >= drum_score) {
                        result.best_category = makeCategoryId(1, 10);
                        result.category_priors.emplace_back(makeCategoryId(1, 10), existing + 2.0);
                    }
                }
            }
        }
        if (!result.has_bpm && chunk.acid_bpm > 0.0f) {
            result.has_bpm = true;
            result.bpm = chunk.acid_bpm;
        }
        if (result.key_index < 0 && chunk.acid_root_note >= 0) {
            result.key_index = chunk.acid_root_note % 12;
            result.scale_mode = 0;
        }
    }
    if (chunk.has_smpl) {
        if (chunk.loop_count > 0) result.loop_score += 1.5;
        if (result.key_index < 0 && chunk.midi_unity_note >= 0 && chunk.midi_unity_note < 128) {
            result.key_index = chunk.midi_unity_note % 12;
        }
    }
    if (result.has_bpm && (result.bpm < 40.0f || result.bpm > 300.0f)) {
        result.has_bpm = false;
        result.bpm = 0.0f;
    }
    // If no type hint came from the path but chunk flags exist, settle via chunk/loop length hints.
    if (result.type_hint == SampleType::Unknown) {
        if (result.loop_score > result.oneshot_score && result.loop_score > 0.5) {
            result.type_hint = SampleType::Loop;
            result.type_confidence = 0.6;
        } else if (result.oneshot_score > result.loop_score && result.oneshot_score > 0.5) {
            result.type_hint = SampleType::OneShot;
            result.type_confidence = 0.55;
        }
    }
    return result;
}

} // namespace cratesift
