// Shared pure C Famicom/GBA cream-card RGB565 rendering primitives and widgets.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UI_SCREEN_W   240
#define UI_SCREEN_H   320
#define UI_BEZEL_R    30

typedef struct {
    uint8_t r, g, b;
} rgb_t;

static inline rgb_t mk_rgb(uint8_t r, uint8_t g, uint8_t b) {
    rgb_t c = { r, g, b };
    return c;
}

// Famicom / GBA tactile color palette (single source of truth).
#define FC_CREAM       mk_rgb(244, 239, 226) // #F4EFE2 warm paper background
#define FC_CREAM_DOT   mk_rgb(229, 220, 199) // #E5DCC7 subtle printed paper dot
#define FC_PAPER       mk_rgb(255, 253, 246) // #FFFDF6 card face ivory white
#define FC_IVORY_DRUM  mk_rgb(250, 245, 232) // #FAF5E8 mechanical drum interior
#define FC_DRUM_SHADE  mk_rgb(232, 222, 200) // #E8DEC8 Bayer halftone drum shade
#define FC_WARM_GREY   mk_rgb(207, 197, 173) // #CFC5AD soft warm shadow / inactive pill
#define FC_SLATE_INK   mk_rgb(92, 96, 108)   // #5C606C muted caption text
#define FC_INK         mk_rgb(30, 32, 40)    // #1E2028 crisp charcoal outline & text
#define FC_RED         mk_rgb(217, 56, 50)   // #D93832 Famicom crimson
#define FC_RED_DARK    mk_rgb(158, 38, 35)   // #9E2623 dim bar on crimson header
#define FC_GOLD        mk_rgb(242, 183, 5)   // #F2B705 Mario coin gold
#define FC_GOLD_HI     mk_rgb(255, 228, 122) // #FFE47A crisp gold glint
#define FC_BLUE        mk_rgb(42, 104, 200)  // #2A68C8 cobalt blue
#define FC_BLUE_DK     mk_rgb(26, 68, 138)   // #1A448A dim bar on cobalt header
#define FC_EMERALD     mk_rgb(34, 158, 94)   // #229E5E emerald utility header
#define FC_EMERALD_DK  mk_rgb(22, 110, 64)   // #166E40 dim bar on emerald header
#define FC_MINT_BRIGHT mk_rgb(76, 232, 146)  // #4CE892 active bar on dark screen
#define FC_NAVY_SCREEN mk_rgb(36, 44, 62)    // #242C3E recessed toy console screen

static inline uint16_t ui_rgb565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

static inline uint16_t ui_bswap16(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}

void ui_rgb565_to_rgb888(uint16_t px, uint8_t *r, uint8_t *g, uint8_t *b);
rgb_t ui_blend_rgb(rgb_t dst, rgb_t src, uint8_t alpha);
rgb_t ui_lerp_rgb(rgb_t a, rgb_t b, float t);

void ui_put_px(rgb_t *row, int x, rgb_t c, uint8_t alpha);
void ui_draw_hline(rgb_t *row, int x1, int x2, rgb_t c, uint8_t alpha);
void ui_fill_cream_bg_row(rgb_t *row, int y);
void ui_draw_bayer_rect_row(rgb_t *row, int y, int x0, int y0, int x1, int y1,
                            rgb_t color, uint8_t density_16);

// Rounded-pixel tactile card with crisp border and optional solid hard drop shadow.
void ui_draw_card_row(rgb_t *row, int y, int x0, int y0, int x1, int y1,
                      int radius, int border_w, rgb_t fill, rgb_t border,
                      bool with_shadow, int sh_dx, int sh_dy, rgb_t shadow_c);

// Famicom/GBA top header bar (y=0..42) with gold trim + charcoal bottom edge.
void ui_draw_header_bar_row(rgb_t *row, int y, rgb_t bar_color, rgb_t dim_color,
                            const char *title_zh, const char *range_ascii,
                            rgb_t pip_color, uint8_t volume_pct, int8_t battery_pct);

// Crisp pixel sprites & cursors.
void ui_draw_star9_row(rgb_t *row, int y, int x0, int y0, rgb_t color, int scale);
void ui_draw_sparkle5_row(rgb_t *row, int y, int x0, int y0, rgb_t color, int scale);
void ui_draw_triangle_cursor_row(rgb_t *row, int y, int tip_x, int cy,
                                 bool points_right, rgb_t color, int half_h);
void ui_draw_pixel_12_row(rgb_t *row, int y, int cx, int cy, rgb_t color, int scale,
                          int ox, int oy);
// Crisp 7x10 pixel microphone badge for Monopoly drum corner.
void ui_draw_mic_icon_row(rgb_t *row, int y, int x0, int y0, rgb_t color);

// Bezel masking (R=30) & text.
bool ui_row_visible_span(int y, int *out_x1, int *out_x2);
void ui_pack_row_with_bezel_mask(const rgb_t *row, int vx1, int vx2,
                                 uint16_t *out_row, bool swap_bytes);
int ui_measure_mixed_text(const char *s, int ascii_scale);
void ui_draw_mixed_text_row(rgb_t *row, int y, int start_x, int start_y,
                            const char *s, int ascii_scale, rgb_t color, uint8_t alpha);

// Tactile chamfered 7-segment hero number with crisp offset hard shadow & optional glint.
void ui_draw_hero_seg_number_row(rgb_t *row, int y, int value, int center_x, int center_y,
                                 int dw, int dh, int ht, int gap, int spacing,
                                 rgb_t fill, rgb_t shadow, int sh_ox, int sh_oy,
                                 bool with_glint, rgb_t glint_c, float alpha_f,
                                 int shift_x, int clip_x0, int clip_x1, int clip_y0, int clip_y1);

// Shared overlays matching Famicom cream sticker aesthetic.
void ui_draw_volume_osd_row(rgb_t *row, int y, uint8_t volume_pct, uint8_t alpha, rgb_t accent);
void ui_draw_exit_hold_row(rgb_t *row, int y, float progress_0_to_1);

#ifdef __cplusplus
}
#endif
