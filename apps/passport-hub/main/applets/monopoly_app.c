#include "monopoly_app.h"
#include "hub_core.h"
#include "ui_gfx.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define MODE_OSD_MS         1200u
#define SLAM_STOP_MIN_MS    80u
#define RELOCK_COOLDOWN_MS  150u

static rgb_t tier_fill_color(spinner_tier_t tier) {
    switch (tier) {
        case SPINNER_TIER_HALT:    return FC_RED;
        case SPINNER_TIER_HIGH:    return FC_BLUE;
        case SPINNER_TIER_JACKPOT: return FC_GOLD;
        case SPINNER_TIER_NORMAL:
        default:                   return FC_INK;
    }
}

static rgb_t tier_shadow_color(spinner_tier_t tier) {
    switch (tier) {
        case SPINNER_TIER_NORMAL: return FC_WARM_GREY;
        default:                  return FC_INK;
    }
}

static sfx_id_t sfx_for_tier(spinner_tier_t tier) {
    switch (tier) {
        case SPINNER_TIER_HALT:    return SFX_LOCK_ZERO;
        case SPINNER_TIER_HIGH:    return SFX_LOCK_HIGH;
        case SPINNER_TIER_JACKPOT: return SFX_LOCK_JACKPOT;
        case SPINNER_TIER_NORMAL:
        default:                   return SFX_LOCK_NORMAL;
    }
}

static void monopoly_on_enter(void *vctx, hub_host_t *host, uint32_t now_ms) {
    (void)now_ms;
    monopoly_app_ctx_t *ctx = (monopoly_app_ctx_t *)vctx;
    memset(ctx, 0, sizeof(*ctx));
    spinner_mode_t saved = (host && host->monopoly_mode_pref < SPINNER_MODE_COUNT)
                           ? (spinner_mode_t)host->monopoly_mode_pref
                           : SPINNER_MODE_CYBER_0_12;
    spinner_init(&ctx->spinner, saved);
    ctx->mic_mode = (host && host->mic_mode_pref < MIC_TRIG_COUNT)
                    ? (mic_trig_mode_t)host->mic_mode_pref
                    : MIC_TRIG_SINGLE;
}

static void start_monopoly_spin(monopoly_app_ctx_t *ctx, hub_host_t *host,
                                int64_t entropy_ts, uint32_t now_ms) {
    ctx->pre_spin_has_rolled = ctx->has_rolled;
    ctx->pre_spin_value = ctx->spinner.display_value;
    hub_rng_mix_u64(host->rng, (uint64_t)entropy_ts ^ ((uint64_t)now_ms << 21));
    (void)spinner_trigger_spin(&ctx->spinner, host->rng, now_ms);
    ctx->has_rolled = true;
    ctx->mode_osd_active = false;
    host->play_sfx(host->user, SFX_RATCHET_TICK, 1.0f);
}

static void monopoly_on_button(void *vctx, hub_host_t *host,
                               const btn_event_t *ev, uint32_t now_ms) {
    monopoly_app_ctx_t *ctx = (monopoly_app_ctx_t *)vctx;
    if (ev->id == BTN_ID_MIC && ev->type == BTN_EV_MIC_TRIGGER) {
        if (ctx->mic_mode == MIC_TRIG_OFF || host->exit_holding ||
            ctx->spinner.state == SPINNER_STATE_SPINNING) {
            return;
        }
        if (ctx->has_locked_once && (now_ms - ctx->last_lock_ms < RELOCK_COOLDOWN_MS)) {
            return;
        }
        start_monopoly_spin(ctx, host, ev->timestamp_us, now_ms);
    } else if (ev->id == BTN_ID_OK && ev->type == BTN_EV_PRESS_DOWN) {
        if (ctx->spinner.state == SPINNER_STATE_SPINNING) {
            // Fair slam-stop: target was already sampled at t=0; lock immediately.
            if (now_ms - ctx->spinner.state_start_ms >= SLAM_STOP_MIN_MS) {
                spinner_step_out_t step = spinner_slam_stop(&ctx->spinner, now_ms);
                if (step.locked_now) {
                    ctx->last_lock_ms = now_ms;
                    ctx->has_locked_once = true;
                    if (host->record_roll) host->record_roll(host->user);
                    host->play_sfx(host->user, sfx_for_tier(step.locked_tier), 1.0f);
                }
            }
            return;
        }
        if (ctx->has_locked_once && (now_ms - ctx->last_lock_ms < RELOCK_COOLDOWN_MS)) {
            return;
        }
        start_monopoly_spin(ctx, host, ev->timestamp_us, now_ms);
    } else if (ev->type == BTN_EV_LONG_PRESS && ev->id == BTN_ID_UP) {
        // Low-frequency dice mode switch behind 500ms hold on UP (short-press stays blank).
        int next_m = ((int)ctx->spinner.mode + 1) % (int)SPINNER_MODE_COUNT;
        spinner_set_mode(&ctx->spinner, (spinner_mode_t)next_m);
        ctx->has_rolled = false;
        ctx->has_locked_once = false;
        snprintf(ctx->osd_buf, sizeof(ctx->osd_buf), "%s %s",
                 spinner_mode_title_zh(ctx->spinner.mode),
                 spinner_mode_range_label(ctx->spinner.mode));
        ctx->mode_osd_active = true;
        ctx->mode_osd_until_ms = now_ms + MODE_OSD_MS;
        host->save_monopoly_mode(host->user, (uint8_t)next_m);
        if (host->request_redraw) host->request_redraw(host->user);
        host->play_sfx(host->user, SFX_MODE_SWITCH, 1.0f);
    } else if (ev->type == BTN_EV_LONG_PRESS && ev->id == BTN_ID_DOWN) {
        // Low-frequency acoustic knock toggle behind 500ms hold on DOWN (short-press stays blank).
        int next_mic = ((int)ctx->mic_mode + 1) % (int)MIC_TRIG_COUNT;
        ctx->mic_mode = (mic_trig_mode_t)next_mic;
        snprintf(ctx->osd_buf, sizeof(ctx->osd_buf), "声控 %s",
                 mic_mode_label_zh(ctx->mic_mode));
        ctx->mode_osd_active = true;
        ctx->mode_osd_until_ms = now_ms + MODE_OSD_MS;
        if (host->save_mic_mode) host->save_mic_mode(host->user, (uint8_t)next_mic);
        if (host->request_redraw) host->request_redraw(host->user);
        host->play_sfx(host->user, SFX_MODE_SWITCH, 1.0f);
    }
}

static bool monopoly_on_tick(void *vctx, hub_host_t *host, uint32_t now_ms) {
    monopoly_app_ctx_t *ctx = (monopoly_app_ctx_t *)vctx;
    bool anim = false;

    // One-shot Mode OSD expiry: zero wasted 60 FPS frames while visible.
    if (ctx->mode_osd_active && (int32_t)(ctx->mode_osd_until_ms - now_ms) <= 0) {
        ctx->mode_osd_active = false;
        if (host->request_redraw) host->request_redraw(host->user);
    }

    // Abort accidental spin if user holds OK to return Home.
    if (host->exit_holding && ctx->spinner.state == SPINNER_STATE_SPINNING) {
        spinner_cancel_spin(&ctx->spinner, ctx->pre_spin_value);
        ctx->has_rolled = ctx->pre_spin_has_rolled;
        if (host->request_redraw) host->request_redraw(host->user);
        return false;
    }

    if (ctx->spinner.state != SPINNER_STATE_IDLE) {
        spinner_step_out_t step = spinner_update(&ctx->spinner, now_ms);
        if (step.tick_triggered) {
            host->play_sfx(host->user, SFX_RATCHET_TICK, step.tick_speed);
        }
        if (step.locked_now) {
            ctx->last_lock_ms = now_ms;
            ctx->has_locked_once = true;
            if (host->record_roll) host->record_roll(host->user);
            host->play_sfx(host->user, sfx_for_tier(step.locked_tier), 1.0f);
        }
        anim = anim || step.anim_active;
    }

    return anim;
}

static void monopoly_on_exit(void *vctx, hub_host_t *host) {
    (void)vctx;
    (void)host;
}

static void draw_mode_osd_row(rgb_t *row, int y, const char *text, uint8_t alpha) {
    if (alpha <= 10u || !text || !text[0] || y < 44 || y > 75) return;
    int ow = ui_measure_mixed_text(text, 1) + 24;
    int ox0 = 120 - ow / 2;
    int ox1 = ox0 + ow - 1;
    ui_draw_card_row(row, y, ox0, 45, ox1, 70, 6, 2, FC_PAPER, FC_INK, true, 2, 2, FC_INK);
    if (y >= 49 && y <= 66) {
        ui_draw_mixed_text_row(row, y, ox0 + 12, 49, text, 1, FC_INK, 255);
    }
}

static void monopoly_render_strip(const void *vctx, const hub_render_ctx_t *rctx,
                                  int y0, int y1, uint16_t *dst, bool swap_bytes) {
    const monopoly_app_ctx_t *ctx = (const monopoly_app_ctx_t *)vctx;
    const spinner_t *sp = &ctx->spinner;
    const spinner_tier_t display_tier = spinner_classify_tier(sp->mode, sp->display_value);

    if (y0 < 0) y0 = 0;
    if (y1 > UI_SCREEN_H) y1 = UI_SCREEN_H;

    // Gentle mechanical wobble when landing on 0 ("原地不动")
    int zero_wobble_x = 0;
    if (sp->state == SPINNER_STATE_LOCK_FX && display_tier == SPINNER_TIER_HALT) {
        float decay = 1.0f - sp->lock_progress;
        zero_wobble_x = (int)lrintf(sinf(sp->lock_progress * 38.0f) * 6.0f * decay);
    }

    bool show_jackpot_stars = (ctx->has_rolled &&
                               sp->state != SPINNER_STATE_SPINNING &&
                               display_tier == SPINNER_TIER_JACKPOT);
    bool blink_alt = ((rctx->anim_time_ms / 180u) & 1u) != 0u;

    uint8_t mode_osd_alpha = ctx->mode_osd_active ? 255u : 0u;

    // Prepare clean result / hint badge text (zero jargon)
    char badge_buf[32];
    rgb_t badge_fill = FC_PAPER;
    rgb_t badge_txt  = FC_INK;
    if (!ctx->has_rolled && sp->state == SPINNER_STATE_IDLE) {
        snprintf(badge_buf, sizeof(badge_buf), "按确定摇步数");
        badge_fill = FC_CREAM;
        badge_txt  = FC_INK;
    } else if (sp->state == SPINNER_STATE_SPINNING) {
        snprintf(badge_buf, sizeof(badge_buf), "摇号中");
        badge_fill = FC_CREAM;
        badge_txt  = FC_SLATE_INK;
    } else if (display_tier == SPINNER_TIER_HALT) {
        snprintf(badge_buf, sizeof(badge_buf), "原地不动");
        badge_fill = FC_RED;
        badge_txt  = FC_PAPER;
    } else if (display_tier == SPINNER_TIER_JACKPOT) {
        snprintf(badge_buf, sizeof(badge_buf), "最大 %u 步", (unsigned)sp->display_value);
        badge_fill = FC_GOLD;
        badge_txt  = FC_INK;
    } else if (display_tier == SPINNER_TIER_HIGH) {
        snprintf(badge_buf, sizeof(badge_buf), "前进 %u 步", (unsigned)sp->display_value);
        badge_fill = FC_BLUE;
        badge_txt  = FC_PAPER;
    } else {
        snprintf(badge_buf, sizeof(badge_buf), "前进 %u 步", (unsigned)sp->display_value);
        badge_fill = FC_PAPER;
        badge_txt  = FC_INK;
    }

    const int cy = 128;
    const int slot_pitch = 90;
    const int dx0 = 24, dy0 = 60, dx1 = 212, dy1 = 188;
    const int clip_y0 = dy0 + 3, clip_y1 = dy1 - 3;

    // Hoist per-strip / per-frame invariants out of the scanline loop.
    typedef struct {
        bool active;
        uint8_t val;
        int scy;
        rgb_t fc;
        rgb_t sc;
        bool glint;
        float alpha_f;
        int shift_x;
    } drum_slot_t;

    drum_slot_t slots[3] = { {0}, {0}, {0} };
    if (y1 > clip_y0 && y0 <= clip_y1 && sp->reel_len > 0) {
        int base_slot = (int)floorf(sp->pos + 0.5f);
        float frac = sp->pos - (float)base_slot;
        for (int rel = -1; rel <= 1; ++rel) {
            if (rel != 0 && sp->state != SPINNER_STATE_SPINNING) continue;
            int sidx = base_slot + rel;
            if (sidx < 0 || sidx >= (int)sp->reel_len) continue;
            float slot_dy = ((float)rel - frac) * (float)slot_pitch;
            float dist = fabsf(slot_dy) / (float)slot_pitch;
            if (dist > 1.1f) continue;

            uint8_t val = sp->reel[sidx];
            spinner_tier_t vt = spinner_classify_tier(sp->mode, val);
            drum_slot_t *ds = &slots[rel + 1];
            ds->active = true;
            ds->val = val;
            ds->scy = cy + (int)lrintf(slot_dy);
            ds->fc = (sp->state == SPINNER_STATE_SPINNING) ? FC_INK : tier_fill_color(vt);
            ds->sc = (sp->state == SPINNER_STATE_SPINNING) ? FC_WARM_GREY : tier_shadow_color(vt);
            ds->glint = (sp->state != SPINNER_STATE_SPINNING && vt == SPINNER_TIER_JACKPOT);
            ds->alpha_f = (rel == 0 && sp->state != SPINNER_STATE_SPINNING)
                          ? 1.0f : (1.0f - dist * 0.72f);
            ds->shift_x = (rel == 0) ? zero_wobble_x : 0;
        }
    }

    const int bw = ui_measure_mixed_text(badge_buf, 1) + 26;
    const int bx0 = 118 - bw / 2;
    const int bx1 = bx0 + bw - 1;
    const bool show_empty_hint = (!ctx->has_rolled && sp->history.count == 0u);
    const char *hint_l1 = "长按上切模式 下切声控";
    const char *hint_l2 = "长按确定返回";
    const int hint_l1_w = show_empty_hint ? ui_measure_mixed_text(hint_l1, 1) : 0;
    const int hint_l2_w = show_empty_hint ? ui_measure_mixed_text(hint_l2, 1) : 0;
    const char *hist_lbl = "记录";
    const int hist_lbl_w = (!show_empty_hint && y1 > 244 && y0 <= 262) ? ui_measure_mixed_text(hist_lbl, 1) : 0;

    char hist_num[SPINNER_HISTORY_CAP][4];
    int hist_nw[SPINNER_HISTORY_CAP] = {0};
    if (!show_empty_hint && y1 > 269 && y0 <= 299) {
        for (int i = 0; i < (int)sp->history.count && i < (int)SPINNER_HISTORY_CAP; ++i) {
            uint8_t v = sp->history.entries[i].value;
            if (v >= 10u) {
                hist_num[i][0] = (char)('0' + v / 10u);
                hist_num[i][1] = (char)('0' + v % 10u);
                hist_num[i][2] = '\0';
                hist_nw[i] = 16;
            } else {
                hist_num[i][0] = (char)('0' + v);
                hist_num[i][1] = '\0';
                hist_nw[i] = 8;
            }
        }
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

        // Top Famicom crimson header bar
        ui_draw_header_bar_row(row, y, FC_RED, FC_RED_DARK,
                               spinner_mode_title_zh(sp->mode),
                               spinner_mode_range_label(sp->mode),
                               FC_GOLD, rctx->volume_pct, rctx->telemetry.battery_pct);

        // Outer tactile white-cream sticker card
        ui_draw_card_row(row, y, 14, 50, 222, 234, 12, 2,
                         FC_PAPER, FC_INK, true, 3, 3, FC_INK);

        // Inner recessed ivory mechanical drum window
        ui_draw_card_row(row, y, dx0, dy0, dx1, dy1, 8, 2,
                         FC_IVORY_DRUM, FC_INK, false, 0, 0, FC_INK);

        if (y >= dy0 + 2 && y <= dy1 - 2) {
            // Bayer halftone top/bottom roller cylinder shade
            ui_draw_bayer_rect_row(row, y, dx0 + 2, dy0 + 2, dx1 - 2, dy0 + 16, FC_DRUM_SHADE, 8);
            ui_draw_bayer_rect_row(row, y, dx0 + 2, dy1 - 16, dx1 - 2, dy1 - 2, FC_DRUM_SHADE, 8);

            // Vertical 3-slot drum scrolling
            if (y >= clip_y0 && y <= clip_y1) {
                for (int si = 0; si < 3; ++si) {
                    const drum_slot_t *ds = &slots[si];
                    if (!ds->active) continue;
                    ui_draw_hero_seg_number_row(row, y, (int)ds->val, 118, ds->scy,
                                                52, 80, 6, 2, 13,
                                                ds->fc, ds->sc, 3, 3,
                                                ds->glint, FC_GOLD_HI, ds->alpha_f,
                                                ds->shift_x,
                                                dx0 + 4, dx1 - 4, clip_y0, clip_y1);
                }
            }

            // Crisp Nintendo pixel stars & sparkles on Max (12 / 6)
            if (show_jackpot_stars) {
                rgb_t sc1 = blink_alt ? FC_GOLD_HI : FC_GOLD;
                rgb_t sp_l = blink_alt ? FC_BLUE : FC_RED;
                rgb_t sp_r = blink_alt ? FC_RED  : FC_BLUE;
                ui_draw_star9_row(row, y, 31, 90, sc1, 2);
                ui_draw_star9_row(row, y, 187, 90, sc1, 2);
                ui_draw_sparkle5_row(row, y, 37, 152, sp_l, 2);
                ui_draw_sparkle5_row(row, y, 189, 152, sp_r, 2);
            } else if (ctx->has_rolled && sp->state == SPINNER_STATE_SPINNING) {
                // Crisp spinning indicator triangles on left/right drum edge
                ui_draw_triangle_cursor_row(row, y, 37, cy, true, FC_RED, 6);
                ui_draw_triangle_cursor_row(row, y, 199, cy, false, FC_RED, 6);
            }

            // Tiny corner mic badge when acoustic mode is enabled (hidden under exit overlay).
            if (ctx->mic_mode != MIC_TRIG_OFF && rctx->exit_hold_progress <= 0.0f &&
                y >= 67 && y <= 80) {
                rgb_t mc = (rctx->telemetry.mic_level_pct < 0) ? FC_RED :
                           rctx->telemetry.mic_blanked         ? FC_SLATE_INK :
                           rctx->telemetry.mic_pending_2nd     ? FC_GOLD :
                           (ctx->mic_mode == MIC_TRIG_VOICE)   ? FC_RED :
                           (ctx->mic_mode == MIC_TRIG_DOUBLE)  ? FC_BLUE : FC_EMERALD;
                ui_draw_mic_icon_row(row, y, 197, 67, mc);
                if (rctx->telemetry.mic_level_pct >= 0 && (y == 79 || y == 80)) {
                    if (ctx->mic_mode == MIC_TRIG_DOUBLE) {
                        ui_put_px(row, 197, mc, 255);
                        ui_put_px(row, 198, mc, 255);
                        ui_put_px(row, 202, mc, 255);
                        ui_put_px(row, 203, mc, 255);
                    } else if (ctx->mic_mode == MIC_TRIG_VOICE) {
                        ui_put_px(row, 196, mc, 255);
                        ui_put_px(row, 197, mc, 255);
                        ui_put_px(row, 199, mc, 255);
                        ui_put_px(row, 200, mc, 255);
                        ui_put_px(row, 202, mc, 255);
                        ui_put_px(row, 203, mc, 255);
                    }
                }
            }
        }

        // Tactile result / status pill inside lower card
        ui_draw_card_row(row, y, bx0, 196, bx1, 223, 6, 2,
                         badge_fill, FC_INK, true, 2, 2, FC_INK);
        if (y >= 202 && y <= 218) {
            ui_draw_mixed_text_row(row, y, bx0 + 13, 201, badge_buf, 1, badge_txt, 255);
        }

        // Bottom area: concise operation hint before first roll, or 5-roll history after.
        if (show_empty_hint) {
            if (y >= 249 && y <= 266) {
                ui_draw_mixed_text_row(row, y, (UI_SCREEN_W - hint_l1_w) / 2, 249, hint_l1, 1, FC_SLATE_INK, 255);
            } else if (y >= 272 && y <= 289) {
                ui_draw_mixed_text_row(row, y, (UI_SCREEN_W - hint_l2_w) / 2, 272, hint_l2, 1, FC_SLATE_INK, 255);
            }
        } else if (y >= 244 && y <= 262) {
            if (y == 252 || y == 253) {
                ui_draw_hline(row, 28, 92, FC_INK, 255);
                ui_draw_hline(row, 148, 212, FC_INK, 255);
            }
            ui_draw_mixed_text_row(row, y, (UI_SCREEN_W - hist_lbl_w) / 2, 244, hist_lbl, 1, FC_INK, 255);
        } else if (y >= 269 && y <= 299) {
            const int pill_w = 32, gap = 5;
            const int x_start = (UI_SCREEN_W - (5 * pill_w + 4 * gap)) / 2;
            for (int i = 0; i < (int)SPINNER_HISTORY_CAP; ++i) {
                int px0 = x_start + i * (pill_w + gap);
                int px1 = px0 + pill_w - 1;
                if (i < (int)sp->history.count) {
                    spinner_hist_entry_t e = sp->history.entries[i];
                    rgb_t pfill = FC_PAPER;
                    rgb_t ptxt  = FC_INK;
                    if (e.tier == SPINNER_TIER_JACKPOT)     { pfill = FC_GOLD; ptxt = FC_INK; }
                    else if (e.tier == SPINNER_TIER_HALT)   { pfill = FC_RED;  ptxt = FC_PAPER; }
                    else if (e.tier == SPINNER_TIER_HIGH)   { pfill = FC_BLUE; ptxt = FC_PAPER; }
                    ui_draw_card_row(row, y, px0, 269, px1, 296, 5, (i == 0) ? 2 : 1,
                                     pfill, FC_INK, (i == 0), 2, 2, FC_INK);
                    if (y >= 274 && y <= 290) {
                        ui_draw_mixed_text_row(row, y, px0 + (pill_w - hist_nw[i]) / 2, 274,
                                               hist_num[i], 1, ptxt, 255);
                    }
                } else {
                    ui_draw_card_row(row, y, px0, 269, px1, 296, 5, 1,
                                     FC_CREAM, FC_WARM_GREY, false, 0, 0, FC_INK);
                }
            }
        }

        // Overlays (Exit hold takes priority over mode/volume OSD)
        if (rctx->exit_hold_progress > 0.0f) {
            ui_draw_exit_hold_row(row, y, rctx->exit_hold_progress);
        } else if (mode_osd_alpha > 10u) {
            draw_mode_osd_row(row, y, ctx->osd_buf, mode_osd_alpha);
        } else if (rctx->osd_vol_alpha > 10u) {
            ui_draw_volume_osd_row(row, y, rctx->volume_pct, rctx->osd_vol_alpha, FC_RED);
        }

        ui_pack_row_with_bezel_mask(row, vx_l, vx_r, out_row, swap_bytes);
    }
}

const physlab_applet_t g_applet_monopoly = {
    .title_zh     = "大富翁",
    .subtitle_zh  = "0-12 步数滚筒",
    .icon_kind    = APPLET_ICON_MONOPOLY,
    .on_enter     = monopoly_on_enter,
    .on_button    = monopoly_on_button,
    .on_tick      = monopoly_on_tick,
    .render_strip = monopoly_render_strip,
    .on_exit      = monopoly_on_exit,
};
