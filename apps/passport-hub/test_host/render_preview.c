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

int main(int argc, char **argv) {
    const char *out_dir = (argc > 1) ? argv[1] : ".";
    char path[512];
    hub_t hub;
    hub_telemetry_t tel = {
        .battery_pct = 92,
        .battery_mv = 4097,
        .adc_mv = 594,
        .adc_glitches = 0,
        .mic_level_pct = 62,
        .mic_floor_pct = 14,
        .mic_blanked = false,
        .mic_pending_2nd = false,
    };

    // 1. Hub Home — 大富翁 (red cartridge + 3-pill carousel)
    hub_init(&hub, HUB_APPLET_MONOPOLY, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    hub_set_telemetry(&hub, &tel);
    snprintf(path, sizeof(path), "%s/01_home_monopoly.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 2. 大富翁 — 最大 12 步 (gold hero + stars + 5-roll history + double-knock badge)
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = HUB_APPLET_MONOPOLY;
    hub_get_applet(HUB_APPLET_MONOPOLY)->on_enter(&hub.app_ctx, &hub.host_iface, 0);
    monopoly_app_ctx_t *mc = &hub.app_ctx.monopoly;
    mc->has_rolled = true;
    mc->mic_mode = MIC_TRIG_DOUBLE;
    mc->spinner.mode = SPINNER_MODE_CYBER_0_12;
    mc->spinner.state = SPINNER_STATE_IDLE;
    mc->spinner.reel[0] = 12u;
    mc->spinner.reel_len = 1u;
    mc->spinner.pos = 0.0f;
    mc->spinner.display_value = 12u;
    spinner_history_push(&mc->spinner.history, 0u, SPINNER_TIER_HALT);
    spinner_history_push(&mc->spinner.history, 5u, SPINNER_TIER_NORMAL);
    spinner_history_push(&mc->spinner.history, 8u, SPINNER_TIER_HIGH);
    spinner_history_push(&mc->spinner.history, 3u, SPINNER_TIER_NORMAL);
    spinner_history_push(&mc->spinner.history, 12u, SPINNER_TIER_JACKPOT);
    tel.mic_level_pct = 24;
    hub_set_telemetry(&hub, &tel);
    snprintf(path, sizeof(path), "%s/02_monopoly_12.ppm", out_dir);
    write_ppm(path, &hub, 220);

    // 3. Hub Home — 抽顺位 (cobalt cartridge + 3-card emblem)
    hub_init(&hub, HUB_APPLET_ORDER, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    tel.mic_level_pct = 62;
    hub_set_telemetry(&hub, &tel);
    snprintf(path, sizeof(path), "%s/03_home_order.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 4. 抽顺位 — 第 2/5 位抽中 1 号 + 实时亮牌槽
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = HUB_APPLET_ORDER;
    hub_get_applet(HUB_APPLET_ORDER)->on_enter(&hub.app_ctx, &hub.host_iface, 0);
    order_app_ctx_t *oc = &hub.app_ctx.order;
    oc->state = ORDER_STATE_REVEALED;
    oc->player_count = 5u;
    oc->drawn_count = 2u;
    oc->flip_progress = 1.0f;
    uint8_t d5[5] = { 3, 1, 5, 2, 4 };
    memcpy(oc->deck, d5, sizeof(d5));
    snprintf(path, sizeof(path), "%s/04_order_rev5.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 5. 抽顺位 — 12 人全员实时双行槽
    oc->state = ORDER_STATE_DONE;
    oc->player_count = 12u;
    oc->drawn_count = 12u;
    uint8_t d12[12] = { 7, 1, 11, 4, 9, 2, 12, 6, 3, 10, 5, 8 };
    memcpy(oc->deck, d12, sizeof(d12));
    snprintf(path, sizeof(path), "%s/05_order_done12.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 6. 硬件检测 — 按键 + 电池 + 喇叭试音律动 + 麦克风触发电平 + 红绿蓝白
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = HUB_APPLET_DIAG;
    hub_get_applet(HUB_APPLET_DIAG)->on_enter(&hub.app_ctx, &hub.host_iface, 0);
    board_diag_ctx_t *dc = &hub.app_ctx.diag;
    dc->pulse_active = true;
    dc->pulse_start_ms = 0u;
    dc->pulse_count = 1u;
    dc->mic_hit_active = true;
    dc->mic_hit_ms = 0u;
    snprintf(path, sizeof(path), "%s/06_diag.ppm", out_dir);
    write_ppm(path, &hub, 120);

    printf("Rendered 6 showcase frames to %s\n", out_dir);
    return 0;
}
