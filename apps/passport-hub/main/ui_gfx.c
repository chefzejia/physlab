#include "ui_gfx.h"
#include "zh_font.h"

#include <stdlib.h>
#include <string.h>

static const uint8_t s_bayer_4x4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 },
};

// Exact R=30 rounded-bezel insets: 30 - (int)sqrt(900 - (30 - i)^2) for i = 0..29.
static const uint8_t s_bezel_inset[UI_BEZEL_R] = {
    30, 23, 20, 17, 16, 14, 12, 11, 10, 9,
     8,  7,  6,  6,  5,  5,  4,  3,  3, 3,
     2,  2,  2,  1,  1,  1,  1,  1,  1, 1
};

static const uint8_t s_seg_masks[10] = {
    0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F
};

static const char *const s_star9_rows[9] = {
    "....X....",
    "....X....",
    "...XXX...",
    "XXXXXXXXX",
    "..XXXXX..",
    "..XXXXX..",
    ".XXX.XXX.",
    ".XX...XX.",
    "X.......X",
};

static const char *const s_sparkle5_rows[5] = {
    "..X..",
    "..X..",
    "XX.XX",
    "..X..",
    "..X..",
};

static const char *const s_px_digit_1[7] = {
    "..XX.",
    ".XXX.",
    "..XX.",
    "..XX.",
    "..XX.",
    "..XX.",
    ".XXXX",
};

static const char *const s_px_digit_2[7] = {
    ".XXX.",
    "X...X",
    "....X",
    "..XX.",
    ".X...",
    "X....",
    "XXXXX",
};

static const char *const s_mic_icon_rows[10] = {
    "..XXX..",
    ".XXXXX.",
    ".XXXXX.",
    ".XXXXX.",
    ".XXXXX.",
    "X.XXX.X",
    ".XXXXX.",
    "...X...",
    "...X...",
    ".XXXXX.",
};

static void fmt_u8_dec(uint8_t v, char out[4]) {
    if (v >= 100u) {
        out[0] = (char)('0' + v / 100u);
        uint8_t r = (uint8_t)(v % 100u);
        out[1] = (char)('0' + r / 10u);
        out[2] = (char)('0' + r % 10u);
        out[3] = '\0';
    } else if (v >= 10u) {
        out[0] = (char)('0' + v / 10u);
        out[1] = (char)('0' + v % 10u);
        out[2] = '\0';
    } else {
        out[0] = (char)('0' + v);
        out[1] = '\0';
    }
}

static inline int isqrt_small(int n) {
    if (n <= 0) return 0;
    int res = 0;
    int bit = 1 << 14;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static inline bool rounded_rect_span(int y, int x0, int y0, int x1, int y1,
                                     int r, int *ox0, int *ox1) {
    if (y < y0 || y > y1 || x0 > x1) return false;
    if (r <= 0 || (y >= y0 + r && y <= y1 - r)) {
        *ox0 = x0;
        *ox1 = x1;
        return true;
    }
    int cy = (y < y0 + r) ? (y0 + r) : (y1 - r);
    int dy = y - cy;
    int rem = r * r - dy * dy;
    if (rem < 0) return false;
    int dx = isqrt_small(rem);
    int lx = x0 + r - dx;
    int rx = x1 - r + dx;
    if (lx < x0) lx = x0;
    if (rx > x1) rx = x1;
    if (lx > rx) return false;
    *ox0 = lx;
    *ox1 = rx;
    return true;
}

void ui_rgb565_to_rgb888(uint16_t px, uint8_t *r, uint8_t *g, uint8_t *b) {
    uint8_t r5 = (uint8_t)((px >> 11) & 0x1Fu);
    uint8_t g6 = (uint8_t)((px >> 5) & 0x3Fu);
    uint8_t b5 = (uint8_t)(px & 0x1Fu);
    *r = (uint8_t)((r5 << 3) | (r5 >> 2));
    *g = (uint8_t)((g6 << 2) | (g6 >> 4));
    *b = (uint8_t)((b5 << 3) | (b5 >> 2));
}

rgb_t ui_blend_rgb(rgb_t dst, rgb_t src, uint8_t alpha) {
    uint32_t a1 = (uint32_t)alpha + ((uint32_t)alpha >> 7);
    uint32_t ia = 256u - a1;
    rgb_t out;
    out.r = (uint8_t)((dst.r * ia + src.r * a1 + 128u) >> 8);
    out.g = (uint8_t)((dst.g * ia + src.g * a1 + 128u) >> 8);
    out.b = (uint8_t)((dst.b * ia + src.b * a1 + 128u) >> 8);
    return out;
}

rgb_t ui_lerp_rgb(rgb_t a, rgb_t b, float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    return ui_blend_rgb(a, b, (uint8_t)(t * 255.0f + 0.5f));
}

void ui_put_px(rgb_t *row, int x, rgb_t c, uint8_t alpha) {
    if (x < 0 || x >= UI_SCREEN_W || alpha == 0u) return;
    if (alpha == 255u) row[x] = c;
    else row[x] = ui_blend_rgb(row[x], c, alpha);
}

void ui_draw_hline(rgb_t *row, int x1, int x2, rgb_t c, uint8_t alpha) {
    if (alpha == 0u || x1 > x2) return;
    if (x1 < 0) x1 = 0;
    if (x2 >= UI_SCREEN_W) x2 = UI_SCREEN_W - 1;
    if (x1 > x2) return;
    if (alpha == 255u) {
        for (int x = x1; x <= x2; ++x) row[x] = c;
    } else {
        for (int x = x1; x <= x2; ++x) row[x] = ui_blend_rgb(row[x], c, alpha);
    }
}

void ui_fill_cream_bg_row(rgb_t *row, int y) {
    const rgb_t cream = FC_CREAM;
    const rgb_t dot = FC_CREAM_DOT;
    for (int x = 0; x < UI_SCREEN_W; ++x) row[x] = cream;
    if (y >= 44 && ((y - 44) % 6 == 0)) {
        for (int x = 6; x < UI_SCREEN_W; x += 6) row[x] = dot;
    }
}

void ui_draw_bayer_rect_row(rgb_t *row, int y, int x0, int y0, int x1, int y1,
                            rgb_t color, uint8_t density_16) {
    if (y < y0 || y > y1) return;
    int lx = x0 < 0 ? 0 : x0;
    int rx = x1 >= UI_SCREEN_W ? UI_SCREEN_W - 1 : x1;
    const uint8_t *br = s_bayer_4x4[y & 3];
    for (int x = lx; x <= rx; ++x) {
        if (br[x & 3] < density_16) row[x] = color;
    }
}

void ui_draw_card_row(rgb_t *row, int y, int x0, int y0, int x1, int y1,
                      int radius, int border_w, rgb_t fill, rgb_t border,
                      bool with_shadow, int sh_dx, int sh_dy, rgb_t shadow_c) {
    int min_y = y0;
    int max_y = with_shadow ? (y1 + sh_dy) : y1;
    if (y < min_y || y > max_y) return;

    // 1. Solid hard drop shadow first (behind foreground face).
    int sx0, sx1;
    if (with_shadow && rounded_rect_span(y, x0 + sh_dx, y0 + sh_dy,
                                         x1 + sh_dx, y1 + sh_dy, radius, &sx0, &sx1)) {
        ui_draw_hline(row, sx0, sx1, shadow_c, 255);
    }

    // 2. Foreground card face + crisp solid outline using exact spans.
    int ox0, ox1;
    if (rounded_rect_span(y, x0, y0, x1, y1, radius, &ox0, &ox1)) {
        if (border_w > 0) {
            int inner_r = radius > border_w ? radius - border_w : 0;
            int ix0, ix1;
            if (rounded_rect_span(y, x0 + border_w, y0 + border_w,
                                  x1 - border_w, y1 - border_w, inner_r, &ix0, &ix1)) {
                if (ix0 < ox0) ix0 = ox0;
                if (ix1 > ox1) ix1 = ox1;
                if (ox0 < ix0) ui_draw_hline(row, ox0, ix0 - 1, border, 255);
                ui_draw_hline(row, ix0, ix1, fill, 255);
                if (ix1 < ox1) ui_draw_hline(row, ix1 + 1, ox1, border, 255);
            } else {
                ui_draw_hline(row, ox0, ox1, border, 255);
            }
        } else {
            ui_draw_hline(row, ox0, ox1, fill, 255);
        }
    }
}

void ui_draw_header_bar_row(rgb_t *row, int y, rgb_t bar_color, rgb_t dim_color,
                            const char *title_zh, const char *range_ascii,
                            rgb_t pip_color, uint8_t volume_pct, int8_t battery_pct) {
    if (y > 42) return;

    if (y <= 37) {
        for (int x = 0; x < UI_SCREEN_W; ++x) row[x] = bar_color;
    } else if (y <= 40) {
        for (int x = 0; x < UI_SCREEN_W; ++x) row[x] = FC_GOLD;
        return;
    } else {
        for (int x = 0; x < UI_SCREEN_W; ++x) row[x] = FC_INK;
        return;
    }

    const rgb_t white = FC_PAPER;

    // Tiny round coin pip (x=28..35, y=19..26) with crisp dark outline
    if (y >= 19 && y <= 26) {
        int dy = abs(y - 22);
        if (dy <= 3) {
            int hw = (dy == 3) ? 2 : 3;
            for (int dx = -hw; dx <= hw; ++dx) {
                bool edge = (dy == 3 || abs(dx) == hw);
                ui_put_px(row, 31 + dx, edge ? FC_INK : pip_color, 255);
            }
        }
    }

    if (y >= 15 && y <= 31) {
        int tx = 41;
        if (title_zh) {
            ui_draw_mixed_text_row(row, y, tx, 15, title_zh, 1, white, 255);
            if (range_ascii && range_ascii[0]) {
                tx += ui_measure_mixed_text(title_zh, 1) + 5;
            }
        }
        if (range_ascii && range_ascii[0]) {
            ui_draw_mixed_text_row(row, y, tx, 15, range_ascii, 1, FC_GOLD_HI, 255);
        }
    }

    // Crisp pixel speaker + 3 curved sound-wave arcs (x=142..158, y=19..27)
    if (y >= 19 && y <= 27) {
        static const char *const spk_rows[9] = {
            ".....XX",
            "....XXX",
            "XXXXXXX",
            "XXXXXXX",
            "XXXXXXX",
            "XXXXXXX",
            "XXXXXXX",
            "....XXX",
            ".....XX",
        };
        const int ly = y - 19;
        const char *sr = spk_rows[ly];
        for (int sx = 0; sx < 7; ++sx) {
            if (sr[sx] == 'X') ui_put_px(row, 142 + sx, white, 255);
        }

        if (volume_pct == 0u) {
            // Clear muted X in gold beside the speaker cone (x=152..158, y=20..26).
            if (y >= 20 && y <= 26) {
                int d = abs(y - 23);
                ui_put_px(row, 155 - d, FC_GOLD_HI, 255);
                ui_put_px(row, 155 + d, FC_GOLD_HI, 255);
                if (d > 0) {
                    ui_put_px(row, 154 - d, FC_GOLD_HI, 255);
                    ui_put_px(row, 156 + d, FC_GOLD_HI, 255);
                }
            }
        } else {
            rgb_t w1 = white;
            rgb_t w2 = (volume_pct >= 40u) ? white : dim_color;
            rgb_t w3 = (volume_pct >= 75u) ? white : dim_color;
            // Wave 1 (y=21..25)
            if (y == 21 || y == 25) ui_put_px(row, 151, w1, 255);
            else if (y >= 22 && y <= 24) ui_put_px(row, 152, w1, 255);
            // Wave 2 (y=20..26)
            if (y == 20 || y == 26) ui_put_px(row, 153, w2, 255);
            else if (y == 21 || y == 25) ui_put_px(row, 154, w2, 255);
            else if (y >= 22 && y <= 24) ui_put_px(row, 155, w2, 255);
            // Wave 3 (y=19..27)
            if (y == 19 || y == 27) ui_put_px(row, 156, w3, 255);
            else if (y == 20 || y == 26) ui_put_px(row, 157, w3, 255);
            else if (y >= 21 && y <= 25) ui_put_px(row, 158, w3, 255);
        }
    }

    // Battery icon (x=168..187, y=18..28) with low-battery (<=15%) gold alert
    const bool low_batt = (battery_pct >= 0 && battery_pct <= 15);
    const rgb_t batt_fg = low_batt ? FC_GOLD_HI : white;
    if (y >= 18 && y <= 28) {
        int bx0 = 168, bx1 = 187, by0 = 18, by1 = 28;
        if (y == by0 || y == by1) {
            ui_draw_hline(row, bx0, bx1, batt_fg, 255);
        } else {
            ui_put_px(row, bx0, batt_fg, 255);
            ui_put_px(row, bx1, batt_fg, 255);
            if (y >= 21 && y <= 25) {
                ui_put_px(row, bx1 + 1, batt_fg, 255);
                ui_put_px(row, bx1 + 2, batt_fg, 255);
            }
            if (battery_pct >= 0 && y >= by0 + 2 && y <= by1 - 2) {
                int fw = (battery_pct * 15 + 50) / 100;
                if (fw < 1 && battery_pct > 0) fw = 1;
                if (fw > 15) fw = 15;
                rgb_t fc = (battery_pct <= 20) ? FC_GOLD_HI :
                           (battery_pct <= 45) ? FC_GOLD : FC_MINT_BRIGHT;
                ui_draw_hline(row, bx0 + 2, bx0 + 2 + fw, fc, 255);
            }
        }
    }

    // Battery percentage (x=193..217)
    if (y >= 15 && y <= 31) {
        if (battery_pct >= 0 && battery_pct <= 100) {
            char bat_buf[4];
            fmt_u8_dec((uint8_t)battery_pct, bat_buf);
            ui_draw_mixed_text_row(row, y, 193, 15, bat_buf, 1, batt_fg, 255);
        } else {
            ui_draw_mixed_text_row(row, y, 193, 15, "--", 1, FC_GOLD_HI, 220);
        }
    }
}

static void draw_str_sprite_row(rgb_t *row, int y, const char *const *rows,
                                int rows_h, int rows_w, int x0, int y0,
                                rgb_t color, int scale) {
    int ly = y - y0;
    if (ly < 0 || ly >= rows_h * scale) return;
    const char *line = rows[ly / scale];
    for (int sx = 0; sx < rows_w; ++sx) {
        if (line[sx] != 'X') continue;
        for (int ox = 0; ox < scale; ++ox) {
            ui_put_px(row, x0 + sx * scale + ox, color, 255);
        }
    }
}

void ui_draw_star9_row(rgb_t *row, int y, int x0, int y0, rgb_t color, int scale) {
    draw_str_sprite_row(row, y, s_star9_rows, 9, 9, x0, y0, color, scale);
}

void ui_draw_sparkle5_row(rgb_t *row, int y, int x0, int y0, rgb_t color, int scale) {
    draw_str_sprite_row(row, y, s_sparkle5_rows, 5, 5, x0, y0, color, scale);
}

void ui_draw_triangle_cursor_row(rgb_t *row, int y, int tip_x, int cy,
                                 bool points_right, rgb_t color, int half_h) {
    int ady = abs(y - cy);
    if (ady > half_h) return;
    int span = half_h - ady;
    if (points_right) ui_draw_hline(row, tip_x - span, tip_x, color, 255);
    else              ui_draw_hline(row, tip_x, tip_x + span, color, 255);
}

void ui_draw_pixel_12_row(rgb_t *row, int y, int cx, int cy, rgb_t color, int scale,
                          int ox, int oy) {
    int gw = 5 * scale;
    int gap = 2 * scale;
    int total_w = gw * 2 + gap;
    int gh = 7 * scale;
    int sx = cx - total_w / 2 + ox;
    int sy = cy - gh / 2 + oy;
    draw_str_sprite_row(row, y, s_px_digit_1, 7, 5, sx, sy, color, scale);
    draw_str_sprite_row(row, y, s_px_digit_2, 7, 5, sx + gw + gap, sy, color, scale);
}

void ui_draw_mic_icon_row(rgb_t *row, int y, int x0, int y0, rgb_t color) {
    draw_str_sprite_row(row, y, s_mic_icon_rows, 10, 7, x0, y0, color, 1);
}

bool ui_row_visible_span(int y, int *out_x1, int *out_x2) {
    if (y < 0 || y >= UI_SCREEN_H) return false;
    int inset = 0;
    if (y < UI_BEZEL_R) {
        inset = s_bezel_inset[y];
    } else if (y >= UI_SCREEN_H - UI_BEZEL_R) {
        inset = s_bezel_inset[UI_SCREEN_H - 1 - y];
    }
    *out_x1 = inset;
    *out_x2 = UI_SCREEN_W - 1 - inset;
    return *out_x1 <= *out_x2;
}

void ui_pack_row_with_bezel_mask(const rgb_t *row, int vx1, int vx2,
                                 uint16_t *out_row, bool swap_bytes) {
    for (int x = 0; x < vx1; ++x) out_row[x] = 0u;
    if (swap_bytes) {
        for (int x = vx1; x <= vx2; ++x) {
            out_row[x] = ui_bswap16(ui_rgb565(row[x].r, row[x].g, row[x].b));
        }
    } else {
        for (int x = vx1; x <= vx2; ++x) {
            out_row[x] = ui_rgb565(row[x].r, row[x].g, row[x].b);
        }
    }
    for (int x = vx2 + 1; x < UI_SCREEN_W; ++x) out_row[x] = 0u;
}

int ui_measure_mixed_text(const char *s, int ascii_scale) {
    int w = 0;
    const char *p = s;
    while (p && *p) {
        uint32_t cp = zh_utf8_next(&p);
        if (cp == 0u) break;
        w += (cp < 0x80u) ? (8 * ascii_scale) : (int)ZH_FONT_SIZE;
    }
    return w;
}

void ui_draw_mixed_text_row(rgb_t *row, int y, int start_x, int start_y,
                            const char *s, int ascii_scale, rgb_t color, uint8_t alpha) {
    if (alpha == 0u || !s) return;
    int cur_x = start_x;
    const char *p = s;
    while (*p) {
        uint32_t cp = zh_utf8_next(&p);
        if (cp == 0u) break;
        if (cp < 0x80u) {
            int glyph_h = (int)ASCII_FONT_H * ascii_scale;
            int gy_off = (ascii_scale == 1) ? 2 : 0;
            int local_y = y - (start_y + gy_off);
            if (local_y >= 0 && local_y < glyph_h) {
                const uint8_t *bm = ascii_font_find((char)cp);
                uint8_t bits = bm[local_y / ascii_scale];
                for (int cx = 0; cx < 8; ++cx) {
                    if (bits & (0x80u >> cx)) {
                        for (int sx = 0; sx < ascii_scale; ++sx) {
                            ui_put_px(row, cur_x + cx * ascii_scale + sx, color, alpha);
                        }
                    }
                }
            }
            cur_x += 8 * ascii_scale;
        } else {
            int local_y = y - start_y;
            if (local_y >= 0 && local_y < (int)ZH_FONT_SIZE) {
                const uint8_t *bm = zh_font_find(cp);
                if (bm) {
                    const uint8_t *row_bytes = bm + local_y * 8;
                    for (int cx = 0; cx < (int)ZH_FONT_SIZE; ++cx) {
                        uint8_t packed = row_bytes[cx >> 1];
                        uint8_t a4 = (cx & 1) ? (packed & 0x0Fu) : (packed >> 4);
                        if (a4 > 0u) {
                            uint8_t pa = (uint8_t)(((uint32_t)a4 * alpha) / 15u);
                            ui_put_px(row, cur_x + cx, color, pa);
                        }
                    }
                }
            }
            cur_x += (int)ZH_FONT_SIZE;
        }
    }
}

static inline void stamp_span(uint8_t *mask_row, int dx, int s0, int s1, int dw,
                              int clip_lx, int clip_rx, uint8_t val, uint8_t only_if) {
    if (s0 < 0) s0 = 0;
    if (s1 > dw) s1 = dw;
    if (s0 > s1) return;
    int x0 = dx + s0;
    int x1 = dx + s1;
    if (x0 < clip_lx) x0 = clip_lx;
    if (x1 > clip_rx) x1 = clip_rx;
    if (x0 > x1) return;
    if (only_if == 0u) {
        for (int x = x0; x <= x1; ++x) mask_row[x] = val;
    } else {
        for (int x = x0; x <= x1; ++x) {
            if (mask_row[x] == only_if) mask_row[x] = val;
        }
    }
}

static void stamp_seg_row(uint8_t *mask_row, int digit, int y, int dx, int dy,
                          int dw, int dh, int ht, int gap,
                          int clip_lx, int clip_rx, uint8_t val, uint8_t only_if) {
    if (digit < 0 || digit > 9) return;
    int ly = y - dy;
    if (ly < 0 || ly > dh) return;

    uint8_t mask = s_seg_masks[digit];
    int ym_top = ht, ym_mid = dh / 2, ym_bot = dh - 1 - ht;
    int xm_l = ht, xm_r = dw - 1 - ht;

    if (mask & 0x01) {
        int ady = abs(ly - ym_top);
        if (ady <= ht) stamp_span(mask_row, dx, xm_l + gap + ady, xm_r - gap - ady, dw, clip_lx, clip_rx, val, only_if);
    }
    if (mask & 0x08) {
        int ady = abs(ly - ym_bot);
        if (ady <= ht) stamp_span(mask_row, dx, xm_l + gap + ady, xm_r - gap - ady, dw, clip_lx, clip_rx, val, only_if);
    }
    if (mask & 0x40) {
        int ady = abs(ly - ym_mid);
        if (ady <= ht) stamp_span(mask_row, dx, xm_l + gap + ady, xm_r - gap - ady, dw, clip_lx, clip_rx, val, only_if);
    }
    if (mask & 0x20) {
        int ty = ym_top + gap, by = ym_mid - gap;
        int lim = ht;
        if (ly - ty < lim) lim = ly - ty;
        if (by - ly < lim) lim = by - ly;
        if (lim >= 0) stamp_span(mask_row, dx, xm_l - lim, xm_l + lim, dw, clip_lx, clip_rx, val, only_if);
    }
    if (mask & 0x02) {
        int ty = ym_top + gap, by = ym_mid - gap;
        int lim = ht;
        if (ly - ty < lim) lim = ly - ty;
        if (by - ly < lim) lim = by - ly;
        if (lim >= 0) stamp_span(mask_row, dx, xm_r - lim, xm_r + lim, dw, clip_lx, clip_rx, val, only_if);
    }
    if (mask & 0x10) {
        int ty = ym_mid + gap, by = ym_bot - gap;
        int lim = ht;
        if (ly - ty < lim) lim = ly - ty;
        if (by - ly < lim) lim = by - ly;
        if (lim >= 0) stamp_span(mask_row, dx, xm_l - lim, xm_l + lim, dw, clip_lx, clip_rx, val, only_if);
    }
    if (mask & 0x04) {
        int ty = ym_mid + gap, by = ym_bot - gap;
        int lim = ht;
        if (ly - ty < lim) lim = ly - ty;
        if (by - ly < lim) lim = by - ly;
        if (lim >= 0) stamp_span(mask_row, dx, xm_r - lim, xm_r + lim, dw, clip_lx, clip_rx, val, only_if);
    }
}

void ui_draw_hero_seg_number_row(rgb_t *row, int y, int value, int center_x, int center_y,
                                 int dw, int dh, int ht, int gap, int spacing,
                                 rgb_t fill, rgb_t shadow, int sh_ox, int sh_oy,
                                 bool with_glint, rgb_t glint_c, float alpha_f,
                                 int shift_x, int clip_x0, int clip_x1, int clip_y0, int clip_y1) {
    if (y < clip_y0 || y > clip_y1 || alpha_f <= 0.04f) return;
    if (alpha_f > 1.0f) alpha_f = 1.0f;
    uint8_t a = (uint8_t)(alpha_f * 255.0f + 0.5f);

    const int dy = center_y - dh / 2;
    if (y < dy - 2 || y > dy + dh + sh_oy + 2) return;

    int digits[2];
    int n_digits = 0;
    if (value >= 10) {
        digits[0] = (value / 10) % 10;
        digits[1] = value % 10;
        n_digits = 2;
    } else {
        digits[0] = value % 10;
        n_digits = 1;
    }

    int total_w = n_digits * dw + (n_digits - 1) * spacing;
    int start_x = center_x - total_w / 2 + shift_x;
    int lx = start_x - 2;
    int rx = start_x + total_w + sh_ox + 2;
    if (clip_x0 < 0) clip_x0 = 0;
    if (clip_x1 >= UI_SCREEN_W) clip_x1 = UI_SCREEN_W - 1;
    if (lx < clip_x0) lx = clip_x0;
    if (rx > clip_x1) rx = clip_x1;
    if (lx > rx) return;

    uint8_t mask_row[UI_SCREEN_W];
    memset(mask_row + lx, 0, (size_t)(rx - lx + 1));

    if (sh_ox || sh_oy) {
        for (int i = 0; i < n_digits; ++i) {
            int dx = start_x + i * (dw + spacing);
            stamp_seg_row(mask_row, digits[i], y, dx + sh_ox, dy + sh_oy,
                          dw, dh, ht, gap, lx, rx, 1u, 0u);
        }
    }
    for (int i = 0; i < n_digits; ++i) {
        int dx = start_x + i * (dw + spacing);
        stamp_seg_row(mask_row, digits[i], y, dx, dy,
                      dw, dh, ht, gap, lx, rx, 2u, 0u);
        if (with_glint) {
            // Algebraically identical to original eval_seg(d, x+1, y+1, dx, dy, ...).
            stamp_seg_row(mask_row, digits[i], y + 1, dx - 1, dy,
                          dw, dh, ht > 2 ? 1 : 0, gap + 3, lx, rx, 3u, 2u);
        }
    }

    if (a == 255u) {
        for (int x = lx; x <= rx; ++x) {
            uint8_t m = mask_row[x];
            if (m == 2u) row[x] = fill;
            else if (m == 3u) row[x] = glint_c;
            else if (m == 1u) row[x] = shadow;
        }
    } else {
        for (int x = lx; x <= rx; ++x) {
            uint8_t m = mask_row[x];
            if (m == 2u) row[x] = ui_blend_rgb(row[x], fill, a);
            else if (m == 3u) row[x] = ui_blend_rgb(row[x], glint_c, a);
            else if (m == 1u) row[x] = ui_blend_rgb(row[x], shadow, a);
        }
    }
}

void ui_draw_volume_osd_row(rgb_t *row, int y, uint8_t volume_pct, uint8_t alpha, rgb_t accent) {
    if (alpha <= 10u || y < 44 || y > 75) return;
    char buf[32];
    if (volume_pct == 0u) {
        strcpy(buf, "静音");
    } else {
        char nb[4];
        fmt_u8_dec(volume_pct, nb);
        strcpy(buf, "音量 ");
        strcat(buf, nb);
        strcat(buf, "%");
    }

    int ow = ui_measure_mixed_text(buf, 1) + 24;
    int ox0 = 120 - ow / 2;
    int ox1 = ox0 + ow - 1;
    ui_draw_card_row(row, y, ox0, 45, ox1, 70, 6, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
    if (y >= 50 && y <= 66) {
        ui_put_px(row, ox0 + 7, accent, 255);
        ui_put_px(row, ox0 + 8, accent, 255);
        ui_draw_mixed_text_row(row, y, ox0 + 13, 49, buf, 1, FC_INK, 255);
    }
}

void ui_draw_exit_hold_row(rgb_t *row, int y, float progress_0_to_1) {
    if (progress_0_to_1 <= 0.0f || y < 44 || y > 81) return;
    if (progress_0_to_1 > 1.0f) progress_0_to_1 = 1.0f;

    int bx0 = 42, bx1 = 198, by0 = 45, by1 = 76;
    ui_draw_card_row(row, y, bx0, by0, bx1, by1, 8, 2, FC_PAPER, FC_INK, true, 3, 3, FC_INK);
    const char *lbl = "返回首页";
    int lw = ui_measure_mixed_text(lbl, 1);
    ui_draw_mixed_text_row(row, y, 120 - lw / 2, by0 + 4, lbl, 1, FC_INK, 255);

    int px0 = 56, px1 = 184, py0 = 67, py1 = 72;
    if (y >= py0 && y <= py1) {
        if (y == py0 || y == py1) {
            ui_draw_hline(row, px0, px1, FC_INK, 255);
        } else {
            ui_draw_hline(row, px0, px1, FC_CREAM, 255);
            ui_put_px(row, px0, FC_INK, 255);
            ui_put_px(row, px1, FC_INK, 255);
            int span = px1 - px0 - 2;
            int fill = (int)((float)span * progress_0_to_1 + 0.5f);
            if (fill > 0) ui_draw_hline(row, px0 + 1, px0 + fill, FC_GOLD, 255);
        }
    }
}
