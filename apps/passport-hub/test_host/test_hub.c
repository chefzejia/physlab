#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hub_core.h"
#include "synth_audio.h"
#include "ui_gfx.h"
#include "zh_font.h"

static sfx_id_t s_last_sfx = SFX_NONE;
static int s_sfx_count = 0;

static void record_sfx(void *user, sfx_id_t id, float speed) {
    (void)user;
    (void)speed;
    s_last_sfx = id;
    s_sfx_count++;
}

static void test_hub_lifecycle_and_release_isolation(void) {
    hub_t hub;
    hub_init(&hub, 0, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    hub_set_sfx_callback(&hub, record_sfx, NULL);
    assert(hub.screen == HUB_SCREEN_HOME && hub.selected_idx == 0);

    // Home navigation wraps cleanly.
    btn_event_t ev_down = { BTN_ID_DOWN, BTN_EV_PRESS_DOWN, 1000 };
    btn_event_t ev_up   = { BTN_ID_UP,   BTN_EV_PRESS_DOWN, 2000 };
    hub_handle_button(&hub, &ev_up, 100);
    assert(hub.selected_idx == 1);
    hub_handle_button(&hub, &ev_down, 120);
    assert(hub.selected_idx == 0);

    // Enter Monopoly via PRESS_DOWN(OK).
    s_sfx_count = 0;
    btn_event_t ok_down = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 100000 };
    btn_event_t ok_rel  = { BTN_ID_OK, BTN_EV_RELEASE,    200000 };
    hub_handle_button(&hub, &ok_down, 200);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == 0);
    assert(s_last_sfx == SFX_HUB_ENTER);
    assert(hub.ignore_ok_until_release);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    assert(!hub.app_ctx.monopoly.has_rolled);

    // Holding/releasing that entering press must NOT spin or start exit bar!
    assert(!hub_tick(&hub, 1500));
    assert(hub.screen == HUB_SCREEN_APPLET);
    hub_handle_button(&hub, &ok_rel, 1600);
    assert(!hub.ignore_ok_until_release);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);

    // Fresh OK press inside Monopoly spins immediately.
    btn_event_t ok_down2 = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 2000000 };
    hub_handle_button(&hub, &ok_down2, 2000);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.app_ctx.monopoly.has_rolled);

    // Exit bar stays 0 before 350ms, rises between 350..1200ms, cancels cleanly at 800ms.
    (void)hub_tick(&hub, 2300);
    assert(hub.exit_hold_progress == 0.0f);
    (void)hub_tick(&hub, 2775); // 775ms held => halfway (425/850 = 0.5)
    assert(hub.exit_hold_progress > 0.45f && hub.exit_hold_progress < 0.55f);
    btn_event_t ok_rel2 = { BTN_ID_OK, BTN_EV_RELEASE, 2800000 };
    hub_handle_button(&hub, &ok_rel2, 2800);
    assert(!hub.ok_held && hub.exit_hold_progress == 0.0f);
    assert(hub.screen == HUB_SCREEN_APPLET);

    // Full 1200ms hold exits cleanly to Home and isolates release.
    btn_event_t ok_down3 = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 4000000 };
    hub_handle_button(&hub, &ok_down3, 4000);
    (void)hub_tick(&hub, 5200);
    assert(hub.screen == HUB_SCREEN_HOME);
    assert(s_last_sfx == SFX_HUB_EXIT);
    assert(hub.ignore_ok_until_release);
    // Spurious OK press before release is ignored; releasing clears guard.
    hub_handle_button(&hub, &ok_down3, 5250);
    assert(hub.screen == HUB_SCREEN_HOME);
    btn_event_t ok_rel3 = { BTN_ID_OK, BTN_EV_RELEASE, 5300000 };
    hub_handle_button(&hub, &ok_rel3, 5300);
    assert(!hub.ignore_ok_until_release);

    // Enter Board Self-Test & confirm clean union state + SFX_DIAG_SCALE + volume adjust.
    hub_handle_button(&hub, &ev_down, 6000);
    assert(hub.selected_idx == 1);
    hub_handle_button(&hub, &ok_down, 6100);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == 1);
    hub_handle_button(&hub, &ok_rel, 6150);
    assert(hub.app_ctx.diag.pulse_count == 0u);
    hub_handle_button(&hub, &ok_down2, 6200);
    assert(hub.app_ctx.diag.pulse_count == 1u && s_last_sfx == SFX_DIAG_SCALE);

    uint8_t prev_vol = hub.volume_idx;
    btn_event_t up_click = { BTN_ID_UP, BTN_EV_SHORT_CLICK, 6300000 };
    hub_handle_button(&hub, &up_click, 6300);
    assert(hub.volume_idx == prev_vol + 1u);
    assert(hub.vol_osd_active);

    printf("[PASS] Hub lifecycle, union reset, hold-OK exit, release-isolation guard\n");
}

static void test_weight_distribution_and_physics(void) {
    assert(spinner_mode_total_weight(SPINNER_MODE_CYBER_0_12) == 28u);
    hub_rng_t rng;
    hub_rng_seed(&rng, 0x123456789abcdef0ULL, 0xfedcba9876543210ULL,
                 0x0f1e2d3c4b5a6978ULL, 0x8796a5b4c3d2e1f0ULL);

    const uint32_t trials = 280000u;
    uint32_t counts[13] = {0};
    double sum = 0.0;
    for (uint32_t i = 0; i < trials; ++i) {
        uint8_t v = spinner_sample_value(SPINNER_MODE_CYBER_0_12, &rng);
        assert(v <= 12u);
        counts[v]++;
        sum += (double)v;
    }
    double mean = sum / (double)trials;
    assert(fabs(mean - (144.0 / 28.0)) < 0.03);
    for (uint8_t v = 0; v <= 12u; ++v) {
        double p = (double)spinner_mode_weight_of(SPINNER_MODE_CYBER_0_12, v) / 28.0;
        double sigma = sqrt((double)trials * p * (1.0 - p));
        assert(fabs((double)counts[v] - p * (double)trials) <= 4.0 * sigma);
    }

    spinner_t sp;
    spinner_init(&sp, SPINNER_MODE_CYBER_0_12);
    for (int trial = 0; trial < 20; ++trial) {
        uint32_t t = (uint32_t)trial * 2000u;
        uint8_t target = spinner_trigger_spin(&sp, &rng, t);
        bool locked = false;
        int ticks = 0;
        for (uint32_t dt = 8; ; dt += 8) {
            uint32_t s = dt < SPINNER_SPIN_DURATION_MS ? dt : SPINNER_SPIN_DURATION_MS;
            spinner_step_out_t out = spinner_update(&sp, t + s);
            if (out.tick_triggered) ticks++;
            if (out.locked_now) {
                locked = true;
                assert(out.locked_value == target && sp.display_value == target);
            }
            if (s == SPINNER_SPIN_DURATION_MS) break;
        }
        assert(locked && ticks >= 6 && ticks <= 18);
    }
    printf("[PASS] Monopoly 28-weight distribution (mean=%.4f) & 500ms physics\n", mean);
}

static void test_adc_button_decoder(void) {
    assert(btn_window_from_mv(-1) == BTN_ID_NONE);
    assert(btn_window_from_mv(0) == BTN_ID_UP);
    assert(btn_window_from_mv(149) == BTN_ID_UP);
    assert(btn_window_from_mv(150) == BTN_ID_DOWN);
    assert(btn_window_from_mv(447) == BTN_ID_OK);
    assert(btn_window_from_mv(1900) == BTN_ID_NONE);

    btn_decoder_t dec;
    btn_decoder_init(&dec);
    btn_event_t ev[4];
    for (int64_t t = 0; t <= 200000; t += 10000) {
        assert(btn_decoder_step(&dec, -1, t, ev, 4) == 0);
        assert(dec.locked == BTN_ID_NONE);
    }
    assert(btn_decoder_step(&dec, 600, 1000000, ev, 4) == 0);
    assert(btn_decoder_step(&dec, 600, 1040000, ev, 4) == 1);
    assert(btn_decoder_step(&dec, 0, 1060000, ev, 4) == 0);
    assert(btn_decoder_step(&dec, 600, 1120000, ev, 4) == 0);
    assert(dec.locked == BTN_ID_OK && dec.glitch_count == 1u);
    printf("[PASS] ADC button decoder fail-closed negative mV & glitch rejection\n");
}

static void test_synth_audio(void) {
    synth_t syn;
    const sfx_id_t list[] = {
        SFX_RATCHET_TICK, SFX_LOCK_NORMAL, SFX_LOCK_HIGH,
        SFX_LOCK_JACKPOT, SFX_LOCK_ZERO, SFX_UI_CLICK,
        SFX_HUB_ENTER, SFX_HUB_EXIT, SFX_DIAG_SCALE
    };
    int16_t buf[512];
    for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
        synth_init(&syn, 75u);
        synth_trigger(&syn, list[i], 0.8f);
        int32_t peak = 0;
        int64_t frames = 0;
        while (synth_has_active_voices(&syn) && frames < SYNTH_SAMPLE_RATE_HZ * 2) {
            synth_render(&syn, buf, 512);
            for (int f = 0; f < 512; ++f) {
                int32_t a = abs((int)buf[f]);
                if (a > peak) peak = a;
            }
            frames += 512;
        }
        assert(!synth_has_active_voices(&syn));
        assert(peak > 1000 && peak <= 32767);
        synth_render(&syn, buf, 512);
        for (int f = 0; f < 512; ++f) assert(buf[f] == 0);
    }
    // Stress test: simultaneous 4-note jackpot + ratchet stays bounded and decays to exact 0.
    synth_init(&syn, 100u);
    synth_trigger(&syn, SFX_LOCK_JACKPOT, 1.0f);
    synth_trigger(&syn, SFX_RATCHET_TICK, 1.0f);
    {
        int32_t peak = 0;
        int64_t frames = 0;
        while (synth_has_active_voices(&syn) && frames < SYNTH_SAMPLE_RATE_HZ * 2) {
            synth_render(&syn, buf, 512);
            for (int f = 0; f < 512; ++f) {
                int32_t a = abs((int)buf[f]);
                if (a > peak) peak = a;
            }
            frames += 512;
        }
        assert(!synth_has_active_voices(&syn));
        assert(peak > 1000 && peak <= 32767);
        synth_render(&syn, buf, 512);
        for (int f = 0; f < 512; ++f) assert(buf[f] == 0);
    }
    synth_init(&syn, 0u);
    synth_trigger(&syn, SFX_DIAG_SCALE, 1.0f);
    synth_render(&syn, buf, 512);
    for (int f = 0; f < 512; ++f) assert(buf[f] == 0);
    printf("[PASS] synth audio DSP all 9 SFX + jackpot+ratchet stress bounded, zero silence, mute=0\n");
}

static void check_string(const char *s) {
    const char *p = s;
    while (*p) {
        uint32_t cp = zh_utf8_next(&p);
        assert(cp != 0xFFFDu);
        if (cp >= 0x80u) {
            const uint8_t *bm = zh_font_find(cp);
            if (!bm) {
                fprintf(stderr, "Missing glyph U+%04X in: %s\n", cp, s);
                assert(bm != NULL);
            }
            uint32_t ink = 0;
            for (uint32_t i = 0; i < ZH_FONT_BYTES; ++i) {
                ink += (bm[i] >> 4) + (bm[i] & 0x0Fu);
            }
            assert(ink > 80u);
        }
    }
}

static void test_zh_glyphs_and_bezel_mask(void) {
    for (uint8_t i = 0; i < HUB_APPLET_COUNT; ++i) {
        const physlab_applet_t *a = hub_get_applet(i);
        check_string(a->title_zh);
        check_string(a->subtitle_zh);
        check_string(a->category_zh);
    }
    const char *ui_strings[] = {
        "首页", "大富翁", "步数滚筒", "硬件检测",
        "上下切换 确定进入", "返回首页",
        "均匀", "单骰",
        "按确定摇步数", "摇号中", "原地不动", "前进", "最大", "步",
        "记录", "音量", "静音",
        "按键", "松开", "上键", "下键", "确定",
        "电池", "未检测", "喇叭", "按确定试音",
        "屏幕", "红", "绿", "蓝", "白", "长按确定返回",
    };
    for (size_t i = 0; i < sizeof(ui_strings) / sizeof(ui_strings[0]); ++i) {
        check_string(ui_strings[i]);
    }

    hub_t hub;
    hub_init(&hub, 0, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    uint16_t strip[UI_SCREEN_W * 20];
    // Test Home + both applets render cleanly with exact 0 corner pixels.
    for (int mode = 0; mode < 3; ++mode) {
        if (mode == 0) {
            hub.screen = HUB_SCREEN_HOME;
        } else {
            hub.screen = HUB_SCREEN_APPLET;
            hub.active_idx = (uint8_t)(mode - 1);
            hub_get_applet(hub.active_idx)->on_enter(&hub.app_ctx, &hub.host_iface, 0);
        }
        hub_render_strip(&hub, 100, 0, 20, strip, true);
        assert(strip[0] == 0u && strip[UI_SCREEN_W - 1] == 0u);
        hub_render_strip(&hub, 100, 300, 320, strip, true);
        assert(strip[19 * UI_SCREEN_W] == 0u && strip[19 * UI_SCREEN_W + UI_SCREEN_W - 1] == 0u);
    }

    // Verify Board Self-Test handles unavailable (-1) battery/ADC gracefully.
    hub_telemetry_t missing = { .battery_pct = -1, .battery_mv = -1, .adc_mv = -1, .adc_glitches = 0 };
    hub_set_telemetry(&hub, &missing);
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = 1;
    for (int y0 = 0; y0 < UI_SCREEN_H; y0 += 20) {
        hub_render_strip(&hub, 200, y0, y0 + 20, strip, false);
    }

    // Verify R=30 bezel inset LUT matches exact sqrt formula for every row y=0..319.
    for (int y = 0; y < UI_SCREEN_H; ++y) {
        int vx1 = 0, vx2 = 0;
        assert(ui_row_visible_span(y, &vx1, &vx2));
        int expected_inset = 0;
        if (y < UI_BEZEL_R) {
            int dy = y - UI_BEZEL_R;
            expected_inset = UI_BEZEL_R - (int)sqrtf((float)(UI_BEZEL_R * UI_BEZEL_R - dy * dy));
        } else if (y >= UI_SCREEN_H - UI_BEZEL_R) {
            int dy = y - (UI_SCREEN_H - 1 - UI_BEZEL_R);
            expected_inset = UI_BEZEL_R - (int)sqrtf((float)(UI_BEZEL_R * UI_BEZEL_R - dy * dy));
        }
        assert(vx1 == expected_inset && vx2 == UI_SCREEN_W - 1 - expected_inset);
    }

    // Verify span-based 7-seg renders 12 (glint+shadow) and semi-transparent spinning 11 cleanly.
    {
        rgb_t row[UI_SCREEN_W];
        int glint_px = 0, fill_px = 0, shadow_px = 0, blend_px = 0;
        for (int y = 60; y <= 188; ++y) {
            for (int x = 0; x < UI_SCREEN_W; ++x) row[x] = FC_IVORY_DRUM;
            ui_draw_hero_seg_number_row(row, y, 12, 118, 128,
                                        52, 80, 6, 2, 13,
                                        FC_GOLD, FC_INK, 3, 3,
                                        true, FC_GOLD_HI, 1.0f,
                                        0, 28, 208, 63, 185);
            for (int x = 28; x <= 208; ++x) {
                if (row[x].r == FC_GOLD_HI.r && row[x].g == FC_GOLD_HI.g && row[x].b == FC_GOLD_HI.b) glint_px++;
                else if (row[x].r == FC_GOLD.r && row[x].g == FC_GOLD.g && row[x].b == FC_GOLD.b) fill_px++;
                else if (row[x].r == FC_INK.r && row[x].g == FC_INK.g && row[x].b == FC_INK.b) shadow_px++;
            }
            for (int x = 0; x < UI_SCREEN_W; ++x) row[x] = FC_IVORY_DRUM;
            ui_draw_hero_seg_number_row(row, y, 11, 118, 128,
                                        52, 80, 6, 2, 13,
                                        FC_INK, FC_WARM_GREY, 3, 3,
                                        false, FC_GOLD_HI, 0.55f,
                                        0, 28, 208, 63, 185);
            for (int x = 28; x <= 208; ++x) {
                if (row[x].r != FC_IVORY_DRUM.r || row[x].g != FC_IVORY_DRUM.g || row[x].b != FC_IVORY_DRUM.b) {
                    blend_px++;
                }
            }
        }
        assert(glint_px > 50 && fill_px > 400 && shadow_px > 100 && blend_px > 400);
    }

    printf("[PASS] Chinese UTF-8 glyphs (%u) & R=30 bezel mask across Home + 2 applets\n",
           g_zh_glyph_count);
}

static void test_power_states_and_wake_swallow(void) {
    hub_t hub;
    hub_init(&hub, 0, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub_power_backlight_pct(hub.power_state) == 65u);

    // Enter Monopoly and release entering OK press.
    btn_event_t ok_down = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 100000 };
    btn_event_t ok_rel  = { BTN_ID_OK, BTN_EV_RELEASE,    200000 };
    btn_event_t ok_clk  = { BTN_ID_OK, BTN_EV_SHORT_CLICK, 200000 };
    btn_event_t ok_lng  = { BTN_ID_OK, BTN_EV_LONG_PRESS, 600000 };
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == 0);
    assert(!hub.app_ctx.monopoly.has_rolled);

    // Idle 14.99s -> still ACTIVE; 15s -> DIM (25%).
    (void)hub_tick(&hub, 15100);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    (void)hub_tick(&hub, 15150);
    assert(hub.power_state == HUB_PWR_DIM);
    assert(hub_power_backlight_pct(hub.power_state) == 25u);

    // Pressing OK while DIM immediately restores ACTIVE AND spins right away!
    hub_handle_button(&hub, &ok_down, 20000);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.session_rolls == 1u);
    hub_handle_button(&hub, &ok_rel, 20050);
    // Active spin keeps device awake and resets idle timer.
    assert(hub_tick(&hub, 20200));
    assert(hub.power_state == HUB_PWR_ACTIVE);
    // Finish spin + lock_fx.
    (void)hub_tick(&hub, 20600);
    (void)hub_tick(&hub, 21100);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);

    // Advance 120s idle -> SLEEP (0%).
    (void)hub_tick(&hub, 21100 + HUB_IDLE_DIM_MS);
    assert(hub.power_state == HUB_PWR_DIM);
    assert(!hub_tick(&hub, 21100 + HUB_IDLE_SLEEP_MS));
    assert(hub.power_state == HUB_PWR_SLEEP);
    assert(hub_power_backlight_pct(hub.power_state) == 0u);

    // Wake press (OK) must wake cleanly AND swallow entire press/click/long/release cycle!
    uint16_t rolls_before = hub.session_rolls;
    hub_handle_button(&hub, &ok_down, 200000);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub.wake_swallow_btn == (int8_t)BTN_ID_OK);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    assert(hub.session_rolls == rolls_before);

    hub_handle_button(&hub, &ok_lng, 200500);
    hub_handle_button(&hub, &ok_clk, 200600);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    hub_handle_button(&hub, &ok_rel, 200700);
    assert(hub.wake_swallow_btn == -1);
    assert(hub.session_rolls == rolls_before);

    // Subsequent fresh OK press spins normally.
    hub_handle_button(&hub, &ok_down, 201000);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.session_rolls == rolls_before + 1u);

    // Verify board_diag passive 20Hz polling does NOT prevent dim/sleep.
    hub_handle_button(&hub, &ok_rel, 201100);
    hub_init(&hub, 1, HUB_DEFAULT_VOL_IDX, 0, 5, 6, 7, 8);
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.active_idx == 1);
    assert(hub_tick(&hub, 15150)); // returns true (live diag), still transitions to DIM
    assert(hub.power_state == HUB_PWR_DIM);
    assert(!hub_tick(&hub, 120150));
    assert(hub.power_state == HUB_PWR_SLEEP);

    printf("[PASS] 3-stage power SM (65%%->25%%->sleep) & wake-key swallow guard\n");
}

static void test_batt_log_ring_and_summary(void) {
    batt_log_t log;
    batt_log_init(&log, 42u);
    assert(!batt_log_summarize(&log).valid);

    // Short (< 15 min) run must not extrapolate runtime.
    batt_log_record(&log, 0u, 90, 4100, HUB_PWR_ACTIVE, 0u);
    batt_log_record(&log, 10u, 88, 4080, HUB_PWR_DIM, 3u);
    batt_summary_t s_short = batt_log_summarize(&log);
    assert(s_short.valid && s_short.elapsed_min == 10u && s_short.est_full_hours == 0.0f);

    // 1-hour discharge: 90% -> 78% => 12.0%/h => 8.33 h est.
    batt_log_record(&log, 60u, 78, 3960, HUB_PWR_SLEEP, 18u);
    batt_summary_t s_hr = batt_log_summarize(&log);
    assert(s_hr.valid && s_hr.elapsed_min == 60u && s_hr.total_rolls == 18u);
    assert(fabsf(s_hr.drain_pct_per_hr - 12.0f) < 0.05f);
    assert(fabsf(s_hr.est_full_hours - (100.0f / 12.0f)) < 0.05f);

    // Non-dropping / charging run (0 drop) avoids div-by-zero and returns 0.0f.
    batt_log_init(&log, 43u);
    batt_log_record(&log, 0u, 50, 3850, HUB_PWR_ACTIVE, 0u);
    batt_log_record(&log, 30u, 55, 4050, HUB_PWR_ACTIVE, 1u);
    batt_summary_t s_chg = batt_log_summarize(&log);
    assert(s_chg.valid && s_chg.drain_pct_per_hr == 0.0f && s_chg.est_full_hours == 0.0f);

    // Wraparound past BATT_LOG_CAP (100 samples) preserves chronological order.
    batt_log_init(&log, 44u);
    for (uint16_t i = 0; i < 100u; ++i) {
        int8_t soc = (int8_t)(100 - (i / 2u));
        batt_log_record(&log, (uint16_t)(i * 5u), soc, (int16_t)(4150 - i * 5),
                        HUB_PWR_ACTIVE, i);
    }
    batt_sample_t ordered[BATT_LOG_CAP];
    uint16_t n = batt_log_get_ordered(&log, ordered, BATT_LOG_CAP);
    assert(n == BATT_LOG_CAP);
    assert(ordered[0].uptime_min == 28u * 5u);
    assert(ordered[BATT_LOG_CAP - 1u].uptime_min == 99u * 5u);
    for (uint16_t i = 1; i < n; ++i) {
        assert(ordered[i].uptime_min > ordered[i - 1u].uptime_min);
    }
    batt_summary_t s_wrap = batt_log_summarize(&log);
    assert(s_wrap.valid && s_wrap.sample_count == BATT_LOG_CAP);
    assert(s_wrap.elapsed_min == (99u - 28u) * 5u);
    assert(s_wrap.est_full_hours > 1.0f);

    printf("[PASS] battery discharge ring logger, wraparound & summary math\n");
}

int main(void) {
    test_hub_lifecycle_and_release_isolation();
    test_power_states_and_wake_swallow();
    test_batt_log_ring_and_summary();
    test_weight_distribution_and_physics();
    test_adc_button_decoder();
    test_synth_audio();
    test_zh_glyphs_and_bezel_mask();
    printf("ALL HUB HOST TESTS PASSED!\n");
    return 0;
}
