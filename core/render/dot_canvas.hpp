#pragma once
#include "bitmap_font.hpp"

#include <cstdint>
#include <cstring>

namespace tama::render {

constexpr int LOGICAL_W = 80;
constexpr int LOGICAL_H = 80;
constexpr int DOT_SCALE = 6;  // 80 * 6 = 480 exact!
constexpr int PHYS_W = LOGICAL_W * DOT_SCALE;
constexpr int PHYS_H = LOGICAL_H * DOT_SCALE;

// Fixed UI palette slots (0..15); pet sprites use 16..63; food plugins 64..127; game plugins 128..191
namespace pal {
constexpr uint8_t BG          = 0;  // Theme background (LCD olive / AMOLED pure black / room navy)
constexpr uint8_t UI_FG       = 1;  // Primary text & active icons
constexpr uint8_t UI_DIM      = 2;  // Secondary / subtle lines
constexpr uint8_t ACCENT_CYAN = 3;
constexpr uint8_t ACCENT_PINK = 4;
constexpr uint8_t ACCENT_GOLD = 5;
constexpr uint8_t ACCENT_MINT = 6;
constexpr uint8_t ACCENT_RED  = 7;
constexpr uint8_t FLOOR       = 8;
constexpr uint8_t POOP_BROWN  = 9;
constexpr uint8_t SPRITE_BASE = 16; // Active pet palette (16..63, max 32 colors)
constexpr uint8_t FOOD_PAL_BASE = 64;  // 4 food slots x 16 colors (64..127); feeding uses slot 0 (64..79)
constexpr uint8_t GAME_PAL_BASE = 128; // 4 game icon slots x 16 colors (128..191); running game 128..159
constexpr uint8_t food_pal_base(uint8_t slot) { return static_cast<uint8_t>(FOOD_PAL_BASE + (slot & 3u) * 16u); }
constexpr uint8_t game_pal_base(uint8_t slot) { return static_cast<uint8_t>(GAME_PAL_BASE + (slot & 3u) * 16u); }
} // namespace pal

class DotCanvas {
public:
    void clear(uint8_t color_idx = pal::BG) {
        std::memset(pixels_, color_idx, sizeof(pixels_));
    }

    void set_pixel(int x, int y, uint8_t color_idx) {
        if (x < 0 || x >= LOGICAL_W || y < 0 || y >= LOGICAL_H) {
            return;
        }
        pixels_[y * LOGICAL_W + x] = color_idx;
    }

    uint8_t get_pixel(int x, int y) const {
        if (x < 0 || x >= LOGICAL_W || y < 0 || y >= LOGICAL_H) {
            return pal::BG;
        }
        return pixels_[y * LOGICAL_W + x];
    }

    void fill_rect(int x, int y, int w, int h, uint8_t color_idx) {
        for (int dy = 0; dy < h; ++dy) {
            for (int dx = 0; dx < w; ++dx) {
                set_pixel(x + dx, y + dy, color_idx);
            }
        }
    }

    void draw_hline(int x, int y, int w, uint8_t color_idx, int step = 1) {
        for (int dx = 0; dx < w; dx += step) {
            set_pixel(x + dx, y, color_idx);
        }
    }

    void draw_rect(int x, int y, int w, int h, uint8_t color_idx) {
        draw_hline(x, y, w, color_idx);
        draw_hline(x, y + h - 1, w, color_idx);
        for (int dy = 0; dy < h; ++dy) {
            set_pixel(x, y + dy, color_idx);
            set_pixel(x + w - 1, y + dy, color_idx);
        }
    }

    void draw_text(int x, int y, const char* text, uint8_t color_idx) {
        if (!text) return;
        draw_text_n(x, y, text, std::strlen(text), color_idx, 0);
    }

    // Fixed-length text draw (never relies on NUL termination) with top clipping boundary `min_y`.
    void draw_text_n(int x, int y, const char* text, size_t len, uint8_t color_idx, int min_y = 0) {
        if (!text || len == 0) return;
        int cx = x;
        for (size_t i = 0; i < len; ++i) {
            const uint8_t* g = glyph_5x7(text[i]);
            for (int col = 0; col < 5; ++col) {
                uint8_t bits = g[col];
                for (int row = 0; row < 7; ++row) {
                    if (bits & (1u << row)) {
                        const int py = y + row;
                        if (py >= min_y) {
                            set_pixel(cx + col, py, color_idx);
                        }
                    }
                }
            }
            cx += 6;
        }
    }

    // Draw an indexed-color sprite where index 0 is transparent.
    void draw_sprite(
        int dst_x, int dst_y,
        const uint8_t* src, int sw, int sh,
        uint8_t palette_offset = pal::SPRITE_BASE,
        bool flip_x = false
    ) {
        if (!src || sw <= 0 || sh <= 0) return;
        for (int sy = 0; sy < sh; ++sy) {
            const int py = dst_y + sy;
            if (py < 0 || py >= LOGICAL_H) continue;
            for (int sx = 0; sx < sw; ++sx) {
                const uint8_t idx = src[sy * sw + (flip_x ? (sw - 1 - sx) : sx)];
                if (idx == 0) continue;
                const int px = dst_x + sx;
                if (px < 0 || px >= LOGICAL_W) continue;
                pixels_[py * LOGICAL_W + px] = static_cast<uint8_t>(palette_offset + idx);
            }
        }
    }

    // Draw an indexed-color sprite cropped horizontally to [0, clip_w) (for 1/2-frame food bite effects).
    void draw_sprite_clipped_w(
        int dst_x, int dst_y,
        const uint8_t* src, int sw, int sh,
        int clip_w,
        uint8_t palette_offset = pal::SPRITE_BASE,
        bool flip_x = false
    ) {
        if (!src || sw <= 0 || sh <= 0 || clip_w <= 0) return;
        const int draw_w = (clip_w < sw) ? clip_w : sw;
        for (int sy = 0; sy < sh; ++sy) {
            const int py = dst_y + sy;
            if (py < 0 || py >= LOGICAL_H) continue;
            for (int sx = 0; sx < draw_w; ++sx) {
                const uint8_t idx = src[sy * sw + (flip_x ? (sw - 1 - sx) : sx)];
                if (idx == 0) continue;
                const int px = dst_x + sx;
                if (px < 0 || px >= LOGICAL_W) continue;
                pixels_[py * LOGICAL_W + px] = static_cast<uint8_t>(palette_offset + idx);
            }
        }
    }

    // Draw an indexed-color sprite scaled to (dst_w, dst_h) using nearest-neighbor sampling (index 0 = transparent).
    void draw_sprite_scaled(
        int dst_x, int dst_y,
        const uint8_t* src, int sw, int sh,
        int dst_w, int dst_h,
        uint8_t palette_offset = pal::SPRITE_BASE,
        bool flip_x = false
    ) {
        if (dst_w <= 0 || dst_h <= 0 || sw <= 0 || sh <= 0) return;
        for (int dy = 0; dy < dst_h; ++dy) {
            const int py = dst_y + dy;
            if (py < 0 || py >= LOGICAL_H) continue;
            const int sy = (dy * sh) / dst_h;
            for (int dx = 0; dx < dst_w; ++dx) {
                const int px = dst_x + dx;
                if (px < 0 || px >= LOGICAL_W) continue;
                const int sx_raw = (dx * sw) / dst_w;
                const int sx = flip_x ? (sw - 1 - sx_raw) : sx_raw;
                const uint8_t idx = src[sy * sw + sx];
                if (idx == 0) continue;
                pixels_[py * LOGICAL_W + px] = static_cast<uint8_t>(palette_offset + idx);
            }
        }
    }

    // Draw a tiny 1-bit icon bitmap (rows packed MSB-first into uint8_t, width <= 8).
    void draw_icon_1bit(int dst_x, int dst_y, const uint8_t* rows, int w, int h, uint8_t color_idx) {
        for (int sy = 0; sy < h; ++sy) {
            const uint8_t bits = rows[sy];
            for (int sx = 0; sx < w; ++sx) {
                if (bits & (0x80u >> sx)) {
                    set_pixel(dst_x + sx, dst_y + sy, color_idx);
                }
            }
        }
    }

    const uint8_t* data() const { return pixels_; }

private:
    uint8_t pixels_[LOGICAL_W * LOGICAL_H]{};
};

} // namespace tama::render
