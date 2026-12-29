#include "order_app.h"
#include "hub_core.h"
#include "ui_gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t clamp_players(uint8_t n) {
    if (n < ORDER_MIN_PLAYERS || n > ORDER_MAX_PLAYERS) return ORDER_DEFAULT_PLAYERS;
    return n;
}

void order_deck_init(uint8_t *deck, uint8_t n) {
    for (uint8_t i = 0; i < n; ++i) {
        deck[i] = (uint8_t)(i + 1u);
    }
}

void order_deck_draw_at(uint8_t *deck, uint8_t n, uint8_t idx, hub_rng_t *rng, uint64_t entropy) {
    if (!deck || !rng || idx >= n) return;
    hub_rng_mix_u64(rng, entropy ^ ((uint64_t)idx << 17) ^ ((uint64_t)n << 33));
    uint32_t rem = (uint32_t)(n - idx);
    uint8_t pick = (uint8_t)(idx + hub_rng_uniform(rng, rem));
    uint8_t tmp = deck[idx];
    deck[idx] = deck[pick];
    deck[pick] = tmp;
}

static void order_on_enter(void *vctx, hub_host_t *host, uint32_t now_ms) {
    order_app_ctx_t *ctx = (order_app_ctx_t *)vctx;
    memset(ctx, 0, sizeof(*ctx));
    ctx->state = ORDER_STATE_SETUP;
    ctx->player_count = clamp_players(host ? host->order_players_pref : ORDER_DEFAULT_PLAYERS);
    ctx->state_enter_ms = now_ms;
    order_deck_init(ctx->deck, ctx->player_count);
}

static void begin_round(order_app_ctx_t *ctx, hub_host_t *host, int64_t entropy_ts, uint32_t now_ms) {
    if (host && host->save_order_players) {
        host->save_order_players(host->user, ctx->player_count);
    }
    if (host && host->rng) {
        hub_rng_mix_u64(host->rng, (uint64_t)entropy_ts ^ ((uint64_t)now_ms << 19));
    }
    order_deck_init(ctx->deck, ctx->player_count);
    ctx->drawn_count = 0u;
    ctx->flip_progress = 0.0f;
    ctx->state = ORDER_STATE_READY;
    ctx->state_enter_ms = now_ms;
    if (host && host->request_redraw) host->request_redraw(host->user);
    if (host && host->play_sfx) host->play_sfx(host->user, SFX_MODE_SWITCH, 1.0f);
}

static void trigger_next_flip(order_app_ctx_t *ctx, hub_host_t *host,
                              int64_t entropy_ts, uint32_t now_ms) {
    order_deck_draw_at(ctx->deck, ctx->player_count, ctx->drawn_count,
                       host->rng, (uint64_t)entropy_ts ^ ((uint64_t)now_ms << 13));
    ctx->state = ORDER_STATE_FLIPPING;
    ctx->state_enter_ms = now_ms;
    ctx->flip_progress = 0.0f;
    if (host->request_redraw) host->request_redraw(host->user);
    host->play_sfx(host->user, SFX_RATCHET_TICK, 0.85f);
}

static void order_on_button(void *vctx, hub_host_t *host,
                            const btn_event_t *ev, uint32_t now_ms) {
    order_app_ctx_t *ctx = (order_app_ctx_t *)vctx;
    if (!ev || !host) return;

    // Strictly deterministic handheld flow: ignore acoustic mic events in all states.
    if (ev->id == BTN_ID_MIC || ev->type == BTN_EV_MIC_TRIGGER) {
        return;
    }

    if (ctx->state == ORDER_STATE_FLIPPING) {
        return;
    }

    // Aborted exit-hold (300..999 ms) must never trigger flip/advance/start.
    if (ev->id == BTN_ID_OK && ev->type == BTN_EV_SHORT_CLICK && host->exit_holding) {
        return;
    }

    switch (ctx->state) {
        case ORDER_STATE_SETUP:
            if (ev->type == BTN_EV_PRESS_DOWN && ev->id == BTN_ID_UP) {
                if (ctx->player_count < ORDER_MAX_PLAYERS) {
                    ctx->player_count++;
                    host->play_sfx(host->user, SFX_UI_CLICK, 0.9f);
                } else {
                    host->play_sfx(host->user, SFX_VOL_STEP, -1.0f);
                }
                if (host->request_redraw) host->request_redraw(host->user);
            } else if (ev->type == BTN_EV_PRESS_DOWN && ev->id == BTN_ID_DOWN) {
                if (ctx->player_count > ORDER_MIN_PLAYERS) {
                    ctx->player_count--;
                    host->play_sfx(host->user, SFX_UI_CLICK, 0.7f);
                } else {
                    host->play_sfx(host->user, SFX_VOL_STEP, -1.0f);
                }
                if (host->request_redraw) host->request_redraw(host->user);
            } else if (ev->type == BTN_EV_SHORT_CLICK && ev->id == BTN_ID_OK) {
                begin_round(ctx, host, ev->timestamp_us, now_ms);
            }
            break;

        case ORDER_STATE_READY:
            // UP/DOWN short-press intentionally blank mid-round.
            if (ev->type == BTN_EV_LONG_PRESS && ev->id == BTN_ID_UP) {
                ctx->state = ORDER_STATE_SETUP;
                ctx->state_enter_ms = now_ms;
                if (host->request_redraw) host->request_redraw(host->user);
                host->play_sfx(host->user, SFX_MODE_SWITCH, 1.0f);
            } else if (ev->type == BTN_EV_SHORT_CLICK && ev->id == BTN_ID_OK) {
                if (now_ms - ctx->state_enter_ms < ORDER_START_GUARD_MS) return;
                trigger_next_flip(ctx, host, ev->timestamp_us, now_ms);
            }
            break;

        case ORDER_STATE_REVEALED:
            // UP/DOWN short-press intentionally blank mid-round.
            if (ev->type == BTN_EV_LONG_PRESS && ev->id == BTN_ID_UP) {
                ctx->state = ORDER_STATE_SETUP;
                ctx->state_enter_ms = now_ms;
                if (host->request_redraw) host->request_redraw(host->user);
                host->play_sfx(host->user, SFX_MODE_SWITCH, 1.0f);
            } else if (ev->type == BTN_EV_SHORT_CLICK && ev->id == BTN_ID_OK) {
                if (now_ms - ctx->state_enter_ms < ORDER_STEP_GUARD_MS) return;
                if (ctx->drawn_count < ctx->player_count) {
                    trigger_next_flip(ctx, host, ev->timestamp_us, now_ms);
                }
            }
            break;

        case ORDER_STATE_DONE:
            if (ev->type == BTN_EV_PRESS_DOWN &&
                (ev->id == BTN_ID_UP || ev->id == BTN_ID_DOWN)) {
                ctx->state = ORDER_STATE_SETUP;
                ctx->state_enter_ms = now_ms;
                if (host->request_redraw) host->request_redraw(host->user);
                host->play_sfx(host->user, SFX_UI_CLICK, 0.8f);
            } else if (ev->type == BTN_EV_SHORT_CLICK && ev->id == BTN_ID_OK) {
                if (now_ms - ctx->state_enter_ms < ORDER_STEP_GUARD_MS) return;
                begin_round(ctx, host, ev->timestamp_us, now_ms);
            }
            break;

        case ORDER_STATE_FLIPPING:
            break;
    }
}

static bool order_on_tick(void *vctx, hub_host_t *host, uint32_t now_ms) {
    order_app_ctx_t *ctx = (order_app_ctx_t *)vctx;
    if (ctx->state != ORDER_STATE_FLIPPING) return false;

    uint32_t elapsed = now_ms - ctx->state_enter_ms;
    if (elapsed >= ORDER_FLIP_MS) {
        uint8_t val = ctx->deck[ctx->drawn_count];
        ctx->drawn_count++;
        ctx->flip_progress = 1.0f;
        ctx->state_enter_ms = now_ms;
        if (ctx->drawn_count >= ctx->player_count) {
            ctx->state = ORDER_STATE_DONE;
            if (host && host->record_roll) host->record_roll(host->user);
            if (host && host->request_redraw) host->request_redraw(host->user);
            if (host && host->play_sfx) host->play_sfx(host->user, SFX_LOCK_JACKPOT, 1.0f);
        } else {
            ctx->state = ORDER_STATE_REVEALED;
            if (host && host->record_roll) host->record_roll(host->user);
            if (host && host->request_redraw) host->request_redraw(host->user);
            if (host && host->play_sfx) {
                sfx_id_t sfx = (val == 1u) ? SFX_LOCK_HIGH : SFX_LOCK_NORMAL;
                host->play_sfx(host->user, sfx, 1.0f);
            }
        }
        return false;
    }

    ctx->flip_progress = (float)elapsed / (float)ORDER_FLIP_MS;
    return true;
}

static void order_on_exit(void *vctx, hub_host_t *host) {
    (void)vctx;
    (void)host;
}

static void draw_pixel_question_row(rgb_t *row, int y, int cx, int cy,
                                    rgb_t color, int scale, int ox, int oy) {
    static const char *const q_bmp[9] = {
        ".XXXXX.",
        "XX...XX",
        ".....XX",
        "....XX.",
        "...XX..",
        "...XX..",
        ".......",
        "...XX..",
        "...XX..",
    };
    const int x0 = cx - (7 * scale) / 2 + ox;
    const int y0 = cy - (9 * scale) / 2 + oy;
    int ly = y - y0;
    if (ly < 0 || ly >= 9 * scale) return;
    const char *sr = q_bmp[ly / scale];
    for (int col = 0; col < 7; ++col) {
        if (sr[col] == 'X') {
            ui_draw_hline(row, x0 + col * scale, x0 + (col + 1) * scale - 1, color, 255);
        }
    }
}

static void draw_card_back_row(rgb_t *row, int y, int x0, int y0, int x1, int y1,
                               bool draw_symbol, int q_scale) {
    if (y < y0 || y > y1 || x1 <= x0) return;
    ui_draw_card_row(row, y, x0, y0, x1, y1, 10, 2,
                     FC_NAVY_SCREEN, FC_INK, true, 3, 3, FC_INK);
    if (x1 - x0 >= 22 && y >= y0 + 7 && y <= y1 - 7) {
        ui_draw_card_row(row, y, x0 + 7, y0 + 7, x1 - 7, y1 - 7, 6, 2,
                         FC_NAVY_SCREEN, FC_GOLD, false, 0, 0, FC_INK);
        if (y >= y0 + 11 && y <= y1 - 11) {
            ui_draw_bayer_rect_row(row, y, x0 + 11, y0 + 11, x1 - 11, y1 - 11,
                                   FC_BLUE_DK, 6);
        }
    }
    if (draw_symbol && x1 - x0 >= 64) {
        int cx = (x0 + x1) / 2;
        int cy = (y0 + y1) / 2;
        draw_pixel_question_row(row, y, cx, cy, FC_INK, q_scale, 2, 2);
        draw_pixel_question_row(row, y, cx, cy, FC_GOLD, q_scale, 0, 0);
    }
}

static void draw_live_slots_row(rgb_t *row, int y, const order_app_ctx_t *ctx) {
    if (y < 186 || y > 249) return;
    const uint8_t n = ctx->player_count;
    const uint8_t drawn = ctx->drawn_count;
    const bool is_done = (ctx->state == ORDER_STATE_DONE);

    if (n <= 6u) {
        const int pw = (n <= 5u) ? 32 : 30;
        const int gap = (n <= 5u) ? 6 : 5;
        const int total_w = (int)n * pw + (int)(n - 1u) * gap;
        const int start_x = 120 - total_w / 2;
        for (uint8_t i = 0; i < n; ++i) {
            int px0 = start_x + (int)i * (pw + gap);
            int px1 = px0 + pw - 1;
            // Tiny player index above card (y=189..200)
            if (y >= 189 && y <= 200) {
                char idx_s[4];
                snprintf(idx_s, sizeof(idx_s), "%u", (unsigned)(i + 1u));
                int iw = ui_measure_mixed_text(idx_s, 1);
                rgb_t ic = (i < drawn) ? FC_INK :
                           (!is_done && i == drawn) ? FC_BLUE : FC_SLATE_INK;
                ui_draw_mixed_text_row(row, y, px0 + (pw - iw) / 2, 189, idx_s, 1, ic, 255);
            }
            // Live slot card (y=204..237)
            if (y >= 204 && y <= 239) {
                bool is_drawn = (i < drawn);
                bool is_latest = (is_drawn && i + 1u == drawn);
                bool is_next = (!is_done && i == drawn);

                rgb_t fill = FC_CREAM;
                rgb_t edge = FC_WARM_GREY;
                int bw = 1;
                bool sh = false;
                rgb_t txt_c = FC_WARM_GREY;
                char cell[4] = "?";

                if (is_drawn) {
                    uint8_t v = ctx->deck[i];
                    snprintf(cell, sizeof(cell), "%u", (unsigned)v);
                    fill = (v == 1u) ? FC_GOLD : FC_PAPER;
                    edge = FC_INK;
                    bw = is_latest ? 2 : 1;
                    sh = true;
                    txt_c = FC_INK;
                } else if (is_next) {
                    fill = FC_CREAM;
                    edge = FC_GOLD;
                    bw = 2;
                    txt_c = FC_INK;
                }
                ui_draw_card_row(row, y, px0, 204, px1, 237, 5, bw,
                                 fill, edge, sh, is_latest ? 2 : 1, is_latest ? 2 : 1, FC_INK);
                if (y >= 215 && y <= 226) {
                    int cw = ui_measure_mixed_text(cell, 1);
                    ui_draw_mixed_text_row(row, y, px0 + (pw - cw) / 2, 215, cell, 1, txt_c, 255);
                }
            }
        }
    } else {
        // 7..12 players: 2 rows x 6 cols, compact rounded live slots (y=188..245).
        const int cols = 6;
        const int pw = 30, ph = 26, gx = 5, gy = 6;
        const int start_x = 120 - (cols * pw + (cols - 1) * gx) / 2;
        for (uint8_t i = 0; i < n; ++i) {
            int r = (int)i / cols;
            int c = (int)i % cols;
            int px0 = start_x + c * (pw + gx);
            int py0 = 188 + r * (ph + gy);
            int px1 = px0 + pw - 1;
            int py1 = py0 + ph - 1;
            if (y < py0 || y > py1 + 2) continue;

            bool is_drawn = (i < drawn);
            bool is_latest = (is_drawn && i + 1u == drawn);
            bool is_next = (!is_done && i == drawn);

            rgb_t fill = FC_CREAM;
            rgb_t edge = FC_WARM_GREY;
            int bw = 1;
            bool sh = false;
            rgb_t txt_c = FC_WARM_GREY;
            char cell[4] = "?";

            if (is_drawn) {
                uint8_t v = ctx->deck[i];
                snprintf(cell, sizeof(cell), "%u", (unsigned)v);
                fill = (v == 1u) ? FC_GOLD : FC_PAPER;
                edge = FC_INK;
                bw = is_latest ? 2 : 1;
                sh = true;
                txt_c = FC_INK;
            } else if (is_next) {
                fill = FC_CREAM;
                edge = FC_GOLD;
                bw = 2;
                txt_c = FC_INK;
            }
            ui_draw_card_row(row, y, px0, py0, px1, py1, 5, bw,
                             fill, edge, sh, is_latest ? 2 : 1, is_latest ? 2 : 1, FC_INK);
            if (y >= py0 + 7 && y <= py0 + 18) {
                int cw = ui_measure_mixed_text(cell, 1);
                ui_draw_mixed_text_row(row, y, px0 + (pw - cw) / 2, py0 + 7, cell, 1, txt_c, 255);
            }
        }
    }
}

static void order_render_strip(const void *vctx, const hub_render_ctx_t *rctx,
                               int y0, int y1, uint16_t *dst, bool swap_bytes) {
    const order_app_ctx_t *ctx = (const order_app_ctx_t *)vctx;
    if (y0 < 0) y0 = 0;
    if (y1 > UI_SCREEN_H) y1 = UI_SCREEN_H;

    char range_buf[16];
    snprintf(range_buf, sizeof(range_buf), "%u人", (unsigned)ctx->player_count);

    const bool is_setup = (ctx->state == ORDER_STATE_SETUP);
    const int cx = 118;
    const int full_hw = 94;
    const int cy  = is_setup ? 122 : 98;
    const int dy0 = is_setup ? 58  : 49;
    const int dy1 = is_setup ? 186 : 147;

    int card_x0 = cx - full_hw;
    int card_x1 = cx + full_hw;
    bool show_back = (ctx->state == ORDER_STATE_READY);
    bool show_face_num = false;
    uint8_t hero_val = ctx->player_count;
    bool is_first_seat = false;
    uint8_t disp_player_idx = 0u;

    if (is_setup) {
        show_face_num = true;
        hero_val = ctx->player_count;
    } else if (ctx->state == ORDER_STATE_FLIPPING) {
        disp_player_idx = ctx->drawn_count;
        hero_val = ctx->deck[ctx->drawn_count];
        is_first_seat = (hero_val == 1u);
        float p = ctx->flip_progress;
        if (p < 0.0f) p = 0.0f;
        if (p > 1.0f) p = 1.0f;
        if (p < 0.5f) {
            int hw = 4 + (int)((float)(full_hw - 4) * (1.0f - 2.0f * p));
            card_x0 = cx - hw;
            card_x1 = cx + hw;
            show_back = true;
        } else {
            int hw = 4 + (int)((float)(full_hw - 4) * (2.0f * p - 1.0f));
            card_x0 = cx - hw;
            card_x1 = cx + hw;
            show_back = false;
            show_face_num = (hw >= 48);
        }
    } else if (ctx->state == ORDER_STATE_REVEALED || ctx->state == ORDER_STATE_DONE) {
        disp_player_idx = (ctx->drawn_count > 0u) ? (uint8_t)(ctx->drawn_count - 1u) : 0u;
        hero_val = ctx->deck[disp_player_idx];
        show_face_num = true;
        is_first_seat = (hero_val == 1u);
    }

    char status_buf[32] = {0};
    char btn_buf[32] = {0};
    rgb_t status_fill = FC_PAPER;
    rgb_t status_txt  = FC_INK;

    if (is_setup) {
        snprintf(status_buf, sizeof(status_buf), "选择人数");
        status_fill = FC_CREAM;
    } else if (ctx->state == ORDER_STATE_READY ||
               (ctx->state == ORDER_STATE_FLIPPING && ctx->flip_progress < 0.5f)) {
        snprintf(status_buf, sizeof(status_buf), "第 %u 位抽签",
                 (unsigned)(ctx->drawn_count + 1u));
        status_fill = FC_PAPER;
        snprintf(btn_buf, sizeof(btn_buf), "按确定翻牌");
    } else if (ctx->state == ORDER_STATE_DONE) {
        snprintf(status_buf, sizeof(status_buf), "第 %u 位  %u 号",
                 (unsigned)(disp_player_idx + 1u), (unsigned)hero_val);
        status_fill = is_first_seat ? FC_GOLD : FC_BLUE;
        status_txt  = is_first_seat ? FC_INK  : FC_PAPER;
        snprintf(btn_buf, sizeof(btn_buf), "确定重抽 上下改人");
    } else {
        snprintf(status_buf, sizeof(status_buf), "第 %u 位  %u 号",
                 (unsigned)(disp_player_idx + 1u), (unsigned)hero_val);
        status_fill = is_first_seat ? FC_GOLD : FC_BLUE;
        status_txt  = is_first_seat ? FC_INK  : FC_PAPER;
        uint8_t next_p = (ctx->state == ORDER_STATE_FLIPPING)
                         ? (uint8_t)(ctx->drawn_count + 2u)
                         : (uint8_t)(ctx->drawn_count + 1u);
        if (next_p <= ctx->player_count) {
            snprintf(btn_buf, sizeof(btn_buf), "按确定抽第 %u 位", (unsigned)next_p);
        } else {
            snprintf(btn_buf, sizeof(btn_buf), "确定重抽 上下改人");
        }
    }

    const int status_w = ui_measure_mixed_text(status_buf, 1) + 26;
    const int sx0 = 120 - status_w / 2;
    const int sx1 = sx0 + status_w - 1;
    const int sy0 = is_setup ? 196 : 154;
    const int sy1 = is_setup ? 223 : 180;

    const int btn_w = btn_buf[0] ? (ui_measure_mixed_text(btn_buf, 1) + 28) : 0;
    const int bx0 = 120 - btn_w / 2;
    const int bx1 = bx0 + btn_w - 1;

    const int seg_dw = is_setup ? 52 : 42;
    const int seg_dh = is_setup ? 80 : 64;
    const int seg_ht = is_setup ? 6  : 5;
    const int seg_sp = is_setup ? 13 : 11;
    const int num_shift_x = (hero_val == 1u) ? (is_setup ? -20 : -16) : 0;

    rgb_t row[UI_SCREEN_W];

    for (int y = y0; y < y1; ++y) {
        int vx_l = 0, vx_r = -1;
        uint16_t *out_row = dst + (y - y0) * UI_SCREEN_W;
        if (!ui_row_visible_span(y, &vx_l, &vx_r)) {
            memset(out_row, 0, UI_SCREEN_W * sizeof(uint16_t));
            continue;
        }

        ui_fill_cream_bg_row(row, y);
        ui_draw_header_bar_row(row, y, FC_BLUE, FC_BLUE_DK,
                               "抽顺位", range_buf, FC_GOLD,
                               rctx->volume_pct, rctx->telemetry.battery_pct);

        // Hero card (spacious in SETUP, compact in live draw views)
        if (show_back) {
            draw_card_back_row(row, y, card_x0, dy0, card_x1, dy1, true, is_setup ? 6 : 5);
        } else {
            rgb_t face_c = is_first_seat ? mk_rgb(255, 250, 224) : FC_PAPER;
            ui_draw_card_row(row, y, card_x0, dy0, card_x1, dy1, 10, 2,
                             face_c, FC_INK, true, 3, 3, FC_INK);
            if (show_face_num && y >= dy0 + 4 && y <= dy1 - 4) {
                rgb_t num_c = is_first_seat ? FC_GOLD : FC_BLUE;
                ui_draw_hero_seg_number_row(row, y, (int)hero_val, cx, cy,
                                            seg_dw, seg_dh, seg_ht, 2, seg_sp,
                                            num_c, FC_INK, 3, 3,
                                            is_first_seat, FC_GOLD_HI, 1.0f,
                                            num_shift_x, card_x0 + 4, card_x1 - 4, dy0 + 4, dy1 - 4);
                if (is_first_seat &&
                    (ctx->state == ORDER_STATE_REVEALED || ctx->state == ORDER_STATE_DONE)) {
                    ui_draw_star9_row(row, y, 32, 60, FC_GOLD, 2);
                    ui_draw_star9_row(row, y, 186, 60, FC_GOLD, 2);
                    ui_draw_sparkle5_row(row, y, 38, 122, FC_RED, 2);
                    ui_draw_sparkle5_row(row, y, 188, 122, FC_BLUE, 2);
                }
                if (is_setup) {
                    rgb_t lc = (ctx->player_count > ORDER_MIN_PLAYERS) ? FC_BLUE : FC_WARM_GREY;
                    rgb_t rc = (ctx->player_count < ORDER_MAX_PLAYERS) ? FC_BLUE : FC_WARM_GREY;
                    ui_draw_triangle_cursor_row(row, y, 38, cy, false, lc, 7);
                    ui_draw_triangle_cursor_row(row, y, 198, cy, true, rc, 7);
                }
            }
        }

        // Status pill
        ui_draw_card_row(row, y, sx0, sy0, sx1, sy1, 6, 2,
                         status_fill, FC_INK, true, 2, 2, FC_INK);
        if (y >= sy0 + 5 && y <= sy0 + 21) {
            ui_draw_mixed_text_row(row, y, sx0 + 13, sy0 + 5, status_buf, 1, status_txt, 255);
        }

        if (is_setup) {
            const char *h1 = "上下调人数";
            const char *h2 = "按确定开始抽签";
            if (y >= 241 && y <= 258) {
                int w1 = ui_measure_mixed_text(h1, 1);
                ui_draw_mixed_text_row(row, y, (UI_SCREEN_W - w1) / 2, 241, h1, 1, FC_SLATE_INK, 255);
            } else if (y >= 264 && y <= 281) {
                int w2 = ui_measure_mixed_text(h2, 1);
                ui_draw_mixed_text_row(row, y, (UI_SCREEN_W - w2) / 2, 264, h2, 1, FC_INK, 255);
            }
        } else {
            // Live drawn slot board (y=186..249) + bottom gold button (y=256..287)
            draw_live_slots_row(row, y, ctx);
            ui_draw_card_row(row, y, bx0, 256, bx1, 287, 7, 2,
                             FC_GOLD, FC_INK, true, 2, 2, FC_INK);
            if (y >= 263 && y <= 279) {
                ui_draw_mixed_text_row(row, y, bx0 + 14, 263, btn_buf, 1, FC_INK, 255);
            }
        }

        if (rctx->exit_hold_progress > 0.0f) {
            ui_draw_exit_hold_row(row, y, rctx->exit_hold_progress);
        } else if (rctx->osd_vol_alpha > 10u) {
            ui_draw_volume_osd_row(row, y, rctx->volume_pct, rctx->osd_vol_alpha, FC_BLUE);
        }

        ui_pack_row_with_bezel_mask(row, vx_l, vx_r, out_row, swap_bytes);
    }
}

const physlab_applet_t g_applet_order = {
    .id           = "order",
    .title_zh     = "抽顺位",
    .subtitle_zh  = "2-12人 顺位抽签",
    .category_zh  = "",
    .accent_r     = 42,
    .accent_g     = 104,
    .accent_b     = 200,
    .icon_kind    = APPLET_ICON_ORDER,
    .on_enter     = order_on_enter,
    .on_button    = order_on_button,
    .on_tick      = order_on_tick,
    .render_strip = order_render_strip,
    .on_exit      = order_on_exit,
};
