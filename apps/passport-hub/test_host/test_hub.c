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

    // Home navigation wraps cleanly across 3 cartridges.
    btn_event_t ev_down = { BTN_ID_DOWN, BTN_EV_PRESS_DOWN, 1000 };
    btn_event_t ev_up   = { BTN_ID_UP,   BTN_EV_PRESS_DOWN, 2000 };
    hub_handle_button(&hub, &ev_up, 100);
    assert(hub.selected_idx == HUB_APPLET_DIAG);
    hub_handle_button(&hub, &ev_down, 120);
    assert(hub.selected_idx == HUB_APPLET_MONOPOLY);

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

    // Fresh OK press inside Monopoly spins immediately (zero latency).
    btn_event_t ok_down2 = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 2000000 };
    hub_handle_button(&hub, &ok_down2, 2000);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.app_ctx.monopoly.has_rolled);
    assert(hub.app_ctx.monopoly.spinner.history.count == 0u);
    assert(hub.session_rolls == 0u);

    // Exit bar stays 0 before 500ms (aligned with DEC_LONG_PRESS_US); at 500ms+ holding OK cancels spin cleanly!
    (void)hub_tick(&hub, 2450);
    assert(hub.exit_hold_progress == 0.0f && !hub.host_iface.exit_holding);
    assert(hub_next_wakeup_ms(&hub, 2450) == 50);
    (void)hub_tick(&hub, 2850); // 850ms held => halfway ((850-500)/700 = 0.5)
    assert(hub.exit_hold_progress > 0.45f && hub.exit_hold_progress < 0.55f);
    assert(hub.host_iface.exit_holding);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    assert(!hub.app_ctx.monopoly.has_rolled);
    assert(hub.app_ctx.monopoly.spinner.history.count == 0u);
    assert(hub.session_rolls == 0u);
    assert(s_last_sfx != SFX_LOCK_NORMAL && s_last_sfx != SFX_LOCK_HIGH &&
           s_last_sfx != SFX_LOCK_JACKPOT && s_last_sfx != SFX_LOCK_ZERO);

    btn_event_t ok_rel2 = { BTN_ID_OK, BTN_EV_RELEASE, 2900000 };
    hub_handle_button(&hub, &ok_rel2, 2900);
    assert(!hub.ok_held && hub.exit_hold_progress == 0.0f && !hub.host_iface.exit_holding);
    assert(hub_consume_dirty(&hub));
    assert(hub.screen == HUB_SCREEN_APPLET);

    // Monopoly UP/DOWN short-press stays intentionally blank (no accidental switch, no volume change);
    // 500ms long-press UP switches dice mode, long-press DOWN cycles mic trigger mode.
    uint8_t vol_before = hub.volume_idx;
    spinner_mode_t m0 = hub.app_ctx.monopoly.spinner.mode;
    mic_trig_mode_t mic0 = hub.app_ctx.monopoly.mic_mode;
    s_last_sfx = SFX_NONE;
    btn_event_t ev_down_click = { BTN_ID_DOWN, BTN_EV_SHORT_CLICK, 3050000 };
    btn_event_t ev_up_click   = { BTN_ID_UP,   BTN_EV_SHORT_CLICK, 3060000 };
    hub_handle_button(&hub, &ev_down, 3000);
    hub_handle_button(&hub, &ev_down_click, 3050);
    hub_handle_button(&hub, &ev_up, 3060);
    hub_handle_button(&hub, &ev_up_click, 3070);
    assert(hub.app_ctx.monopoly.spinner.mode == m0);
    assert(hub.app_ctx.monopoly.mic_mode == mic0);
    assert(hub.volume_idx == vol_before);
    assert(!hub.app_ctx.monopoly.mode_osd_active && !hub.vol_osd_active);
    assert(s_last_sfx == SFX_NONE);

    // Long-press UP cycles dice mode and stamps fresh prefs_dirty_ms debounce timestamp.
    hub.prefs_dirty = false;
    hub.prefs_dirty_ms = 100u;
    btn_event_t ev_up_long = { BTN_ID_UP, BTN_EV_LONG_PRESS, 3100000 };
    hub_handle_button(&hub, &ev_up_long, 3100);
    assert(hub.app_ctx.monopoly.spinner.mode == (spinner_mode_t)((m0 + 1) % SPINNER_MODE_COUNT));
    assert(hub.volume_idx == vol_before);
    assert(s_last_sfx == SFX_MODE_SWITCH);
    assert(hub.app_ctx.monopoly.mode_osd_active);
    assert(hub.prefs_dirty && hub.prefs_dirty_ms == 3100u);

    // Long-press DOWN cycles mic mode: SINGLE -> DOUBLE -> VOICE -> OFF -> SINGLE (also stamps prefs_dirty_ms).
    hub.prefs_dirty = false;
    btn_event_t ev_down_long = { BTN_ID_DOWN, BTN_EV_LONG_PRESS, 3150000 };
    hub_handle_button(&hub, &ev_down_long, 3150);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_DOUBLE && hub.mic_mode_pref == MIC_TRIG_DOUBLE);
    assert(hub.prefs_dirty && hub.prefs_dirty_ms == 3150u);
    hub_handle_button(&hub, &ev_down_long, 3170);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_VOICE && hub.mic_mode_pref == MIC_TRIG_VOICE);
    assert(strcmp(mic_mode_label_zh(MIC_TRIG_VOICE), "语音") == 0);
    hub_handle_button(&hub, &ev_down_long, 3180);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_OFF && hub.mic_mode_pref == MIC_TRIG_OFF);
    // Acoustic trigger ignored when MIC_TRIG_OFF.
    btn_event_t mic_ev = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 3190000 };
    hub_handle_button(&hub, &mic_ev, 3190);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    // Switch back to SINGLE for live acoustic roll test.
    hub_handle_button(&hub, &ev_down_long, 3200);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_SINGLE);
    // Zero-burn Mode OSD: hub_tick returns false while waiting, then dirties once on expiry.
    assert(!hub_tick(&hub, 3500));
    assert(hub.app_ctx.monopoly.mode_osd_active);
    assert(!hub_tick(&hub, 4450));
    assert(!hub.app_ctx.monopoly.mode_osd_active);
    assert(hub_consume_dirty(&hub));

    // Acoustic trigger spins cleanly when IDLE and ignores while already spinning.
    hub_handle_button(&hub, &mic_ev, 4600);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    uint8_t mic_target = hub.app_ctx.monopoly.spinner.target_value;
    hub_handle_button(&hub, &mic_ev, 4750); // Ignored during SPINNING
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.app_ctx.monopoly.spinner.target_value == mic_target);
    // Cancel / finish spin before slam-stop test.
    (void)hub_tick(&hub, 5120);
    (void)hub_tick(&hub, 6100);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    assert(hub.session_rolls == 1u);

    // Fair slam-stop: spin at 6100 (>150ms cooldown), tap OK at +150ms -> locks immediately!
    btn_event_t ok_down3 = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 6100000 };
    btn_event_t ok_rel3  = { BTN_ID_OK, BTN_EV_RELEASE,    6150000 };
    hub_handle_button(&hub, &ok_down3, 6100);
    uint8_t pre_target = hub.app_ctx.monopoly.spinner.target_value;
    hub_handle_button(&hub, &ok_rel3, 6150);
    btn_event_t ok_slam = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 6250000 };
    hub_handle_button(&hub, &ok_slam, 6250);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_LOCK_FX);
    assert(hub.app_ctx.monopoly.spinner.display_value == pre_target);
    assert(hub.app_ctx.monopoly.spinner.history.count == 2u);
    assert(hub.session_rolls == 2u);
    hub_handle_button(&hub, &ok_rel3, 6300);
    btn_event_t ok_bounce = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 6320000 };
    hub_handle_button(&hub, &ok_bounce, 6320);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_LOCK_FX);
    hub_handle_button(&hub, &ok_rel3, 6350);

    // Consecutive acoustic trigger during LOCK_FX: blocked before 150ms relock cooldown, allowed after!
    btn_event_t mic_ev_early = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 6360000 };
    hub_handle_button(&hub, &mic_ev_early, 6360);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_LOCK_FX);
    btn_event_t mic_ev_relock = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 6430000 };
    hub_handle_button(&hub, &mic_ev_relock, 6430);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    (void)hub_tick(&hub, 6950);
    assert(hub.session_rolls == 3u);
    (void)hub_tick(&hub, 7000);

    // Full 1200ms hold exits cleanly to Home and isolates release.
    btn_event_t ok_down4 = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 7100000 };
    hub_handle_button(&hub, &ok_down4, 7100);
    assert(!hub_tick(&hub, 8300));
    assert(hub.screen == HUB_SCREEN_HOME);
    assert(s_last_sfx == SFX_HUB_EXIT);
    assert(hub.ignore_ok_until_release);
    assert(hub.session_rolls == 3u); // Unpolluted by exit hold!
    hub_handle_button(&hub, &ok_down4, 8150);
    assert(hub.screen == HUB_SCREEN_HOME);
    btn_event_t ok_rel4 = { BTN_ID_OK, BTN_EV_RELEASE, 8200000 };
    hub_handle_button(&hub, &ok_rel4, 8200);
    assert(!hub.ignore_ok_until_release);

    // Enter Board Self-Test (index HUB_APPLET_DIAG = 2) & confirm clean union state.
    hub_handle_button(&hub, &ev_up, 9000);
    assert(hub.selected_idx == HUB_APPLET_DIAG);
    hub_handle_button(&hub, &ok_down, 9100);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == HUB_APPLET_DIAG);
    hub_handle_button(&hub, &ok_rel, 9150);
    assert(hub.app_ctx.diag.pulse_count == 0u);
    hub_handle_button(&hub, &ok_down2, 9200);
    hub_handle_button(&hub, &ok_rel, 9220);
    assert(hub.app_ctx.diag.pulse_count == 1u && s_last_sfx == SFX_DIAG_SCALE);
    hub_handle_button(&hub, &mic_ev, 9250);
    assert(hub.app_ctx.diag.mic_hit_active);
    (void)hub_tick(&hub, 10000);
    assert(!hub.app_ctx.diag.mic_hit_active);

    uint8_t prev_vol = hub.volume_idx;
    btn_event_t up_press = { BTN_ID_UP, BTN_EV_PRESS_DOWN, 10100000 };
    hub_handle_button(&hub, &up_press, 10100);
    assert(hub.volume_idx == prev_vol + 1u);
    assert(s_last_sfx == SFX_VOL_STEP);
    assert(hub.vol_osd_active);
    assert(hub_consume_dirty(&hub));
    (void)hub_tick(&hub, 10600);
    assert(hub.vol_osd_active && !hub_consume_dirty(&hub));
    assert(hub_next_wakeup_ms(&hub, 10600) == 700);
    (void)hub_tick(&hub, 11400);
    assert(!hub.vol_osd_active && hub_consume_dirty(&hub));

    printf("[PASS] Hub lifecycle, exit-hold spin cancel, slam-stop, mode/vol routing & zero-burn OSD\n");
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
    // Verify Jackpot (12) LOCK_FX stays active for 850ms (> 425ms arpeggio).
    {
        spinner_t jsp;
        spinner_init(&jsp, SPINNER_MODE_CYBER_0_12);
        jsp.state = SPINNER_STATE_SPINNING;
        jsp.target_value = 12u;
        jsp.target_tier = SPINNER_TIER_JACKPOT;
        jsp.reel_len = 5u;
        jsp.reel[3] = 12u;
        jsp.state_start_ms = 0u;
        spinner_step_out_t lock_ev = spinner_slam_stop(&jsp, 100u);
        assert(lock_ev.locked_now && lock_ev.locked_value == 12u && lock_ev.anim_active);
        spinner_step_out_t mid = spinner_update(&jsp, 100u + 700u);
        assert(mid.anim_active && jsp.state == SPINNER_STATE_LOCK_FX);
        spinner_step_out_t done = spinner_update(&jsp, 100u + SPINNER_JACKPOT_FX_MS);
        assert(!done.anim_active && jsp.state == SPINNER_STATE_IDLE);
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
        SFX_HUB_ENTER, SFX_HUB_EXIT, SFX_DIAG_SCALE,
        SFX_MODE_SWITCH, SFX_VOL_STEP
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
    // Stress test: simultaneous loud voices cross |x|=39321 and clamp continuously at 26865 (no jump to 31456).
    synth_init(&syn, 100u);
    for (int i = 0; i < 4; ++i) {
        synth_trigger(&syn, SFX_LOCK_NORMAL, 1.0f);
    }
    {
        int32_t peak = 0;
        int64_t frames = 0;
        while (synth_has_active_voices(&syn) && frames < SYNTH_SAMPLE_RATE_HZ * 2) {
            synth_render(&syn, buf, 512);
            for (int f = 0; f < 512; ++f) {
                int32_t a = abs((int)buf[f]);
                assert(a <= 26865);
                if (a > peak) peak = a;
            }
            frames += 512;
        }
        assert(!synth_has_active_voices(&syn));
        assert(peak == 26865); // Confirms overload entered clamp continuously at cubic peak.
        synth_render(&syn, buf, 512);
        for (int f = 0; f < 512; ++f) assert(buf[f] == 0);
    }
    // Verify muted SFX_VOL_STEP (speed < 0) also renders bounded and decays to exact 0.
    synth_init(&syn, 75u);
    synth_trigger(&syn, SFX_VOL_STEP, -1.0f);
    {
        int32_t peak = 0;
        int64_t frames = 0;
        while (synth_has_active_voices(&syn) && frames < SYNTH_SAMPLE_RATE_HZ) {
            synth_render(&syn, buf, 512);
            for (int f = 0; f < 512; ++f) {
                int32_t a = abs((int)buf[f]);
                if (a > peak) peak = a;
            }
            frames += 512;
        }
        assert(!synth_has_active_voices(&syn) && peak > 1000 && peak <= 32767);
    }
    synth_init(&syn, 0u);
    synth_trigger(&syn, SFX_DIAG_SCALE, 1.0f);
    synth_render(&syn, buf, 512);
    for (int f = 0; f < 512; ++f) assert(buf[f] == 0);
    printf("[PASS] synth audio DSP all 11 SFX + jackpot+ratchet stress bounded, zero silence, mute=0\n");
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
                uint8_t b = bm[i];
                while (b) {
                    ink += b & 1u;
                    b >>= 1;
                }
            }
            assert(ink >= 12u);
        }
    }
}

static void test_zh_glyphs_and_bezel_mask(void) {
    zh_font_bind(g_zh_glyphs, g_zh_glyph_count);
    check_string(mic_mode_label_zh(MIC_TRIG_VOICE));
    for (uint8_t i = 0; i < HUB_APPLET_COUNT; ++i) {
        const physlab_applet_t *a = hub_get_applet(i);
        check_string(a->title_zh);
        check_string(a->subtitle_zh);
    }

    hub_t hub;
    hub_init(&hub, 0, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    uint16_t strip[UI_SCREEN_W * 20];
    // Test Home + all 3 applets render cleanly with exact 0 corner pixels.
    for (int mode = 0; mode <= (int)HUB_APPLET_COUNT; ++mode) {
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
    hub.active_idx = HUB_APPLET_DIAG;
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

    printf("[PASS] Chinese UTF-8 glyphs (%u) & R=30 bezel mask across Home + 3 applets\n",
           g_zh_glyph_count);
}

static void test_power_states_and_wake_swallow(void) {
    hub_t hub;
    hub_init(&hub, HUB_APPLET_MONOPOLY, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub_power_backlight_pct(hub.power_state) == 65u);

    btn_event_t ok_down = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 100000 };
    btn_event_t ok_rel  = { BTN_ID_OK, BTN_EV_RELEASE,    200000 };
    btn_event_t ok_clk  = { BTN_ID_OK, BTN_EV_SHORT_CLICK, 200000 };
    btn_event_t ok_lng  = { BTN_ID_OK, BTN_EV_LONG_PRESS, 600000 };
    btn_event_t mic_ev  = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 700000 };

    // 1. Monopoly stay-awake: dims after 30 s to 25%, never auto-sleeps even after 10 min.
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == HUB_APPLET_MONOPOLY);
    assert(!hub.app_ctx.monopoly.has_rolled);

    (void)hub_tick(&hub, 150 + 29950);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub_next_power_ms(&hub, 150 + 29950) > 0);
    (void)hub_tick(&hub, 150 + HUB_MONOPOLY_DIM_MS);
    assert(hub.power_state == HUB_PWR_DIM);
    assert(hub_power_backlight_pct(hub.power_state) == 25u);
    assert(hub_next_power_ms(&hub, 150 + HUB_MONOPOLY_DIM_MS) == -1);

    // Still DIM (never SLEEP) after 10 minutes idle!
    (void)hub_tick(&hub, 150 + 600000u);
    assert(hub.power_state == HUB_PWR_DIM);
    assert(hub_next_power_ms(&hub, 150 + 600000u) == -1);

    // Voice/mic trigger while Monopoly DIM after 10 min idle restores 65% and spins immediately.
    hub_handle_button(&hub, &mic_ev, 150 + 600100u);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    (void)hub_tick(&hub, 150 + 600600u);
    assert(hub.session_rolls == 1u);
    (void)hub_tick(&hub, 150 + 601600u);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);

    // Dim again after 30 s, then pressing OK restores ACTIVE and spins immediately.
    (void)hub_tick(&hub, 150 + 601600u + HUB_MONOPOLY_DIM_MS);
    assert(hub.power_state == HUB_PWR_DIM);
    hub_handle_button(&hub, &ok_down, 150 + 632000u);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    hub_handle_button(&hub, &ok_rel, 150 + 632050u);
    assert(hub_tick(&hub, 150 + 632200u));
    assert(hub.power_state == HUB_PWR_ACTIVE);
    (void)hub_tick(&hub, 150 + 632600u);
    assert(hub.session_rolls == 2u);

    // 2. Home keeps 3-stage sleep (15 s dim + 2 min sleep) & wake-key swallow guard.
    hub_init(&hub, HUB_APPLET_MONOPOLY, HUB_DEFAULT_VOL_IDX, 0, 2, 3, 4, 5);
    assert(hub.screen == HUB_SCREEN_HOME && hub.power_state == HUB_PWR_ACTIVE);
    (void)hub_tick(&hub, 14950u);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub_next_power_ms(&hub, 14950u) == 50);
    (void)hub_tick(&hub, HUB_IDLE_DIM_MS);
    assert(hub.power_state == HUB_PWR_DIM);
    assert(hub_next_power_ms(&hub, HUB_IDLE_DIM_MS) == (int32_t)(HUB_IDLE_SLEEP_MS - HUB_IDLE_DIM_MS));
    assert(!hub_tick(&hub, HUB_IDLE_SLEEP_MS));
    assert(hub.power_state == HUB_PWR_SLEEP);
    assert(hub_power_backlight_pct(hub.power_state) == 0u);
    assert(hub_next_power_ms(&hub, HUB_IDLE_SLEEP_MS) == -1);

    // Wake press (OK) wakes cleanly AND swallows entire press/long/click/release cycle!
    hub_handle_button(&hub, &ok_down, 200000u);
    assert(hub.power_state == HUB_PWR_ACTIVE);
    assert(hub.wake_swallow_btn == (int8_t)BTN_ID_OK);
    assert(hub.screen == HUB_SCREEN_HOME);
    hub_handle_button(&hub, &ok_lng, 200500u);
    hub_handle_button(&hub, &ok_clk, 200600u);
    assert(hub.screen == HUB_SCREEN_HOME);
    hub_handle_button(&hub, &ok_rel, 200700u);
    assert(hub.wake_swallow_btn == -1);
    assert(hub.screen == HUB_SCREEN_HOME);

    // Subsequent fresh OK enters normally.
    hub_handle_button(&hub, &ok_down, 201000u);
    hub_handle_button(&hub, &ok_rel, 201060u);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == HUB_APPLET_MONOPOLY);

    // 3. Board Diag passive 20 Hz polling still dims at 15 s and sleeps at 2 min.
    hub_init(&hub, HUB_APPLET_DIAG, HUB_DEFAULT_VOL_IDX, 0, 5, 6, 7, 8);
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.active_idx == HUB_APPLET_DIAG);
    assert(hub_tick(&hub, 15150)); // returns true (live diag), still transitions to DIM
    assert(hub.power_state == HUB_PWR_DIM);
    assert(!hub_tick(&hub, 120150));
    assert(hub.power_state == HUB_PWR_SLEEP);

    // 4. Order Draw still dims at 15 s and sleeps at 2 min.
    hub_init(&hub, HUB_APPLET_ORDER, HUB_DEFAULT_VOL_IDX, 0, 9, 10, 11, 12);
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.active_idx == HUB_APPLET_ORDER);
    (void)hub_tick(&hub, 150 + HUB_IDLE_DIM_MS);
    assert(hub.power_state == HUB_PWR_DIM);
    assert(!hub_tick(&hub, 150 + HUB_IDLE_SLEEP_MS));
    assert(hub.power_state == HUB_PWR_SLEEP);

    printf("[PASS] power SM (Monopoly stay-awake 30s dim; Home/Order/Diag 15s->2m sleep) & wake-key swallow\n");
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

static void test_mic_trigger_api_boundaries(void) {
    mic_trigger_t mt;
    int16_t pcm[MIC_FRAME_SAMPLES];
    memset(pcm, 0, sizeof(pcm));

    // NULL / zero-count guards must fail safe without crashing.
    assert(mic_trigger_process(NULL, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    mic_trigger_init(&mt, MIC_TRIG_SINGLE);
    assert(mic_trigger_process(&mt, NULL, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    assert(mic_trigger_process(&mt, pcm, 0u, false) == MIC_EV_NONE);

    // MIC_TRIG_OFF and MIC_TRIG_VOICE never trigger knock detector even on strong knocks.
    mic_trig_mode_t quiet_modes[2] = { MIC_TRIG_OFF, MIC_TRIG_VOICE };
    for (int qi = 0; qi < 2; ++qi) {
        mic_trigger_init(&mt, quiet_modes[qi]);
        for (int f = 0; f < 30; ++f) {
            memset(pcm, 0, sizeof(pcm));
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        for (int f = 0; f < 8; ++f) {
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
                pcm[i] = (int16_t)(sinf(2.0f * 3.14159265f * 320.0f * (float)(f * (int)MIC_FRAME_SAMPLES + (int)i) / 24000.0f) *
                                   9000.0f * expf(-(float)(f * (int)MIC_FRAME_SAMPLES + (int)i) / 200.0f));
            }
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        assert(mt.status.trigger_count == 0u);
    }

    // Monopoly accepts BTN_EV_MIC_TRIGGER when mic_mode == MIC_TRIG_VOICE.
    {
        hub_t vhub;
        hub_init(&vhub, HUB_APPLET_MONOPOLY, HUB_DEFAULT_VOL_IDX, 0, 7, 8, 9, 10);
        hub_set_mic_mode_pref(&vhub, MIC_TRIG_VOICE);
        btn_event_t ok_down = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 1000 };
        btn_event_t ok_rel  = { BTN_ID_OK, BTN_EV_RELEASE, 2000 };
        btn_event_t mic_ev  = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 5000 };
        hub_handle_button(&vhub, &ok_down, 100);
        hub_handle_button(&vhub, &ok_rel, 150);
        assert(vhub.app_ctx.monopoly.mic_mode == MIC_TRIG_VOICE);
        hub_handle_button(&vhub, &mic_ev, 300);
        assert(vhub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    }

    // mic_trigger_set_mode clears any pending second-knock state; reset keeps mode and zeroes count.
    mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
    for (int f = 0; f < 30; ++f) {
        memset(pcm, 0, sizeof(pcm));
        (void)mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false);
    }
    mic_event_t ev = MIC_EV_NONE;
    for (int f = 0; f < 6; ++f) {
        for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
            int32_t idx = f * (int)MIC_FRAME_SAMPLES + (int)i;
            float env = (idx < 24) ? ((float)idx / 24.0f) : expf(-(float)(idx - 24) / 200.0f);
            pcm[i] = (int16_t)(sinf(2.0f * 3.14159265f * 320.0f * (float)idx / 24000.0f) * 9000.0f * env);
        }
        mic_event_t r = mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false);
        if (r != MIC_EV_NONE) ev = r;
    }
    assert(ev == MIC_EV_FIRST_KNOCK && mt.status.pending_second);
    mic_trigger_set_mode(&mt, MIC_TRIG_SINGLE);
    assert(!mt.status.pending_second && mt.mode == MIC_TRIG_SINGLE);
    mic_trigger_reset(&mt);
    assert(mt.mode == MIC_TRIG_SINGLE && mt.status.trigger_count == 0u && !mt.status.pending_second);

    printf("[PASS] mic trigger API boundaries (NULL/0, OFF suppression, set_mode & reset)\n");
}

static void feed_btn_ms(hub_t *hub, btn_decoder_t *dec, int mv, uint32_t t_ms) {
    btn_event_t ev[4];
    int n = btn_decoder_step(dec, mv, (int64_t)t_ms * 1000LL, ev, 4);
    for (int i = 0; i < n; ++i) hub_handle_button(hub, &ev[i], t_ms);
    (void)hub_tick(hub, t_ms);
}

static void test_btn_decoder_short_tap_not_canceled(void) {
    // 1. Monopoly: 220 ms OK tap (release confirms at 340 ms = 300 ms post PRESS_DOWN) must NOT cancel spin.
    hub_t hub;
    btn_decoder_t dec;
    hub_init(&hub, HUB_APPLET_MONOPOLY, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    btn_decoder_init(&dec);
    for (uint32_t t = 0; t <= 100; t += 10) feed_btn_ms(&hub, &dec, 600, t);
    for (uint32_t t = 110; t <= 300; t += 10) feed_btn_ms(&hub, &dec, 3300, t);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == HUB_APPLET_MONOPOLY);

    for (uint32_t t = 400; t <= 620; t += 10) feed_btn_ms(&hub, &dec, 600, t);   // 220 ms press
    for (uint32_t t = 630; t <= 800; t += 10) feed_btn_ms(&hub, &dec, 3300, t);  // release confirmed @ 740
    assert(!hub.host_iface.exit_holding);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    for (uint32_t t = 810; t <= 1000; t += 10) (void)hub_tick(&hub, t);
    assert(hub.session_rolls == 1u);

    // 2. Order Draw: 220 ms OK tap in READY must flip (not dropped by exit_holding); 650 ms hold aborts start.
    hub_init(&hub, HUB_APPLET_ORDER, HUB_DEFAULT_VOL_IDX, 0, 5, 6, 7, 8);
    btn_decoder_init(&dec);
    for (uint32_t t = 0; t <= 100; t += 10) feed_btn_ms(&hub, &dec, 600, t);
    for (uint32_t t = 110; t <= 300; t += 10) feed_btn_ms(&hub, &dec, 3300, t);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == HUB_APPLET_ORDER);
    assert(hub.app_ctx.order.state == ORDER_STATE_SETUP);

    // 650 ms hold (> HUB_EXIT_SHOW_MS=500) in SETUP raises exit_holding and must NOT start round.
    for (uint32_t t = 400; t <= 1050; t += 10) feed_btn_ms(&hub, &dec, 600, t);
    assert(hub.host_iface.exit_holding);
    for (uint32_t t = 1060; t <= 1250; t += 10) feed_btn_ms(&hub, &dec, 3300, t);
    assert(hub.app_ctx.order.state == ORDER_STATE_SETUP && !hub.host_iface.exit_holding);

    // 220 ms tap starts round cleanly, then after start guard another 220 ms tap flips cleanly.
    for (uint32_t t = 1300; t <= 1520; t += 10) feed_btn_ms(&hub, &dec, 600, t);
    for (uint32_t t = 1530; t <= 1700; t += 10) feed_btn_ms(&hub, &dec, 3300, t);
    assert(hub.app_ctx.order.state == ORDER_STATE_READY);

    for (uint32_t t = 2100; t <= 2320; t += 10) feed_btn_ms(&hub, &dec, 600, t);
    for (uint32_t t = 2330; t <= 2500; t += 10) feed_btn_ms(&hub, &dec, 3300, t);
    assert(hub.app_ctx.order.state == ORDER_STATE_FLIPPING);
    assert(!hub.host_iface.exit_holding);

    printf("[PASS] btn_decoder + Hub timing (220ms short tap preserved, 650ms hold aborts start)\n");
}

static void test_order_draw_cartridge(void) {
    // 1. 10,000 unbiased online Fisher-Yates draws for N=5 and N=12.
    hub_rng_t rng;
    hub_rng_seed(&rng, 0x123456789abcdef0ULL, 0xfedcba9876543210ULL, 42ULL, 99ULL);
    const uint8_t ns[2] = { 5u, 12u };
    for (int ci = 0; ci < 2; ++ci) {
        uint8_t n = ns[ci];
        uint32_t first_hist[ORDER_MAX_PLAYERS] = {0};
        uint8_t deck[ORDER_MAX_PLAYERS];
        for (uint32_t trial = 0; trial < 10000u; ++trial) {
            order_deck_init(deck, n);
            for (uint8_t idx = 0; idx < n; ++idx) {
                order_deck_draw_at(deck, n, idx, &rng, (uint64_t)trial * 1315423911ULL + idx);
            }
            uint32_t seen = 0u;
            for (uint8_t i = 0; i < n; ++i) {
                assert(deck[i] >= 1u && deck[i] <= n);
                uint32_t bit = 1u << (deck[i] - 1u);
                assert((seen & bit) == 0u); // Zero duplicates!
                seen |= bit;
            }
            assert(seen == ((1u << n) - 1u));
            first_hist[deck[0] - 1u]++;
        }
        double expected = 10000.0 / (double)n;
        for (uint8_t v = 0; v < n; ++v) {
            assert(fabs((double)first_hist[v] - expected) < expected * 0.14);
        }
    }

    // 2. Option A deterministic state machine + anti-mistake guards + mic ignored.
    hub_t hub;
    hub_init(&hub, HUB_APPLET_ORDER, HUB_DEFAULT_VOL_IDX, 0, 11, 22, 33, 44);
    hub_set_sfx_callback(&hub, record_sfx, NULL);

    btn_event_t ok_down = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 1000 };
    btn_event_t ok_clk  = { BTN_ID_OK, BTN_EV_SHORT_CLICK, 1200 };
    btn_event_t ok_rel  = { BTN_ID_OK, BTN_EV_RELEASE, 1200 };
    btn_event_t up_down = { BTN_ID_UP, BTN_EV_PRESS_DOWN, 2000 };
    btn_event_t dn_down = { BTN_ID_DOWN, BTN_EV_PRESS_DOWN, 3000 };
    btn_event_t up_long = { BTN_ID_UP, BTN_EV_LONG_PRESS, 4000 };
    btn_event_t mic_ev  = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 5000 };

    // Enter 抽顺位 from Home.
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.screen == HUB_SCREEN_APPLET && hub.active_idx == HUB_APPLET_ORDER);
    order_app_ctx_t *oc = &hub.app_ctx.order;
    assert(oc->state == ORDER_STATE_SETUP && oc->player_count == ORDER_DEFAULT_PLAYERS);

    // Clamp [2, 12] + boundary SFX.
    for (int i = 0; i < 6; ++i) hub_handle_button(&hub, &dn_down, (uint32_t)(200 + i * 10));
    assert(oc->player_count == ORDER_MIN_PLAYERS && s_last_sfx == SFX_VOL_STEP);
    for (int i = 0; i < 12; ++i) hub_handle_button(&hub, &up_down, (uint32_t)(300 + i * 10));
    assert(oc->player_count == ORDER_MAX_PLAYERS && s_last_sfx == SFX_VOL_STEP);
    // Set N=3 for brisk full-round test.
    for (int i = 0; i < 9; ++i) hub_handle_button(&hub, &dn_down, (uint32_t)(500 + i * 10));
    assert(oc->player_count == 3u);

    // Mic ignored in SETUP.
    hub_handle_button(&hub, &mic_ev, 650);
    assert(oc->state == ORDER_STATE_SETUP);

    // Start round -> READY (card back). Saves order_players_pref = 3.
    hub_handle_button(&hub, &ok_clk, 800);
    assert(oc->state == ORDER_STATE_READY && oc->drawn_count == 0u && hub.order_players_pref == 3u);

    // Mic, UP/DOWN short-press, and early bounce (<350 ms start guard) all ignored in READY.
    hub_handle_button(&hub, &mic_ev, 900);
    hub_handle_button(&hub, &up_down, 910);
    hub_handle_button(&hub, &dn_down, 920);
    hub_handle_button(&hub, &ok_clk, 1000);
    assert(oc->state == ORDER_STATE_READY && oc->drawn_count == 0u);

    // Long-press UP returns to SETUP, then restart round.
    hub_handle_button(&hub, &up_long, 1200);
    assert(oc->state == ORDER_STATE_SETUP);
    hub_handle_button(&hub, &ok_clk, 1300);
    assert(oc->state == ORDER_STATE_READY);

    // Draw all 3 players (single-step live slot flow: READY -> FLIPPING -> REVEALED -> ... -> DONE).
    uint32_t t = 1700;
    for (uint8_t p = 0; p < 3u; ++p) {
        hub_handle_button(&hub, &ok_clk, t);
        assert(oc->state == ORDER_STATE_FLIPPING);
        assert(hub_tick(&hub, t + 100u));
        assert(oc->state == ORDER_STATE_FLIPPING);
        hub_handle_button(&hub, &mic_ev, t + 120u);
        hub_handle_button(&hub, &ok_clk, t + 130u);
        assert(oc->state == ORDER_STATE_FLIPPING);
        assert(!hub_tick(&hub, t + ORDER_FLIP_MS));
        assert(oc->drawn_count == (uint8_t)(p + 1u));
        uint32_t rev_t = t + ORDER_FLIP_MS;

        if (p + 1u < 3u) {
            assert(oc->state == ORDER_STATE_REVEALED);
            // Early double-tap (<600 ms step guard) MUST be ignored!
            hub_handle_button(&hub, &ok_clk, rev_t + 300u);
            assert(oc->state == ORDER_STATE_REVEALED && oc->drawn_count == (uint8_t)(p + 1u));
            // Mic & UP/DOWN short-press ignored while revealed.
            hub_handle_button(&hub, &mic_ev, rev_t + 350u);
            hub_handle_button(&hub, &dn_down, rev_t + 360u);
            assert(oc->state == ORDER_STATE_REVEALED && oc->drawn_count == (uint8_t)(p + 1u));
            t = rev_t + ORDER_STEP_GUARD_MS + 20u;
        } else {
            // Last player flips directly into DONE (no extra click!).
            assert(oc->state == ORDER_STATE_DONE && s_last_sfx == SFX_LOCK_JACKPOT);
            t = rev_t;
        }
    }

    // Confirm drawn permutation is exact {1,2,3}.
    uint32_t seen = (1u << (oc->deck[0] - 1u)) | (1u << (oc->deck[1] - 1u)) | (1u << (oc->deck[2] - 1u));
    assert(seen == 0x7u);

    // DONE guard (<600 ms) blocks early OK, then reshuffles cleanly; UP returns to SETUP.
    hub_handle_button(&hub, &ok_clk, t + 250u);
    assert(oc->state == ORDER_STATE_DONE);
    hub_handle_button(&hub, &ok_clk, t + ORDER_STEP_GUARD_MS + 20u);
    assert(oc->state == ORDER_STATE_READY && oc->drawn_count == 0u);
    hub_handle_button(&hub, &up_long, t + 900u);
    assert(oc->state == ORDER_STATE_SETUP);

    printf("[PASS] order draw cartridge (Fisher-Yates 10k x2, live slots, 350/600ms guards, mic ignore)\n");
}

int main(void) {
    test_hub_lifecycle_and_release_isolation();
    test_power_states_and_wake_swallow();
    test_batt_log_ring_and_summary();
    test_weight_distribution_and_physics();
    test_adc_button_decoder();
    test_btn_decoder_short_tap_not_canceled();
    test_synth_audio();
    test_mic_trigger_api_boundaries();
    test_order_draw_cartridge();
    test_zh_glyphs_and_bezel_mask();
    printf("ALL HUB HOST TESTS PASSED!\n");
    return 0;
}
