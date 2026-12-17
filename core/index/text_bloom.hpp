#pragma once

#include <cstdint>
#include <string_view>

namespace cratesift {

inline uint64_t textBloomBitChar(unsigned char c) {
    return 1ULL << ((static_cast<uint32_t>(c) * 2654435761u) >> 26);
}

inline uint64_t textBloomBitBigram(unsigned char a, unsigned char b) {
    const uint32_t v = (static_cast<uint32_t>(a) << 8) | static_cast<uint32_t>(b);
    return 1ULL << ((v * 2246822519u + 3266489917u) >> 26);
}

// Adds unigram and bigram bloom bits for lowercase text. The signature can rule
// out non-matching samples without scanning the full string arena.
inline void addTextBloom(std::string_view lower_text, uint64_t& signature) {
    for (size_t i = 0; i < lower_text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(lower_text[i]);
        signature |= textBloomBitChar(c);
        if (i + 1 < lower_text.size()) {
            signature |= textBloomBitBigram(c, static_cast<unsigned char>(lower_text[i + 1]));
        }
    }
}

inline uint64_t queryTextBloomMask(std::string_view lower_needle) {
    uint64_t mask = 0;
    addTextBloom(lower_needle, mask);
    return mask;
}

} // namespace cratesift
