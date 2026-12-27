#pragma once
#include "dot_canvas.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace tama::render {

enum class DisplayTheme : uint8_t {
    RetroLCD = 0,    // Classic olive-sage backlit LCD with off-dot ghost matrix & 1px glass drop shadow
    AmoledGlow = 1,  // True #000000 AMOLED background + vivid glowing pixel dots (lowest power!)
    ColorGrid = 2,   // Vivid full-color room with subtle 78% brightness pixel grid
};

// Dynamic integer-scaled viewport mapping the 80x80 logical dot canvas onto any physical screen
// (square, rectangular, or circular) with centered pure-black letterbox and inverse touch mapping.
struct DisplayViewport {
    int phys_w = PHYS_W;
    int phys_h = PHYS_H;
    int scale = DOT_SCALE;
    int offset_x = 0;
    int offset_y = 0;
    int view_w = PHYS_W;
    int view_h = PHYS_H;

    // Map physical touch pixel (tx, ty) back to logical 80x80 coordinates.
    // Returns false if the touch landed in the black letterbox margin outside the active viewport.
    bool map_touch(int tx, int ty, int& lx, int& ly) const {
        if (scale <= 0) return false;
        if (tx < offset_x || tx >= offset_x + view_w || ty < offset_y || ty >= offset_y + view_h) {
            return false;
        }
        lx = (tx - offset_x) / scale;
        ly = (ty - offset_y) / scale;
        return lx >= 0 && lx < LOGICAL_W && ly >= 0 && ly < LOGICAL_H;
    }
};

inline DisplayViewport compute_viewport(int phys_w, int phys_h, bool round_screen = false, bool even_align = false) {
    DisplayViewport vp{};
    vp.phys_w = (phys_w > 0) ? phys_w : PHYS_W;
    vp.phys_h = (phys_h > 0) ? phys_h : PHYS_H;

    const int min_dim = std::min(vp.phys_w, vp.phys_h);
    // For circular displays, fit inside the inscribed square (D / sqrt(2) ~= D * 707 / 1000)
    // so top clock, hearts, and outer bottom toolbar icons are never clipped by the round bezel.
    const int safe_dim = round_screen ? ((min_dim * 707) / 1000) : min_dim;
    vp.scale = std::clamp(safe_dim / LOGICAL_W, 1, 6);
    vp.view_w = LOGICAL_W * vp.scale;
    vp.view_h = LOGICAL_H * vp.scale;
    vp.offset_x = (vp.phys_w - vp.view_w) / 2;
    vp.offset_y = (vp.phys_h - vp.view_h) / 2;
    if (even_align) {
        vp.offset_x &= ~1;
        vp.offset_y &= ~1;
    }
    return vp;
}

constexpr uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return static_cast<uint16_t>(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

constexpr uint16_t swap_bytes16(uint16_t v) {
    return static_cast<uint16_t>((v >> 8) | (v << 8));
}

inline uint16_t scale_rgb565(uint16_t c, uint8_t num, uint8_t den) {
    uint8_t r = static_cast<uint8_t>(((c >> 11) & 0x1Fu) * num / den);
    uint8_t g = static_cast<uint8_t>(((c >> 5) & 0x3Fu) * num / den);
    uint8_t b = static_cast<uint8_t>((c & 0x1Fu) * num / den);
    return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

inline uint8_t luma_rgb565(uint16_t c) {
    uint8_t r = static_cast<uint8_t>(((c >> 11) & 0x1Fu) * 255 / 31);
    uint8_t g = static_cast<uint8_t>(((c >> 5) & 0x3Fu) * 255 / 63);
    uint8_t b = static_cast<uint8_t>((c & 0x1Fu) * 255 / 31);
    return static_cast<uint8_t>((r * 77u + g * 150u + b * 29u) >> 8);
}

class DotBlitter {
public:
    // Set byte_swap=true when pushing directly to QSPI/SPI panels expecting big-endian RGB565.
    // Rebuilds UI (0..15), pet sprite (16..63), AND preserves/re-maps all cached plugin sub-palettes (64..255).
    void configure(
        DisplayTheme theme,
        const uint16_t* sprite_palette_rgb565,
        uint8_t sprite_palette_count,
        bool byte_swap = false
    ) {
        theme_ = theme;
        byte_swap_ = byte_swap;

        uint16_t base_colors[256]{};
        if (theme == DisplayTheme::RetroLCD) {
            base_colors[pal::BG]          = rgb565(168, 184, 140);
            base_colors[pal::UI_FG]       = rgb565(28, 38, 24);
            base_colors[pal::UI_DIM]      = rgb565(96, 112, 82);
            base_colors[pal::ACCENT_CYAN] = rgb565(34, 48, 30);
            base_colors[pal::ACCENT_PINK] = rgb565(52, 66, 44);
            base_colors[pal::ACCENT_GOLD] = rgb565(40, 52, 34);
            base_colors[pal::ACCENT_MINT] = rgb565(64, 80, 54);
            base_colors[pal::ACCENT_RED]  = rgb565(22, 30, 18);
            base_colors[pal::FLOOR]       = rgb565(68, 84, 58);
            base_colors[pal::POOP_BROWN]  = rgb565(32, 42, 26);
        } else if (theme == DisplayTheme::AmoledGlow) {
            base_colors[pal::BG]          = rgb565(0, 0, 0);
            base_colors[pal::UI_FG]       = rgb565(225, 248, 242);
            base_colors[pal::UI_DIM]      = rgb565(56, 72, 82);
            base_colors[pal::ACCENT_CYAN] = rgb565(82, 232, 242);
            base_colors[pal::ACCENT_PINK] = rgb565(255, 130, 168);
            base_colors[pal::ACCENT_GOLD] = rgb565(255, 214, 92);
            base_colors[pal::ACCENT_MINT] = rgb565(108, 235, 178);
            base_colors[pal::ACCENT_RED]  = rgb565(255, 86, 102);
            base_colors[pal::FLOOR]       = rgb565(42, 92, 92);
            base_colors[pal::POOP_BROWN]  = rgb565(184, 122, 72);
        } else { // ColorGrid
            base_colors[pal::BG]          = rgb565(28, 34, 52);
            base_colors[pal::UI_FG]       = rgb565(245, 244, 236);
            base_colors[pal::UI_DIM]      = rgb565(92, 104, 134);
            base_colors[pal::ACCENT_CYAN] = rgb565(94, 226, 248);
            base_colors[pal::ACCENT_PINK] = rgb565(255, 138, 172);
            base_colors[pal::ACCENT_GOLD] = rgb565(255, 214, 98);
            base_colors[pal::ACCENT_MINT] = rgb565(112, 232, 176);
            base_colors[pal::ACCENT_RED]  = rgb565(245, 84, 98);
            base_colors[pal::FLOOR]       = rgb565(58, 68, 98);
            base_colors[pal::POOP_BROWN]  = rgb565(172, 114, 68);
        }

        // Pet sprite slots 16..63 (max 48 slots; active pet packs use <= 32 colors)
        for (uint8_t i = 1; i < sprite_palette_count && (pal::SPRITE_BASE + i) < pal::FOOD_PAL_BASE; ++i) {
            base_colors[pal::SPRITE_BASE + i] = map_plugin_color(sprite_palette_rgb565[i]);
        }
        // Re-apply cached plugin sub-palettes (food 64..127, game 128..191, ext 192..255)
        for (int idx = pal::FOOD_PAL_BASE; idx < 256; ++idx) {
            const uint16_t raw = raw_ext_colors_[idx - pal::FOOD_PAL_BASE];
            base_colors[idx] = ext_color_set_[idx - pal::FOOD_PAL_BASE] ? map_plugin_color(raw) : 0u;
        }

        for (int i = 0; i < 256; ++i) {
            write_lut_entry(i, base_colors[i]);
        }
    }

    // Update a plugin sub-palette region (e.g. food_pal_base(slot) or game_pal_base(slot))
    // without disturbing UI or active pet slots. Persists across subsequent configure() theme/pet switches!
    void set_sub_palette(uint8_t base_slot, const uint16_t* palette_rgb565, uint8_t count) {
        if (base_slot < pal::FOOD_PAL_BASE || !palette_rgb565 || count == 0) return;
        const size_t max_count = static_cast<size_t>(256u - base_slot);
        const size_t n = std::min<size_t>(count, max_count);
        for (size_t i = 0; i < n; ++i) {
            const int idx = static_cast<int>(base_slot) + static_cast<int>(i);
            const size_t rel = static_cast<size_t>(idx - pal::FOOD_PAL_BASE);
            if (i == 0) {
                raw_ext_colors_[rel] = 0u;
                ext_color_set_[rel] = 0u;
                write_lut_entry(idx, 0u);
            } else {
                raw_ext_colors_[rel] = palette_rgb565[i];
                ext_color_set_[rel] = 1u;
                write_lut_entry(idx, map_plugin_color(palette_rgb565[i]));
            }
        }
    }

    void clear_sub_palette(uint8_t base_slot, uint8_t count) {
        if (base_slot < pal::FOOD_PAL_BASE || count == 0) return;
        const size_t max_count = static_cast<size_t>(256u - base_slot);
        const size_t n = std::min<size_t>(count, max_count);
        for (size_t i = 0; i < n; ++i) {
            const int idx = static_cast<int>(base_slot) + static_cast<int>(i);
            const size_t rel = static_cast<size_t>(idx - pal::FOOD_PAL_BASE);
            raw_ext_colors_[rel] = 0u;
            ext_color_set_[rel] = 0u;
            write_lut_entry(idx, 0u);
        }
    }

    // Stream physical rows [y0, y0 + rows) directly from 80x80 DotCanvas into a DMA band buffer.
    // Preserves dot-cell phase cleanly across arbitrary band heights (e.g. 40 rows with scale=3 or 6)
    // and adapts dot-matrix gap/shadow rules automatically for scale 1..6.
    void blit_band(
        const DotCanvas& canvas,
        const DisplayViewport& vp,
        int y0,
        int rows,
        uint16_t* out_band
    ) const {
        const uint8_t* src = canvas.data();
        const int scale = vp.scale;
        const bool lcd_drop_shadow = (theme_ == DisplayTheme::RetroLCD) && (scale >= 3);
        const bool solid_amoled_bg = (theme_ == DisplayTheme::AmoledGlow) && (scale == 1);

        for (int r = 0; r < rows; ++r) {
            const int py = y0 + r;
            uint16_t* dst = out_band + static_cast<size_t>(r) * static_cast<size_t>(vp.phys_w);

            if (py < vp.offset_y || py >= vp.offset_y + vp.view_h) {
                std::memset(dst, 0, static_cast<size_t>(vp.phys_w) * sizeof(uint16_t));
                continue;
            }

            // Pure black left/right letterbox margins
            if (vp.offset_x > 0) {
                std::memset(dst, 0, static_cast<size_t>(vp.offset_x) * sizeof(uint16_t));
            }
            const int right_start = vp.offset_x + vp.view_w;
            if (right_start < vp.phys_w) {
                std::memset(dst + right_start, 0, static_cast<size_t>(vp.phys_w - right_start) * sizeof(uint16_t));
            }

            const int rel_y = py - vp.offset_y;
            const int ly = rel_y / scale;
            const int sy = rel_y - ly * scale;
            const uint8_t* srow = src + ly * LOGICAL_W;
            uint16_t* p = dst + vp.offset_x;

            if (scale == 1) {
                // 1x (e.g. 128x128): solid single pixels, pure black BG in AmoledGlow for max legibility
                for (int lx = 0; lx < LOGICAL_W; ++lx) {
                    const uint8_t idx = srow[lx];
                    p[lx] = (solid_amoled_bg && idx == pal::BG) ? 0u : main_lut_[idx];
                }
            } else if (scale == 2) {
                // 2x (e.g. 240 round): solid 2x2 pixels to avoid losing 75% brightness to black gaps
                for (int lx = 0; lx < LOGICAL_W; ++lx) {
                    const uint8_t idx = srow[lx];
                    const uint16_t c = (theme_ == DisplayTheme::AmoledGlow && idx == pal::BG) ? 0u : main_lut_[idx];
                    p[0] = c;
                    p[1] = c;
                    p += 2;
                }
            } else {
                // 3x..6x: (scale - 1) active dot core + 1px gap (plus RetroLCD 1px drop shadow)
                const int core = scale - 1;
                if (sy == 0) {
                    for (int lx = 0; lx < LOGICAL_W; ++lx) {
                        const uint8_t idx = srow[lx];
                        const uint16_t c_main = main_lut_[idx];
                        for (int k = 0; k < core; ++k) p[k] = c_main;
                        p[core] = gap_lut_[idx];
                        p += scale;
                    }
                } else if (sy < core) {
                    for (int lx = 0; lx < LOGICAL_W; ++lx) {
                        const uint8_t idx = srow[lx];
                        const uint16_t c_main = main_lut_[idx];
                        const uint16_t right_edge = (lcd_drop_shadow && idx != pal::BG) ? shadow_lut_[idx] : gap_lut_[idx];
                        for (int k = 0; k < core; ++k) p[k] = c_main;
                        p[core] = right_edge;
                        p += scale;
                    }
                } else {
                    for (int lx = 0; lx < LOGICAL_W; ++lx) {
                        const uint8_t idx = srow[lx];
                        const uint16_t c_gap = gap_lut_[idx];
                        const uint16_t tail = (lcd_drop_shadow && idx != pal::BG) ? shadow_lut_[idx] : c_gap;
                        p[0] = c_gap;
                        for (int k = 1; k < scale; ++k) p[k] = tail;
                        p += scale;
                    }
                }
            }
        }
    }

    // Full-framebuffer convenience wrapper (used by PC headless / SDL2 / unit tests).
    void blit(const DotCanvas& canvas, uint16_t* phys_fb, const DisplayViewport& vp) const {
        blit_band(canvas, vp, 0, vp.phys_h, phys_fb);
    }

    // Legacy 480x480 full-frame overload (preserves 100% source compatibility).
    void blit(const DotCanvas& canvas, uint16_t* phys_fb) const {
        blit_band(canvas, compute_viewport(PHYS_W, PHYS_H, false, false), 0, PHYS_H, phys_fb);
    }

    DisplayTheme theme() const { return theme_; }

private:
    uint16_t map_plugin_color(uint16_t raw_rgb565) const {
        if (theme_ == DisplayTheme::RetroLCD) {
            const uint8_t l = luma_rgb565(raw_rgb565);
            return (l < 145) ? rgb565(26, 36, 22) : rgb565(76, 92, 64);
        }
        return raw_rgb565;
    }

    void write_lut_entry(int i, uint16_t base_c) {
        const uint16_t lcd_bg = rgb565(168, 184, 140);
        const uint16_t lcd_ghost = rgb565(157, 173, 130);
        const uint16_t lcd_shadow = rgb565(138, 154, 114);
        const uint16_t amoled_grid = rgb565(6, 8, 10);

        uint16_t main_c = base_c;
        uint16_t gap_c = 0;
        uint16_t shadow_c = 0;

        if (theme_ == DisplayTheme::RetroLCD) {
            if (i == pal::BG) {
                main_c = lcd_ghost;
                gap_c = lcd_bg;
                shadow_c = lcd_bg;
            } else {
                gap_c = lcd_bg;
                shadow_c = lcd_shadow;
            }
        } else if (theme_ == DisplayTheme::AmoledGlow) {
            if (i == pal::BG) {
                main_c = amoled_grid;
                gap_c = 0;
                shadow_c = 0;
            } else {
                gap_c = 0;
                shadow_c = 0;
            }
        } else {
            gap_c = scale_rgb565(main_c, 78, 100);
            shadow_c = gap_c;
        }

        main_lut_[i] = byte_swap_ ? swap_bytes16(main_c) : main_c;
        gap_lut_[i] = byte_swap_ ? swap_bytes16(gap_c) : gap_c;
        shadow_lut_[i] = byte_swap_ ? swap_bytes16(shadow_c) : shadow_c;
    }

    DisplayTheme theme_ = DisplayTheme::AmoledGlow;
    bool byte_swap_ = false;
    uint16_t raw_ext_colors_[256 - pal::FOOD_PAL_BASE]{};
    uint8_t ext_color_set_[256 - pal::FOOD_PAL_BASE]{};
    uint16_t main_lut_[256]{};
    uint16_t gap_lut_[256]{};
    uint16_t shadow_lut_[256]{};
};

} // namespace tama::render
