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
    hub_telemetry_t tel = { .battery_pct = 92, .battery_mv = 4097, .adc_mv = 594, .adc_glitches = 0 };

    // 1. Hub Home — 抽顺位
    hub_init(&hub, HUB_APPLET_ORDER, HUB_DEFAULT_VOL_IDX, 0, 1, 2, 3, 4);
    hub_set_telemetry(&hub, &tel);
    snprintf(path, sizeof(path), "%s/v2_01_home.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 2. READY 5人 (card back + 5 live slots with slot 1 gold-framed)
    hub.screen = HUB_SCREEN_APPLET;
    hub.active_idx = HUB_APPLET_ORDER;
    order_app_ctx_t *oc = &hub.app_ctx.order;
    hub_get_applet(HUB_APPLET_ORDER)->on_enter(&hub.app_ctx, &hub.host_iface, 0);
    oc->state = ORDER_STATE_READY;
    oc->player_count = 5;
    oc->drawn_count = 0;
    uint8_t d5[5] = {3, 1, 5, 2, 4};
    memcpy(oc->deck, d5, 5);
    snprintf(path, sizeof(path), "%s/v2_02_ready5.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 3. REVEALED 第 2/5 位抽中 1 号 ([3] [1★] [?] [?] [?])
    oc->state = ORDER_STATE_REVEALED;
    oc->drawn_count = 2;
    oc->flip_progress = 1.0f;
    snprintf(path, sizeof(path), "%s/v2_03_rev2of5.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 4. DONE 5人全员亮牌
    oc->state = ORDER_STATE_DONE;
    oc->drawn_count = 5;
    snprintf(path, sizeof(path), "%s/v2_04_done5.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 5. REVEALED 第 8/12 位（12 人双行实时槽）
    oc->state = ORDER_STATE_REVEALED;
    oc->player_count = 12;
    oc->drawn_count = 8;
    uint8_t d12[12] = {7, 1, 11, 4, 9, 2, 12, 6, 3, 10, 5, 8};
    memcpy(oc->deck, d12, 12);
    snprintf(path, sizeof(path), "%s/v2_05_rev8of12.ppm", out_dir);
    write_ppm(path, &hub, 100);

    // 6. DONE 12人全员亮牌
    oc->state = ORDER_STATE_DONE;
    oc->drawn_count = 12;
    snprintf(path, sizeof(path), "%s/v2_06_done12.ppm", out_dir);
    write_ppm(path, &hub, 100);

    printf("Rendered 6 order v2 preview frames to %s\n", out_dir);
    return 0;
}
