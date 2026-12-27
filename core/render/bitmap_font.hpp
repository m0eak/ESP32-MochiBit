#pragma once
#include <cstdint>

namespace tama::render {

// Compact 5x7 bitmap font (columns packed in 5 bytes, LSB = top row).
// Supports ASCII 0x20..0x5A (space, digits, punctuation, uppercase A-Z).
inline const uint8_t* glyph_5x7(char c) {
    if (c >= 'a' && c <= 'z') {
        c = static_cast<char>(c - 'a' + 'A');
    }
    static constexpr uint8_t kBlank[5] = {0x00, 0x00, 0x00, 0x00, 0x00};
    switch (c) {
        case '0': { static constexpr uint8_t g[5] = {0x3E, 0x51, 0x49, 0x45, 0x3E}; return g; }
        case '1': { static constexpr uint8_t g[5] = {0x00, 0x42, 0x7F, 0x40, 0x00}; return g; }
        case '2': { static constexpr uint8_t g[5] = {0x42, 0x61, 0x51, 0x49, 0x46}; return g; }
        case '3': { static constexpr uint8_t g[5] = {0x21, 0x41, 0x45, 0x4B, 0x31}; return g; }
        case '4': { static constexpr uint8_t g[5] = {0x18, 0x14, 0x12, 0x7F, 0x10}; return g; }
        case '5': { static constexpr uint8_t g[5] = {0x27, 0x45, 0x45, 0x45, 0x39}; return g; }
        case '6': { static constexpr uint8_t g[5] = {0x3C, 0x4A, 0x49, 0x49, 0x30}; return g; }
        case '7': { static constexpr uint8_t g[5] = {0x01, 0x71, 0x09, 0x05, 0x03}; return g; }
        case '8': { static constexpr uint8_t g[5] = {0x36, 0x49, 0x49, 0x49, 0x36}; return g; }
        case '9': { static constexpr uint8_t g[5] = {0x06, 0x49, 0x49, 0x29, 0x1E}; return g; }
        case ':': { static constexpr uint8_t g[5] = {0x00, 0x36, 0x36, 0x00, 0x00}; return g; }
        case '%': { static constexpr uint8_t g[5] = {0x23, 0x13, 0x08, 0x64, 0x62}; return g; }
        case '/': { static constexpr uint8_t g[5] = {0x20, 0x10, 0x08, 0x04, 0x02}; return g; }
        case '-': { static constexpr uint8_t g[5] = {0x08, 0x08, 0x08, 0x08, 0x08}; return g; }
        case '+': { static constexpr uint8_t g[5] = {0x08, 0x08, 0x3E, 0x08, 0x08}; return g; }
        case '!': { static constexpr uint8_t g[5] = {0x00, 0x00, 0x5F, 0x00, 0x00}; return g; }
        case '?': { static constexpr uint8_t g[5] = {0x02, 0x01, 0x51, 0x09, 0x06}; return g; }
        case '<': { static constexpr uint8_t g[5] = {0x08, 0x14, 0x22, 0x41, 0x00}; return g; }
        case '>': { static constexpr uint8_t g[5] = {0x00, 0x41, 0x22, 0x14, 0x08}; return g; }
        case '.': { static constexpr uint8_t g[5] = {0x00, 0x60, 0x60, 0x00, 0x00}; return g; }
        case 'A': { static constexpr uint8_t g[5] = {0x7E, 0x11, 0x11, 0x11, 0x7E}; return g; }
        case 'B': { static constexpr uint8_t g[5] = {0x7F, 0x49, 0x49, 0x49, 0x36}; return g; }
        case 'C': { static constexpr uint8_t g[5] = {0x3E, 0x41, 0x41, 0x41, 0x22}; return g; }
        case 'D': { static constexpr uint8_t g[5] = {0x7F, 0x41, 0x41, 0x22, 0x1C}; return g; }
        case 'E': { static constexpr uint8_t g[5] = {0x7F, 0x49, 0x49, 0x49, 0x41}; return g; }
        case 'F': { static constexpr uint8_t g[5] = {0x7F, 0x09, 0x09, 0x09, 0x01}; return g; }
        case 'G': { static constexpr uint8_t g[5] = {0x3E, 0x41, 0x49, 0x49, 0x7A}; return g; }
        case 'H': { static constexpr uint8_t g[5] = {0x7F, 0x08, 0x08, 0x08, 0x7F}; return g; }
        case 'I': { static constexpr uint8_t g[5] = {0x00, 0x41, 0x7F, 0x41, 0x00}; return g; }
        case 'J': { static constexpr uint8_t g[5] = {0x20, 0x40, 0x41, 0x3F, 0x01}; return g; }
        case 'K': { static constexpr uint8_t g[5] = {0x7F, 0x08, 0x14, 0x22, 0x41}; return g; }
        case 'L': { static constexpr uint8_t g[5] = {0x7F, 0x40, 0x40, 0x40, 0x40}; return g; }
        case 'M': { static constexpr uint8_t g[5] = {0x7F, 0x02, 0x0C, 0x02, 0x7F}; return g; }
        case 'N': { static constexpr uint8_t g[5] = {0x7F, 0x04, 0x08, 0x10, 0x7F}; return g; }
        case 'O': { static constexpr uint8_t g[5] = {0x3E, 0x41, 0x41, 0x41, 0x3E}; return g; }
        case 'P': { static constexpr uint8_t g[5] = {0x7F, 0x09, 0x09, 0x09, 0x06}; return g; }
        case 'Q': { static constexpr uint8_t g[5] = {0x3E, 0x41, 0x51, 0x21, 0x5E}; return g; }
        case 'R': { static constexpr uint8_t g[5] = {0x7F, 0x09, 0x19, 0x29, 0x46}; return g; }
        case 'S': { static constexpr uint8_t g[5] = {0x46, 0x49, 0x49, 0x49, 0x31}; return g; }
        case 'T': { static constexpr uint8_t g[5] = {0x01, 0x01, 0x7F, 0x01, 0x01}; return g; }
        case 'U': { static constexpr uint8_t g[5] = {0x3F, 0x40, 0x40, 0x40, 0x3F}; return g; }
        case 'V': { static constexpr uint8_t g[5] = {0x1F, 0x20, 0x40, 0x20, 0x1F}; return g; }
        case 'W': { static constexpr uint8_t g[5] = {0x3F, 0x40, 0x38, 0x40, 0x3F}; return g; }
        case 'X': { static constexpr uint8_t g[5] = {0x63, 0x14, 0x08, 0x14, 0x63}; return g; }
        case 'Y': { static constexpr uint8_t g[5] = {0x07, 0x08, 0x70, 0x08, 0x07}; return g; }
        case 'Z': { static constexpr uint8_t g[5] = {0x61, 0x51, 0x49, 0x45, 0x43}; return g; }
        default: return kBlank;
    }
}

} // namespace tama::render
