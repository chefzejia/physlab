#include "board_diag_app.h"
#include "hub_core.h"
#include "ui_gfx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIAG_PULSE_MS  520u

static void diag_on_enter(void *vctx, hub_host_t *host, uint32_t now_ms) {
    (void)host;
    (void)now_ms;
    board_diag_ctx_t *ctx = (board_diag_ctx_t *)vctx;
    memset(ctx, 0, sizeof(*ctx));
}

static void diag_on_button(void *vctx, hub_host_t *host,
                           const btn_event_t *ev, uint32_t now_ms) {
    board_diag_ctx_t *ctx = (board_diag_ctx_t *)vctx;
    if (ev->id == BTN_ID_OK && ev->type == BTN_EV_PRESS_DOWN) {
        ctx->pulse_active = true;
        ctx->pulse_start_ms = now_ms;
        ctx->pulse_count++;
        host->play_sfx(host->user, SFX_DIAG_SCALE, 1.0f);
    } else if (ev->type == BTN_EV_PRESS_DOWN &&
               (ev->id == BTN_ID_UP || ev->id == BTN_ID_DOWN)) {
        host->adjust_volume(host->user, (ev->id == BTN_ID_UP) ? 1 : -1);
    }
}

static bool diag_on_tick(void *vctx, hub_host_t *host, uint32_t now_ms) {
    (void)host;
    board_diag_ctx_t *ctx = (board_diag_ctx_t *)vctx;
    if (ctx->pulse_active && (now_ms - ctx->pulse_start_ms >= DIAG_PULSE_MS)) {
        ctx->pulse_active = false;
    }
    return true;
}

static void diag_on_exit(void *vctx, hub_host_t *host) {
    (void)vctx;
    (void)host;
}

static const char *key_state_zh(int mv) {
    switch (btn_window_from_mv(mv)) {
        case BTN_ID_UP:   return "上键";
        case BTN_ID_DOWN: return "下键";
        case BTN_ID_OK:   return "确定";
        default:          return "松开";
    }
}

static rgb_t key_pill_fill(int mv) {
    switch (btn_window_from_mv(mv)) {
        case BTN_ID_UP:   return FC_BLUE;
        case BTN_ID_DOWN: return FC_RED;
        case BTN_ID_OK:   return FC_GOLD;
        default:          return FC_CREAM;
    }
}

static rgb_t key_pill_text(int mv) {
    int w = btn_window_from_mv(mv);
    return (w == BTN_ID_UP || w == BTN_ID_DOWN) ? FC_PAPER : FC_INK;
}

static void diag_render_strip(const void *vctx, const hub_render_ctx_t *rctx,
                              int y0, int y1, uint16_t *dst, bool swap_bytes) {
    const board_diag_ctx_t *ctx = (const board_diag_ctx_t *)vctx;
    if (y0 < 0) y0 = 0;
    if (y1 > UI_SCREEN_H) y1 = UI_SCREEN_H;

    int mv = rctx->telemetry.adc_mv;
    const char *k_lbl = (mv < 0) ? "未检测" : key_state_zh(mv);
    rgb_t k_fill = (mv < 0) ? FC_RED : key_pill_fill(mv);
    rgb_t k_txt  = (mv < 0) ? FC_PAPER : key_pill_text(mv);

    float pulse_t = 0.0f;
    if (ctx->pulse_active) {
        uint32_t el = rctx->anim_time_ms - ctx->pulse_start_ms;
        if (el < DIAG_PULSE_MS) pulse_t = 1.0f - (float)el / (float)DIAG_PULSE_MS;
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

        // Top emerald Famicom header
        ui_draw_header_bar_row(row, y, FC_EMERALD, FC_EMERALD_DK,
                               "硬件检测", "", FC_GOLD,
                               rctx->volume_pct, rctx->telemetry.battery_pct);

        // Card 1: Keys (y=49..117)
        ui_draw_card_row(row, y, 14, 49, 223, 115, 8, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
        if (y >= 55 && y <= 75) {
            ui_draw_mixed_text_row(row, y, 24, 57, "按键", 1, FC_INK, 255);
            int sw = ui_measure_mixed_text(k_lbl, 1) + 16;
            int sx1 = 213, sx0 = sx1 - sw;
            ui_draw_card_row(row, y, sx0, 55, sx1, 75, 5, 2, k_fill, FC_INK, false, 0, 0, FC_INK);
            ui_draw_mixed_text_row(row, y, sx0 + 8, 57, k_lbl, 1, k_txt, 255);
        }
        if (y >= 78 && y <= 94) {
            char mv_buf[24];
            if (mv >= 0) snprintf(mv_buf, sizeof(mv_buf), "%d mV", mv);
            else snprintf(mv_buf, sizeof(mv_buf), "-- mV");
            ui_draw_mixed_text_row(row, y, 24, 78, mv_buf, 1, FC_INK, 255);
            ui_draw_mixed_text_row(row, y, 165, 78, "0-3.3V", 1, FC_SLATE_INK, 255);
        }
        if (y >= 98 && y <= 107) {
            const int bx0 = 24, bx1 = 212;
            const int span = bx1 - bx0;
            if (y == 98 || y == 107) {
                ui_draw_hline(row, bx0, bx1, FC_INK, 255);
            } else {
                ui_draw_hline(row, bx0, bx1, FC_CREAM, 255);
                ui_put_px(row, bx0, FC_INK, 255);
                ui_put_px(row, bx1, FC_INK, 255);
                if (mv >= 0) {
                    int clamped = mv > 3300 ? 3300 : mv;
                    int fill = (clamped * (span - 2)) / 3300;
                    if (fill > 0) ui_draw_hline(row, bx0 + 1, bx0 + fill, (btn_window_from_mv(mv) >= 0) ? k_fill : FC_SLATE_INK, 255);
                }
                const int ticks[3] = { 150, 447, 1900 };
                for (int i = 0; i < 3; ++i) {
                    int tx = bx0 + (ticks[i] * span) / 3300;
                    ui_put_px(row, tx, FC_INK, 255);
                }
            }
        }

        // Card 2: Battery (y=123..165)
        ui_draw_card_row(row, y, 14, 123, 223, 163, 8, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
        if (y >= 129 && y <= 147) {
            int bp = rctx->telemetry.battery_pct;
            int bm = rctx->telemetry.battery_mv;
            ui_draw_mixed_text_row(row, y, 24, 129, "电池", 1, FC_INK, 255);
            char bbuf[32];
            if (bp >= 0 && bm >= 0) {
                int v_int = bm / 1000;
                int v_dec = (bm % 1000) / 10;
                snprintf(bbuf, sizeof(bbuf), "%d%% %d.%02dV", bp, v_int, v_dec);
            } else if (bp >= 0) {
                snprintf(bbuf, sizeof(bbuf), "%d%%", bp);
            } else {
                snprintf(bbuf, sizeof(bbuf), "未检测");
            }
            int bw = ui_measure_mixed_text(bbuf, 1);
            ui_draw_mixed_text_row(row, y, 213 - bw, 129, bbuf, 1,
                                   (bp >= 0) ? FC_INK : FC_SLATE_INK, 255);
        }
        if (y >= 149 && y <= 156) {
            const int bx0 = 24, bx1 = 212;
            int bp = rctx->telemetry.battery_pct;
            rgb_t bcol = (bp <= 20) ? FC_RED : (bp <= 45) ? FC_GOLD : FC_EMERALD;
            if (y == 149 || y == 156) {
                ui_draw_hline(row, bx0, bx1, FC_INK, 255);
            } else {
                ui_draw_hline(row, bx0, bx1, FC_CREAM, 255);
                ui_put_px(row, bx0, FC_INK, 255);
                ui_put_px(row, bx1, FC_INK, 255);
                if (bp > 0) {
                    int fill = (bp * (bx1 - bx0 - 2)) / 100;
                    if (fill > 0) ui_draw_hline(row, bx0 + 1, bx0 + fill, bcol, 255);
                }
            }
        }

        // Card 3: Speaker (y=171..215)
        ui_draw_card_row(row, y, 14, 171, 223, 213, 8, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
        if (y >= 177 && y <= 194) {
            ui_draw_mixed_text_row(row, y, 24, 177, "喇叭", 1, FC_INK, 255);
            char vbuf[28];
            if (rctx->volume_pct == 0u) snprintf(vbuf, sizeof(vbuf), "静音");
            else snprintf(vbuf, sizeof(vbuf), "音量 %u%%", (unsigned)rctx->volume_pct);
            int vw = ui_measure_mixed_text(vbuf, 1);
            ui_draw_mixed_text_row(row, y, 213 - vw, 177, vbuf, 1, FC_INK, 255);
        }
        if (y >= 195 && y <= 209) {
            ui_draw_mixed_text_row(row, y, 24, 194, "按确定试音", 1,
                                   (pulse_t > 0.05f) ? FC_BLUE : FC_SLATE_INK, 255);
            for (int b = 0; b < 8; ++b) {
                int bx = 132 + b * 10;
                float wave = 0.2f + 0.8f * fabsf(sinf((float)b * 0.85f + pulse_t * 14.0f)) * pulse_t;
                int bh = 3 + (int)(wave * 10.0f);
                int top = 208 - bh;
                rgb_t bc = (pulse_t > 0.05f) ? ((b & 1) ? FC_BLUE : FC_EMERALD) : FC_WARM_GREY;
                if (y >= top && y <= 208) {
                    ui_draw_hline(row, bx, bx + 6, bc, 255);
                }
            }
        }

        // Card 4: Screen color polarity check (y=221..265)
        ui_draw_card_row(row, y, 14, 221, 223, 263, 8, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
        if (y >= 226 && y <= 242) {
            ui_draw_mixed_text_row(row, y, 24, 226, "屏幕", 1, FC_INK, 255);
            const char *clbls[4] = { "红", "绿", "蓝", "白" };
            for (int s = 0; s < 4; ++s) {
                // Directly centered over each swatch (72..104, 108..140, 144..176, 180..212)
                int cx = 88 + s * 36;
                ui_draw_mixed_text_row(row, y, cx - 8, 226, clbls[s], 1, FC_SLATE_INK, 255);
            }
        }
        if (y >= 245 && y <= 257) {
            const rgb_t swatches[4] = {
                {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}
            };
            for (int s = 0; s < 4; ++s) {
                int sx0 = 72 + s * 36;
                int sx1 = sx0 + 32;
                if (y == 245 || y == 257) {
                    ui_draw_hline(row, sx0, sx1, FC_INK, 255);
                } else {
                    ui_put_px(row, sx0, FC_INK, 255);
                    ui_put_px(row, sx1, FC_INK, 255);
                    ui_draw_hline(row, sx0 + 1, sx1 - 1, swatches[s], 255);
                }
            }
        }

        // Footer hint safely inside R=30 corners
        if (y >= 274 && y <= 292) {
            const char *ft = "上下调音量 长按确定返回";
            int fw = ui_measure_mixed_text(ft, 1);
            ui_draw_mixed_text_row(row, y, 120 - fw / 2, 274, ft, 1, FC_SLATE_INK, 255);
        }

        // Overlays
        if (rctx->exit_hold_progress > 0.0f) {
            ui_draw_exit_hold_row(row, y, rctx->exit_hold_progress);
        } else if (rctx->osd_vol_alpha > 10u) {
            ui_draw_volume_osd_row(row, y, rctx->volume_pct, rctx->osd_vol_alpha, FC_EMERALD);
        }

        ui_pack_row_with_bezel_mask(row, vx_l, vx_r, out_row, swap_bytes);
    }
}

const physlab_applet_t g_applet_board_diag = {
    .id           = "board_diag",
    .title_zh     = "硬件检测",
    .subtitle_zh  = "按键 电池 音量",
    .category_zh  = "",
    .accent_r     = 34,
    .accent_g     = 158,
    .accent_b     = 94,
    .icon_kind    = APPLET_ICON_DIAG,
    .on_enter     = diag_on_enter,
    .on_button    = diag_on_button,
    .on_tick      = diag_on_tick,
    .render_strip = diag_render_strip,
    .on_exit      = diag_on_exit,
};
