#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hub_core.h"
#include "ui_gfx.h"

static void write_ppm(const char *path, const hub_t *hub, uint32_t now_ms) {
    uint16_t fb[UI_SCREEN_W * UI_SCREEN_H];
    for (int y0 = 0; y0 < UI_SCREEN_H; y0 += 20) {
        hub_render_strip(hub, now_ms, y0, y0 + 20, fb + y0 * UI_SCREEN_W, false);
    }
    FILE *f = fopen(path, "wb");
    if (!f) { perror("fopen"); exit(1); }
    fprintf(f, "P6\n%d %d\n255\n", UI_SCREEN_W, UI_SCREEN_H);
    for (int i = 0; i < UI_SCREEN_W * UI_SCREEN_H; ++i) {
        uint8_t r, g, b;
        ui_rgb565_to_rgb888(fb[i], &r, &g, &b);
        fputc(r, f); fputc(g, f); fputc(b, f);
    }
    fclose(f);
}

static void seed_hist(spinner_history_t *h) {
    memset(h, 0, sizeof(*h));
    spinner_history_push(h, 6, SPINNER_TIER_NORMAL);
    spinner_history_push(h, 4, SPINNER_TIER_NORMAL);
    spinner_history_push(h, 9, SPINNER_TIER_HIGH);
    spinner_history_push(h, 0, SPINNER_TIER_HALT);
    spinner_history_push(h, 12, SPINNER_TIER_JACKPOT);
}

int main(int argc, char **argv) {
    const char *out_dir = (argc > 1) ? argv[1] : ".";
    char path[512];
    hub_t hub;
    hub_telemetry_t tel = { .battery_pct = 86, .battery_mv = 4035, .adc_mv = 594, .adc_glitches = 0 };

    // 1. Hub Home — 大富翁
    hub_init(&hub, 0, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    hub_set_telemetry(&hub, &tel);
    snprintf(path, sizeof(path), "%s/fc_01_home_monopoly.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 2. Hub Home — 硬件检测 (muted speaker icon & low-battery gold alert showcase)
    hub.selected_idx = 1;
    hub.volume_idx = 0; // muted -> speaker + X
    tel.battery_pct = 12; // <=15% -> gold alert
    hub_set_telemetry(&hub, &tel);
    snprintf(path, sizeof(path), "%s/fc_02_home_diag.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 3. 大富翁 — 摇号中 (mid-spin) + 双拍声控角标 (pending gold)
    hub_init(&hub, 0, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    tel.battery_pct = 86;
    tel.mic_level_pct = 18;
    tel.mic_floor_pct = 10;
    tel.mic_blanked = false;
    tel.mic_pending_2nd = true;
    hub_set_telemetry(&hub, &tel);
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = 0;
    monopoly_app_ctx_t *mc = &hub.app_ctx.monopoly;
    spinner_init(&mc->spinner, SPINNER_MODE_CYBER_0_12);
    mc->mic_mode = MIC_TRIG_DOUBLE;
    mc->spinner.state = SPINNER_STATE_SPINNING;
    mc->spinner.reel[0] = 3; mc->spinner.reel[1] = 8; mc->spinner.reel[2] = 4; mc->spinner.reel[3] = 11;
    mc->spinner.reel_len = 4;
    mc->spinner.pos = 1.22f;
    mc->spinner.speed_norm = 0.65f;
    mc->spinner.display_value = 8;
    mc->has_rolled = true;
    seed_hist(&mc->spinner.history);
    snprintf(path, sizeof(path), "%s/fc_03_mono_spin.ppm", out_dir);
    write_ppm(path, &hub, 240);

    // 4. 大富翁 — 最大 12 步 + 顶部返回首页进度条
    mc->spinner.state = SPINNER_STATE_LOCK_FX;
    mc->spinner.reel[0] = 5; mc->spinner.reel[1] = 12; mc->spinner.reel[2] = 1; mc->spinner.reel_len = 3;
    mc->spinner.pos = 1.0f;
    mc->spinner.speed_norm = 0.0f;
    mc->spinner.lock_progress = 0.12f;
    mc->spinner.display_value = 12;
    mc->spinner.history.entries[0].value = 12;
    mc->spinner.history.entries[0].tier = SPINNER_TIER_JACKPOT;
    hub.exit_hold_progress = 0.65f;
    snprintf(path, sizeof(path), "%s/fc_04_mono_12_exit.ppm", out_dir);
    write_ppm(path, &hub, 400);

    // 5. 大富翁 — 初次进入空历史操作提示 + 声控 单拍 弹窗 + 单拍角标
    hub.exit_hold_progress = 0.0f;
    hub.vol_osd_active = false;
    hub.volume_idx = 4; // 75%
    tel.mic_blanked = false;
    tel.mic_pending_2nd = false;
    hub_set_telemetry(&hub, &tel);
    spinner_init(&mc->spinner, SPINNER_MODE_STD_1_12);
    mc->has_rolled = false;
    mc->mic_mode = MIC_TRIG_SINGLE;
    strcpy(mc->osd_buf, "声控 单拍");
    mc->mode_osd_active = true;
    mc->mode_osd_until_ms = 1200u;
    snprintf(path, sizeof(path), "%s/fc_05_mono_0_osd.ppm", out_dir);
    write_ppm(path, &hub, 120);

    // 6. 硬件检测 — 按键 594mV 确定, 电池 86% 4.03V, 喇叭试音律动, 麦克风触发, 红绿蓝白
    hub_init(&hub, 1, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    tel.battery_pct = 86;
    tel.battery_mv = 4035;
    tel.adc_mv = 594;
    tel.mic_level_pct = 62;
    tel.mic_floor_pct = 12;
    tel.mic_blanked = false;
    tel.mic_pending_2nd = false;
    hub_set_telemetry(&hub, &tel);
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = 1;
    hub.app_ctx.diag.pulse_active = true;
    hub.app_ctx.diag.pulse_start_ms = 0u;
    hub.app_ctx.diag.mic_hit_active = true;
    hub.app_ctx.diag.mic_hit_ms = 100u;
    snprintf(path, sizeof(path), "%s/fc_06_diag.ppm", out_dir);
    write_ppm(path, &hub, 180);

    printf("Rendered 6 Famicom/GBA preview frames to %s\n", out_dir);
    return 0;
}
