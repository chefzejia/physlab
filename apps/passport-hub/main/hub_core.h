// Pure C Hub state machine, cartridge union storage, shared RNG & ADC decoder.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hub_types.h"
#include "zh_font.h"
#include "applets/monopoly_app.h"
#include "applets/order_app.h"
#include "applets/board_diag_app.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HUB_APPLET_MONOPOLY 0u
#define HUB_APPLET_ORDER    1u
#define HUB_APPLET_DIAG     2u
#define HUB_APPLET_COUNT    3u
#define HUB_VOL_OSD_MS      1200u
#define HUB_MONOPOLY_DIM_MS 30000u // 30 s idle dim inside Monopoly; never auto-sleeps

typedef enum {
    HUB_SCREEN_HOME   = 0,
    HUB_SCREEN_APPLET = 1
} hub_screen_t;

// Constant-RAM union: only the active cartridge occupies memory.
typedef union {
    monopoly_app_ctx_t monopoly;
    order_app_ctx_t order;
    board_diag_ctx_t diag;
} hub_applet_storage_t;

typedef struct {
    hub_screen_t screen;
    uint8_t selected_idx;
    uint8_t active_idx;
    hub_applet_storage_t app_ctx;

    // Shared services
    hub_rng_t rng;
    hub_telemetry_t telemetry;
    uint8_t volume_idx;
    uint8_t monopoly_mode_pref;
    uint8_t mic_mode_pref;
    uint8_t order_players_pref;
    bool prefs_dirty;
    uint32_t prefs_dirty_ms;

    // Hold-OK exit & release isolation
    bool ok_held;
    bool ignore_ok_until_release;
    uint32_t ok_hold_start_ms;
    float exit_hold_progress;

    // 3-stage power management & wake-key swallow guard
    hub_power_state_t power_state;
    uint32_t last_activity_ms;
    int8_t wake_swallow_btn; // -1 when inactive
    uint16_t session_rolls;

    // Global volume OSD & one-shot redraw flag
    bool vol_osd_active;
    uint32_t vol_osd_until_ms;
    bool ui_dirty;

    // SFX callback hook (injected by app_main or host test)
    void (*on_sfx)(void *sfx_user, sfx_id_t id, float speed_0_to_1);
    void *sfx_user;

    hub_host_t host_iface;
} hub_t;

// App-specific Chinese glyph table (generated into main/zh_font.c by tools/gen_zh_font.py).
extern const uint32_t g_zh_glyph_count;
extern const zh_glyph_t g_zh_glyphs[];

// --- Shared Volume Ladder ---
uint8_t hub_volume_from_index(uint8_t idx);

// --- Hub Registry & Lifecycle ---
const physlab_applet_t *hub_get_applet(uint8_t idx);
void hub_init(hub_t *hub, uint8_t saved_applet_idx, uint8_t saved_vol_idx,
              uint8_t saved_monopoly_mode, uint64_t s0, uint64_t s1,
              uint64_t s2, uint64_t s3);
void hub_set_sfx_callback(hub_t *hub,
                          void (*cb)(void *user, sfx_id_t id, float speed),
                          void *user);
void hub_set_telemetry(hub_t *hub, const hub_telemetry_t *tel);
void hub_set_mic_mode_pref(hub_t *hub, uint8_t mode);
void hub_set_order_players_pref(hub_t *hub, uint8_t count);
void hub_handle_button(hub_t *hub, const btn_event_t *ev, uint32_t now_ms);
// Returns true if Hub or active cartridge wants continuous animation / refresh.
bool hub_tick(hub_t *hub, uint32_t now_ms);
// Consumes and clears the one-shot UI redraw flag (e.g., OSD appear/expire).
bool hub_consume_dirty(hub_t *hub);
// Returns ms until next one-shot Hub/applet wakeup (OSD expiry or exit-bar start), or -1 if none.
int32_t hub_next_wakeup_ms(const hub_t *hub, uint32_t now_ms);
// Returns ms until next idle backlight/sleep transition, or -1 if none (SLEEP or Monopoly DIM).
int32_t hub_next_power_ms(const hub_t *hub, uint32_t now_ms);
// Renders active screen (Home or active Applet + overlays) into strip [y0, y1).
void hub_render_strip(const hub_t *hub, uint32_t now_ms, int y0, int y1,
                      uint16_t *dst, bool swap_bytes);

#ifdef __cplusplus
}
#endif
