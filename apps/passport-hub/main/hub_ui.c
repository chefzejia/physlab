#include "hub_ui.h"
#include "hub_core.h"
#include "ui_gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void draw_monopoly_emblem_row(rgb_t *row, int y) {
    // Recessed toy-console screen (x=62..178, y=74..138) with bold pixel gold "12".
    const int fx0 = 62, fy0 = 74, fx1 = 178, fy1 = 138;
    if (y < fy0 || y > fy1) return;
    ui_draw_card_row(row, y, fx0, fy0, fx1, fy1, 8, 2,
                     FC_NAVY_SCREEN, FC_INK, false, 0, 0, FC_INK);
    ui_draw_pixel_12_row(row, y, 120, 106, mk_rgb(168, 108, 0), 5, 2, 2);
    ui_draw_pixel_12_row(row, y, 120, 106, FC_GOLD, 5, 0, 0);
    // Subtle top sparkle
    ui_draw_sparkle5_row(row, y, 162, 82, FC_GOLD_HI, 1);
}

static void draw_order_emblem_row(rgb_t *row, int y) {
    // Recessed toy-console screen (x=62..178, y=74..138) with 3 stepped draw cards.
    const int fx0 = 62, fy0 = 74, fx1 = 178, fy1 = 138;
    if (y < fy0 || y > fy1) return;
    ui_draw_card_row(row, y, fx0, fy0, fx1, fy1, 8, 2,
                     FC_NAVY_SCREEN, FC_INK, false, 0, 0, FC_INK);
    // Back card 3 (right, slightly lower)
    ui_draw_card_row(row, y, 134, 92, 168, 128, 5, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
    if (y >= 102 && y <= 118) {
        ui_draw_mixed_text_row(row, y, 148, 102, "3", 1, FC_SLATE_INK, 255);
    }
    // Middle card 2 (left, slightly lower)
    ui_draw_card_row(row, y, 72, 92, 106, 128, 5, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
    if (y >= 102 && y <= 118) {
        ui_draw_mixed_text_row(row, y, 84, 102, "2", 1, FC_BLUE, 255);
    }
    // Front card 1 (center, elevated gold hero card)
    ui_draw_card_row(row, y, 101, 82, 139, 124, 6, 2, FC_GOLD, FC_INK, true, 2, 2, FC_INK);
    if (y >= 95 && y <= 111) {
        ui_draw_mixed_text_row(row, y, 116, 95, "1", 1, FC_INK, 255);
    }
    ui_draw_sparkle5_row(row, y, 154, 79, FC_GOLD_HI, 1);
}

static void draw_diag_emblem_row(rgb_t *row, int y) {
    // Recessed toy-console scope screen (x=62..178, y=74..138).
    const int fx0 = 62, fy0 = 74, fx1 = 178, fy1 = 138;
    if (y < fy0 || y > fy1) return;
    ui_draw_card_row(row, y, fx0, fy0, fx1, fy1, 8, 2,
                     FC_NAVY_SCREEN, FC_INK, false, 0, 0, FC_INK);
    if (y == 94 || y == 116) {
        ui_draw_hline(row, fx0 + 6, fx1 - 6, mk_rgb(48, 66, 90), 255);
    }
    if (y >= 84 && y <= 126) {
        for (int x = 74; x <= 166; ++x) {
            int dx = x - 120;
            int wy = 105;
            if (dx >= -26 && dx < -18) wy = 105 - (dx + 26);
            else if (dx >= -18 && dx < -12) wy = 97 + (dx + 18) * 3;
            else if (dx >= -12 && dx < -4)  wy = 115 - (dx + 12) * 4;
            else if (dx >= -4 && dx < 4)    wy = 83 + (dx + 4) * 5;
            else if (dx >= 4 && dx < 12)    wy = 123 - (dx - 4) * 2;
            else if (dx >= 12 && dx < 20)   wy = 107 - (dx - 12) / 2;
            int dy = abs(y - wy);
            if (dy == 0) ui_put_px(row, x, mk_rgb(225, 255, 238), 255);
            else if (dy == 1) ui_put_px(row, x, FC_MINT_BRIGHT, 255);
        }
    }
    // 3 tiny key color bars (UP / DOWN / OK)
    if (y >= 127 && y <= 131) {
        ui_draw_hline(row, 82, 98, FC_BLUE, 255);
        ui_draw_hline(row, 112, 128, FC_RED, 255);
        ui_draw_hline(row, 142, 158, FC_GOLD, 255);
    }
}

void hub_ui_render_home_strip(uint8_t selected_idx, const hub_render_ctx_t *rctx,
                              int y0, int y1, uint16_t *dst, bool swap_bytes) {
    if (y0 < 0) y0 = 0;
    if (y1 > UI_SCREEN_H) y1 = UI_SCREEN_H;

    const physlab_applet_t *app = hub_get_applet(selected_idx);
    const applet_icon_kind_t icon = app->icon_kind;
    rgb_t header_c = FC_RED;
    rgb_t header_dk = FC_RED_DARK;
    if (icon == APPLET_ICON_ORDER) {
        header_c = FC_BLUE;
        header_dk = FC_BLUE_DK;
    } else if (icon == APPLET_ICON_DIAG) {
        header_c = FC_EMERALD;
        header_dk = FC_EMERALD_DK;
    }

    rgb_t row[UI_SCREEN_W];

    for (int y = y0; y < y1; ++y) {
        int vx_l = 0, vx_r = -1;
        uint16_t *out_row = dst + (y - y0) * UI_SCREEN_W;
        if (!ui_row_visible_span(y, &vx_l, &vx_r)) {
            memset(out_row, 0, UI_SCREEN_W * sizeof(uint16_t));
            continue;
        }

        ui_fill_cream_bg_row(row, y);

        // Top Famicom header bar
        ui_draw_header_bar_row(row, y, header_c, header_dk,
                               "首页", "", FC_GOLD,
                               rctx->volume_pct, rctx->telemetry.battery_pct);

        // Tactile white-cream hero card (NO redundant 01/02 or category jargon)
        const int cx0 = 14, cy0 = 54, cx1 = 223, cy1 = 226;
        ui_draw_card_row(row, y, cx0, cy0, cx1, cy1, 12, 2,
                         FC_PAPER, FC_INK, true, 3, 3, FC_INK);

        if (y >= cy0 && y <= cy1) {
            if (icon == APPLET_ICON_DIAG)       draw_diag_emblem_row(row, y);
            else if (icon == APPLET_ICON_ORDER) draw_order_emblem_row(row, y);
            else                                draw_monopoly_emblem_row(row, y);

            // Side browse triangle cursors
            ui_draw_triangle_cursor_row(row, y, 36, 106, false, header_c, 6);
            ui_draw_triangle_cursor_row(row, y, 201, 106, true, header_c, 6);

            // Bold charcoal title
            if (y >= 154 && y <= 172) {
                int tw = ui_measure_mixed_text(app->title_zh, 1);
                ui_draw_mixed_text_row(row, y, 118 - tw / 2, 154, app->title_zh, 1, FC_INK, 255);
            }
            // Gold accent bar
            if (y >= 179 && y <= 181) {
                ui_draw_hline(row, 48, 188, FC_GOLD, 255);
            }
            // Clean muted subtitle
            if (y >= 191 && y <= 209) {
                int sw = ui_measure_mixed_text(app->subtitle_zh, 1);
                ui_draw_mixed_text_row(row, y, 118 - sw / 2, 191, app->subtitle_zh, 1, FC_SLATE_INK, 255);
            }
        }

        // Tactile carousel pills (y=238..248)
        if (y >= 238 && y <= 248) {
            const int active_w = 28, idle_w = 14, gap = 8;
            int total_w = 0;
            for (uint8_t i = 0; i < HUB_APPLET_COUNT; ++i) {
                total_w += (i == selected_idx) ? active_w : idle_w;
                if (i + 1u < HUB_APPLET_COUNT) total_w += gap;
            }
            int x = 120 - total_w / 2;
            for (uint8_t i = 0; i < HUB_APPLET_COUNT; ++i) {
                int pw = (i == selected_idx) ? active_w : idle_w;
                rgb_t fc = (i == selected_idx) ? header_c : FC_WARM_GREY;
                ui_draw_card_row(row, y, x, 239, x + pw - 1, 247, 4,
                                 (i == selected_idx) ? 2 : 1, fc, FC_INK, false, 0, 0, FC_INK);
                x += pw + gap;
            }
        }

        // Bottom tactile gold action button safely clear of bottom R=30 corners
        const char *hint = "上下切换 确定进入";
        int hw = ui_measure_mixed_text(hint, 1) + 28;
        int hx0 = 120 - hw / 2 - 1;
        int hx1 = hx0 + hw - 1;
        ui_draw_card_row(row, y, hx0, 263, hx1, 293, 8, 2,
                         FC_GOLD, FC_INK, true, 3, 3, FC_INK);
        if (y >= 270 && y <= 286) {
            ui_draw_mixed_text_row(row, y, hx0 + 14, 270, hint, 1, FC_INK, 255);
        }

        ui_pack_row_with_bezel_mask(row, vx_l, vx_r, out_row, swap_bytes);
    }
}
