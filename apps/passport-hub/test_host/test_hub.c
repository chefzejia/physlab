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

    // Exit bar stays 0 before 300ms; at 300ms+ holding OK cancels accidental spin cleanly!
    (void)hub_tick(&hub, 2250);
    assert(hub.exit_hold_progress == 0.0f && !hub.host_iface.exit_holding);
    assert(hub_next_wakeup_ms(&hub, 2250) == 50);
    (void)hub_tick(&hub, 2650); // 650ms held => halfway (350/700 = 0.5)
    assert(hub.exit_hold_progress > 0.45f && hub.exit_hold_progress < 0.55f);
    assert(hub.host_iface.exit_holding);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    assert(!hub.app_ctx.monopoly.has_rolled);
    assert(hub.app_ctx.monopoly.spinner.history.count == 0u);
    assert(hub.session_rolls == 0u);
    assert(s_last_sfx != SFX_LOCK_NORMAL && s_last_sfx != SFX_LOCK_HIGH &&
           s_last_sfx != SFX_LOCK_JACKPOT && s_last_sfx != SFX_LOCK_ZERO);

    btn_event_t ok_rel2 = { BTN_ID_OK, BTN_EV_RELEASE, 2700000 };
    hub_handle_button(&hub, &ok_rel2, 2700);
    assert(!hub.ok_held && hub.exit_hold_progress == 0.0f && !hub.host_iface.exit_holding);
    assert(hub_consume_dirty(&hub));
    assert(hub.screen == HUB_SCREEN_APPLET);

    // Monopoly UP/DOWN short-press stays intentionally blank (no accidental switch, no volume change);
    // 500ms long-press UP switches dice mode, long-press DOWN cycles mic trigger mode.
    uint8_t vol_before = hub.volume_idx;
    spinner_mode_t m0 = hub.app_ctx.monopoly.spinner.mode;
    mic_trig_mode_t mic0 = hub.app_ctx.monopoly.mic_mode;
    s_last_sfx = SFX_NONE;
    btn_event_t ev_down_click = { BTN_ID_DOWN, BTN_EV_SHORT_CLICK, 2850000 };
    btn_event_t ev_up_click   = { BTN_ID_UP,   BTN_EV_SHORT_CLICK, 2860000 };
    hub_handle_button(&hub, &ev_down, 2800);
    hub_handle_button(&hub, &ev_down_click, 2850);
    hub_handle_button(&hub, &ev_up, 2860);
    hub_handle_button(&hub, &ev_up_click, 2870);
    assert(hub.app_ctx.monopoly.spinner.mode == m0);
    assert(hub.app_ctx.monopoly.mic_mode == mic0);
    assert(hub.volume_idx == vol_before);
    assert(!hub.app_ctx.monopoly.mode_osd_active && !hub.vol_osd_active);
    assert(s_last_sfx == SFX_NONE);

    // Long-press UP cycles dice mode.
    btn_event_t ev_up_long = { BTN_ID_UP, BTN_EV_LONG_PRESS, 2900000 };
    hub_handle_button(&hub, &ev_up_long, 2900);
    assert(hub.app_ctx.monopoly.spinner.mode == (spinner_mode_t)((m0 + 1) % SPINNER_MODE_COUNT));
    assert(hub.volume_idx == vol_before);
    assert(s_last_sfx == SFX_MODE_SWITCH);
    assert(hub.app_ctx.monopoly.mode_osd_active);

    // Long-press DOWN cycles mic mode: SINGLE -> DOUBLE -> OFF -> SINGLE.
    btn_event_t ev_down_long = { BTN_ID_DOWN, BTN_EV_LONG_PRESS, 2950000 };
    hub_handle_button(&hub, &ev_down_long, 2950);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_DOUBLE && hub.mic_mode_pref == MIC_TRIG_DOUBLE);
    hub_handle_button(&hub, &ev_down_long, 2980);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_OFF && hub.mic_mode_pref == MIC_TRIG_OFF);
    // Acoustic trigger ignored when MIC_TRIG_OFF.
    btn_event_t mic_ev = { BTN_ID_MIC, BTN_EV_MIC_TRIGGER, 2990000 };
    hub_handle_button(&hub, &mic_ev, 2990);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_IDLE);
    // Switch back to SINGLE for live acoustic roll test.
    hub_handle_button(&hub, &ev_down_long, 3000);
    assert(hub.app_ctx.monopoly.mic_mode == MIC_TRIG_SINGLE);
    // Zero-burn Mode OSD: hub_tick returns false while waiting, then dirties once on expiry.
    assert(!hub_tick(&hub, 3300));
    assert(hub.app_ctx.monopoly.mode_osd_active);
    assert(!hub_tick(&hub, 4250));
    assert(!hub.app_ctx.monopoly.mode_osd_active);
    assert(hub_consume_dirty(&hub));

    // Acoustic trigger spins cleanly when IDLE and ignores while already spinning.
    hub_handle_button(&hub, &mic_ev, 4400);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    uint8_t mic_target = hub.app_ctx.monopoly.spinner.target_value;
    hub_handle_button(&hub, &mic_ev, 4550); // Ignored during SPINNING
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.app_ctx.monopoly.spinner.target_value == mic_target);
    // Cancel / finish spin before slam-stop test.
    (void)hub_tick(&hub, 4920);
    (void)hub_tick(&hub, 5900);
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

    // Full 1000ms hold exits cleanly to Home and isolates release.
    btn_event_t ok_down4 = { BTN_ID_OK, BTN_EV_PRESS_DOWN, 7100000 };
    hub_handle_button(&hub, &ok_down4, 7100);
    assert(!hub_tick(&hub, 8100));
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
                ink += (bm[i] >> 4) + (bm[i] & 0x0Fu);
            }
            assert(ink > 80u);
        }
    }
}

static void test_zh_glyphs_and_bezel_mask(void) {
    zh_font_bind(g_zh_glyphs, g_zh_glyph_count);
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
        "记录", "音量", "静音", "长按上切模式 下切声控", "上下调音量",
        "声控", "关", "单拍", "双拍", "麦克风", "待机", "触发", "闭锁",
        "按键", "松开", "上键", "下键", "确定",
        "电池", "未检测", "喇叭", "按确定试音",
        "屏幕", "红", "绿", "蓝", "白", "长按确定返回",
        "抽顺位", "传机盲抽", "选择人数", "上下调人数", "按确定开始抽签",
        "第", "位", "翻牌", "长按上改人数", "号",
        "按确定盖牌交棒", "按确定看结果", "本轮全员顺位", "确定重抽", "上下改人",
        "人", "抽签",
    };
    for (size_t i = 0; i < sizeof(ui_strings) / sizeof(ui_strings[0]); ++i) {
        check_string(ui_strings[i]);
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
    hub_handle_button(&hub, &ok_rel, 20050);
    // Active spin keeps device awake and resets idle timer.
    assert(hub_tick(&hub, 20200));
    assert(hub.power_state == HUB_PWR_ACTIVE);
    // Finish spin + lock_fx (jackpot can last 850ms).
    (void)hub_tick(&hub, 20600);
    assert(hub.session_rolls == 1u);
    (void)hub_tick(&hub, 21600);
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

    // Subsequent fresh OK tap spins normally; session_rolls increments when locked.
    hub_handle_button(&hub, &ok_down, 201000);
    hub_handle_button(&hub, &ok_rel, 201060);
    assert(hub.app_ctx.monopoly.spinner.state == SPINNER_STATE_SPINNING);
    assert(hub.session_rolls == rolls_before);
    (void)hub_tick(&hub, 201550);
    assert(hub.session_rolls == rolls_before + 1u);

    // Verify board_diag passive 20Hz polling does NOT prevent dim/sleep.
    hub_handle_button(&hub, &ok_rel, 201100);
    hub_init(&hub, HUB_APPLET_DIAG, HUB_DEFAULT_VOL_IDX, 0, 5, 6, 7, 8);
    hub_handle_button(&hub, &ok_down, 100);
    hub_handle_button(&hub, &ok_rel, 150);
    assert(hub.active_idx == HUB_APPLET_DIAG);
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

static void test_mic_trigger_dsp(void) {
    int16_t pcm[MIC_FRAME_SAMPLES];
    mic_trigger_t mt;
    uint32_t rng = 0x13579bdfu;

    // Helper: fill +18 dB ambient noise (~50 peak, MAV ~25).
    #define FILL_AMBIENT() do { \
        for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) { \
            rng = rng * 1664525u + 1013904223u; \
            pcm[i] = (int16_t)(((int32_t)(rng >> 16) % 101) - 50); \
        } \
    } while (0)

    // Helper: synthesize one table knock with configurable amplitude, offset, tau, freq.
    mic_status_t ev_status;
    memset(&ev_status, 0, sizeof(ev_status));
    #define SEND_KNOCK_EX(mode_mt, speaker_flag, amp, offset_samples, tau_samples, freq_hz, frames, out_ev) do { \
        uint32_t total_f = (frames); \
        for (uint32_t kf = 0; kf < total_f; ++kf) { \
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) { \
                int32_t raw_idx = (int32_t)(kf * MIC_FRAME_SAMPLES + i) - (int32_t)(offset_samples); \
                float s = 0.0f; \
                if (raw_idx >= 0) { \
                    float idx = (float)raw_idx; \
                    float env = (raw_idx < 24) ? (idx / 24.0f) : expf(-(idx - 24.0f) / (float)(tau_samples)); \
                    s = sinf(2.0f * 3.14159265f * (float)(freq_hz) * idx / 24000.0f) * (float)(amp) * env; \
                } else { \
                    rng = rng * 1664525u + 1013904223u; \
                    s = (float)(((int32_t)(rng >> 16) % 101) - 50); \
                } \
                if (s > 32767.0f) s = 32767.0f; \
                if (s < -32767.0f) s = -32767.0f; \
                pcm[i] = (int16_t)s; \
            } \
            mic_event_t r__ = mic_trigger_process(&(mode_mt), pcm, MIC_FRAME_SAMPLES, (speaker_flag)); \
            if (r__ != MIC_EV_NONE) { \
                (out_ev) = r__; \
                ev_status = (mode_mt).status; \
            } \
        } \
    } while (0)

    #define SEND_KNOCK(mode_mt, speaker_flag, out_ev) \
        SEND_KNOCK_EX((mode_mt), (speaker_flag), 9000.0f, 0u, 200.0f, 320.0f, 6u, (out_ev))

    // 1. Ambient noise warmup & steady tracking -> 0 triggers.
    mic_trigger_init(&mt, MIC_TRIG_SINGLE);
    for (int f = 0; f < 60; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    assert(mt.status.floor_mav >= 20 && mt.status.floor_mav <= 80);

    // 2. Sustained loud speech/laughter (450 ms modulated harmonic tone) -> 0 triggers!
    uint32_t sample_idx = 0u;
    for (int f = 0; f < 42; ++f) {
        for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
            float t = (float)sample_idx++ / 24000.0f;
            float w = 0.50f * sinf(2.0f * 3.14159265f * 220.0f * t) +
                      0.32f * sinf(2.0f * 3.14159265f * 440.0f * t) +
                      0.18f * sinf(2.0f * 3.14159265f * 660.0f * t);
            pcm[i] = (int16_t)(w * 2800.0f);
        }
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    for (int f = 0; f < 40; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }

    // 3. Plosive speech burst (frame 0 peak ~4200, crest >= 2.8) + 150 ms vowel (~2400) -> 0 triggers in SINGLE & DOUBLE!
    for (int mode_i = 0; mode_i < 2; ++mode_i) {
        mic_trigger_init(&mt, (mode_i == 0) ? MIC_TRIG_SINGLE : MIC_TRIG_DOUBLE);
        for (int f = 0; f < 30; ++f) {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        uint32_t p_idx = 0u;
        for (int f = 0; f < 16; ++f) {
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
                float t = (float)p_idx / 24000.0f;
                float vowel = (0.60f * sinf(2.0f * 3.14159265f * 220.0f * t) +
                               0.40f * sinf(2.0f * 3.14159265f * 440.0f * t)) * 2400.0f;
                if (f == 0 && i >= 120u && i < 144u) {
                    float spike = sinf(2.0f * 3.14159265f * 600.0f * t) * 4200.0f;
                    vowel = spike;
                }
                if (vowel > 32767.0f) vowel = 32767.0f;
                if (vowel < -32767.0f) vowel = -32767.0f;
                pcm[i] = (int16_t)vowel;
                p_idx++;
            }
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        assert(mt.status.trigger_count == 0u);
    }

    // 4. High-frequency fricative/clatter impulse (4500 Hz burst, peak ~6000, zcr > 65) -> 0 triggers!
    mic_trigger_init(&mt, MIC_TRIG_SINGLE);
    for (int f = 0; f < 30; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    {
        uint16_t hf_max_zcr = 0u;
        bool hf_entered_cand = false;
        for (uint32_t kf = 0; kf < 6u; ++kf) {
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
                float idx = (float)(kf * MIC_FRAME_SAMPLES + i);
                float env = (idx < 24.0f) ? (idx / 24.0f) : expf(-(idx - 24.0f) / 150.0f);
                float s = sinf(2.0f * 3.14159265f * 4500.0f * idx / 24000.0f) * 6000.0f * env;
                pcm[i] = (int16_t)s;
            }
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
            if (mt.cand_active) hf_entered_cand = true;
            if (mt.status.last_zcr > hf_max_zcr) hf_max_zcr = mt.status.last_zcr;
        }
        assert(mt.status.trigger_count == 0u);
        assert(hf_entered_cand && hf_max_zcr > 65u);
    }

    // 5. Speaker active + 150 ms echo tail with huge spike -> 0 triggers (echo blanking)!
    for (int f = 0; f < 5; ++f) {
        for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) pcm[i] = (i & 1) ? 20000 : -20000;
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, true) == MIC_EV_NONE);
        assert(mt.status.blanked);
    }
    for (int f = 0; f < 14; ++f) {
        mic_event_t ev = MIC_EV_NONE;
        if (f == 4) {
            SEND_KNOCK(mt, false, ev);
            assert(ev == MIC_EV_NONE);
        } else {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
    }
    for (int f = 0; f < 25; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }

    // 6. Sharp single table knock -> triggers in SINGLE mode.
    {
        mic_event_t ev = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev);
        if (ev != MIC_EV_TRIGGER) {
            fprintf(stderr, "Single knock missed: mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%%\n",
                    mt.status.last_mav, mt.status.last_peak,
                    mt.status.last_crest_x10 / 10u, mt.status.last_crest_x10 % 10u,
                    mt.status.last_zcr, mt.status.last_tail_pct);
        }
        assert(ev == MIC_EV_TRIGGER && mt.status.trigger_count == 1u);
    }

    // 6b. Frame-0-aligned 15 ms ringdown knock (tau=360, crest ~1.9) -> triggers (frame-phase invariant!).
    mic_trigger_init(&mt, MIC_TRIG_SINGLE);
    for (int f = 0; f < 30; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    {
        mic_event_t ev = MIC_EV_NONE;
        memset(&ev_status, 0, sizeof(ev_status));
        SEND_KNOCK_EX(mt, false, 9000.0f, 0u, 360.0f, 320.0f, 6u, ev);
        assert(ev == MIC_EV_TRIGGER && ev_status.last_crest_x10 < 28u && ev_status.last_tail_pct <= 50u);
    }

    // 7. Hard-clipped desk slam (peak=32767, flat crest < 2.8) -> triggers cleanly!
    mic_trigger_init(&mt, MIC_TRIG_SINGLE);
    for (int f = 0; f < 30; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    {
        mic_event_t ev = MIC_EV_NONE;
        memset(&ev_status, 0, sizeof(ev_status));
        SEND_KNOCK_EX(mt, false, 65000.0f, 0u, 200.0f, 320.0f, 6u, ev);
        if (ev != MIC_EV_TRIGGER) {
            fprintf(stderr, "Clipped slam missed: mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%%\n",
                    mt.status.last_mav, mt.status.last_peak,
                    mt.status.last_crest_x10 / 10u, mt.status.last_crest_x10 % 10u,
                    mt.status.last_zcr, mt.status.last_tail_pct);
        }
        assert(ev == MIC_EV_TRIGGER && ev_status.last_peak == 32767 && ev_status.last_crest_x10 < 28u);
    }

    // 8. DOUBLE mode: brisk ~130 ms double-knock with frame-straddled 1st knock & softer 2nd knock (~2800).
    mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
    for (int f = 0; f < 30; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    {
        mic_event_t ev1 = MIC_EV_NONE;
        SEND_KNOCK_EX(mt, false, 9000.0f, 180u, 180.0f, 320.0f, 6u, ev1);
        if (ev1 != MIC_EV_FIRST_KNOCK) {
            fprintf(stderr, "Brisk 1st knock missed: mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%%\n",
                    mt.status.last_mav, mt.status.last_peak,
                    mt.status.last_crest_x10 / 10u, mt.status.last_crest_x10 % 10u,
                    mt.status.last_zcr, mt.status.last_tail_pct);
        }
        assert(ev1 == MIC_EV_FIRST_KNOCK && mt.status.pending_second && mt.status.trigger_count == 0u);

        // Bounce reverb inside refractory (2 frames) must NOT trigger DOUBLE.
        for (int f = 0; f < 2; ++f) {
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) pcm[i] = (i & 1) ? 8000 : -8000;
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        // Short gap (~43 ms more -> ~130 ms total onset-to-onset), then softer 2nd knock (peak ~2800).
        for (int f = 0; f < 4; ++f) {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        mic_event_t ev2 = MIC_EV_NONE;
        SEND_KNOCK_EX(mt, false, 2800.0f, 0u, 160.0f, 320.0f, 6u, ev2);
        if (ev2 != MIC_EV_TRIGGER) {
            fprintf(stderr, "Brisk 2nd knock missed: mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%%\n",
                    mt.status.last_mav, mt.status.last_peak,
                    mt.status.last_crest_x10 / 10u, mt.status.last_crest_x10 % 10u,
                    mt.status.last_zcr, mt.status.last_tail_pct);
        }
        assert(ev2 == MIC_EV_TRIGGER && mt.status.trigger_count == 1u && !mt.status.pending_second);
    }

    // 9. Window-edge double-knock (2nd knock starts with only 2 frames left in double_window_frames).
    mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
    for (int f = 0; f < 30; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    {
        mic_event_t ev1 = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev1);
        assert(ev1 == MIC_EV_FIRST_KNOCK && mt.double_window_frames > 2u &&
               mt.double_window_frames <= MIC_DOUBLE_WINDOW_FRAMES);
        // Advance until exactly 2 frames remain in double_window_frames.
        while (mt.double_window_frames > 2u) {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        assert(mt.double_window_frames == 2u);
        mic_event_t ev2 = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev2);
        assert(ev2 == MIC_EV_TRIGGER && mt.status.trigger_count == 1u && !mt.status.pending_second);
    }

    // 10. Consecutive double-knock after speaker echo blanking drains (~128 ms) fires cleanly.
    mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
    for (int f = 0; f < 30; ++f) {
        FILL_AMBIENT();
        assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
    }
    {
        mic_event_t ev1 = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev1);
        assert(ev1 == MIC_EV_FIRST_KNOCK);
        for (int f = 0; f < 10; ++f) {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        mic_event_t ev2 = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev2);
        assert(ev2 == MIC_EV_TRIGGER && mt.status.trigger_count == 1u);

        // Simulate short speaker playback then drain 12-frame (~128 ms) blanking tail + 2 ambient frames.
        for (int f = 0; f < 4; ++f) {
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) pcm[i] = (i & 1) ? 18000 : -18000;
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, true) == MIC_EV_NONE);
            assert(mt.status.blanked);
        }
        for (int f = 0; f < (int)MIC_BLANK_TAIL_FRAMES + 2; ++f) {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        assert(!mt.status.blanked);

        // Second double-knock immediately after blanking clears must trigger cleanly (no stalling).
        mic_event_t ev3 = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev3);
        assert(ev3 == MIC_EV_FIRST_KNOCK && mt.status.pending_second);
        for (int f = 0; f < 10; ++f) {
            FILL_AMBIENT();
            assert(mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_NONE);
        }
        mic_event_t ev4 = MIC_EV_NONE;
        SEND_KNOCK(mt, false, ev4);
        assert(ev4 == MIC_EV_TRIGGER && mt.status.trigger_count == 2u && !mt.status.pending_second);
    }

    #undef FILL_AMBIENT
    #undef SEND_KNOCK_EX
    #undef SEND_KNOCK
    printf("[PASS] mic knock DSP (ambient, speech/plosive/HF reject, echo blanking, clip slam, single, brisk/edge/consecutive double)\n");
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

    // Aborted exit-hold must NOT start round.
    hub.host_iface.exit_holding = true;
    hub_handle_button(&hub, &ok_clk, 700);
    assert(oc->state == ORDER_STATE_SETUP);
    hub.host_iface.exit_holding = false;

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
            // Mic, UP/DOWN short-press & aborted exit-hold ignored while revealed.
            hub_handle_button(&hub, &mic_ev, rev_t + 350u);
            hub_handle_button(&hub, &dn_down, rev_t + 360u);
            hub.host_iface.exit_holding = true;
            hub_handle_button(&hub, &ok_clk, rev_t + ORDER_STEP_GUARD_MS + 10u);
            hub.host_iface.exit_holding = false;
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
    test_synth_audio();
    test_mic_trigger_dsp();
    test_order_draw_cartridge();
    test_zh_glyphs_and_bezel_mask();
    printf("ALL HUB HOST TESTS PASSED!\n");
    return 0;
}
