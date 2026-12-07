#pragma once

#include <cstdint>
#include <string>

// UTF-8 helpers for literals. A `char` is a Unicode scalar value: a code
// point up to U+10FFFF that isn't a surrogate (U+D800 to U+DFFF).
namespace utf8 {

inline bool isScalarValue(uint32_t codePoint) {
    return codePoint <= 0x10FFFF && (codePoint < 0xD800 || codePoint > 0xDFFF);
}

// Appends the UTF-8 encoding of a scalar value.
inline void append(std::string& out, uint32_t codePoint) {
    if (codePoint < 0x80) {
        out += static_cast<char>(codePoint);
    } else if (codePoint < 0x800) {
        out += static_cast<char>(0xC0 | (codePoint >> 6));
        out += static_cast<char>(0x80 | (codePoint & 0x3F));
    } else if (codePoint < 0x10000) {
        out += static_cast<char>(0xE0 | (codePoint >> 12));
        out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (codePoint & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (codePoint >> 18));
        out += static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (codePoint & 0x3F));
    }
}

// The number of code points in valid UTF-8: every byte that isn't a
// continuation byte (10xxxxxx) starts one.
inline uint64_t countCodePoints(const std::string& text) {
    uint64_t count = 0;
    for (unsigned char byte : text) {
        if ((byte & 0xC0) != 0x80) {
            count++;
        }
    }
    return count;
}

inline bool isAscii(const std::string& text) {
    for (unsigned char byte : text) {
        if (byte >= 0x80) {
            return false;
        }
    }
    return true;
}

}
