// Shared pure C contracts for physlab Hub, ADC buttons, RNG, and cartridges.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "mic_trigger.h"
#include "synth_audio.h"

#ifdef __cplusplus
extern "C" {
#endif

// --- Volume Ladder ---
#define HUB_VOLUME_STEPS      7u
#define HUB_DEFAULT_VOL_IDX   4u // 75%

// --- Hold-OK Exit Timing ---
#define HUB_EXIT_SHOW_MS      300u
#define HUB_EXIT_HOLD_MS      1000u

// --- 3-Stage Power-Saving Backlight & Sleep ---
#define HUB_BL_ACTIVE_PCT     65u
#define HUB_BL_DIM_PCT        25u
#define HUB_BL_OFF_PCT        0u
#define HUB_IDLE_DIM_MS       15000u   // 15 s -> dim to 25%
#define HUB_IDLE_SLEEP_MS     120000u  // 2 min -> backlight off + ST7789 Sleep In

typedef enum {
    HUB_PWR_ACTIVE = 0,
    HUB_PWR_DIM    = 1,
    HUB_PWR_SLEEP  = 2
} hub_power_state_t;

// --- Battery Discharge Ring Log (5-min intervals x 72 = 6 h) ---
#define BATT_LOG_MAGIC        0x50484231u // "PHB1"
#define BATT_LOG_CAP          72u
#define BATT_LOG_INTERVAL_MS  300000u     // 5 min

typedef struct {
    uint16_t uptime_min;
    int8_t   soc_pct;
    uint8_t  pwr_state;
    int16_t  vcell_mv;
    uint16_t rolls;
} batt_sample_t;

typedef struct {
    uint32_t magic;
    uint32_t session_id;
    uint16_t count;
    uint16_t write_idx;
    batt_sample_t samples[BATT_LOG_CAP];
} batt_log_t;

typedef struct {
    bool valid;
    uint16_t sample_count;
    uint16_t elapsed_min;
    int8_t start_soc;
    int8_t end_soc;
    int16_t start_mv;
    int16_t end_mv;
    uint16_t total_rolls;
    float drain_pct_per_hr;
    float est_full_hours; // > 0 only when elapsed_min >= 15 and SOC dropped > 0
} batt_summary_t;

// --- ADC Resistor-Ladder Button Decoder ---
typedef enum {
    BTN_ID_NONE = -1,
    BTN_ID_UP   = 0,
    BTN_ID_DOWN = 1,
    BTN_ID_OK   = 2,
    BTN_ID_MIC  = 3
} btn_id_t;

typedef enum {
    BTN_EV_NONE = 0,
    BTN_EV_PRESS_DOWN,
    BTN_EV_SHORT_CLICK,
    BTN_EV_LONG_PRESS,
    BTN_EV_RELEASE,
    BTN_EV_MIC_TRIGGER
} btn_ev_type_t;

typedef struct {
    btn_id_t id;
    btn_ev_type_t type;
    int64_t timestamp_us;
} btn_event_t;

typedef struct {
    int locked;
    int candidate;
    int64_t candidate_since_us;
    int64_t press_since_us;
    bool pending;
    bool long_fired;
    uint32_t glitch_count;
} btn_decoder_t;

// --- PRNG (Xoshiro256** seeded via SplitMix64) ---
typedef struct {
    uint64_t s[4];
} hub_rng_t;

// --- Hardware Telemetry ---
typedef struct {
    int8_t battery_pct;    // 0..100 or -1 if unavailable
    int16_t battery_mv;    // e.g. 4020 or -1 if unavailable
    int16_t adc_mv;        // live ADC reading in mV or -1 on error
    uint32_t adc_glitches; // cumulative absorbed contact glitches
    int8_t mic_level_pct;  // 0..100 live level, or -1 if mic unavailable
    uint8_t mic_floor_pct; // 0..100 adaptive noise floor marker
    bool mic_blanked;      // true while speaker echo blanking gate is active
    bool mic_pending_2nd;  // true while waiting for 2nd knock in DOUBLE mode
} hub_telemetry_t;

// --- Host Services Exposed to Cartridges ---
typedef struct hub_host hub_host_t;
struct hub_host {
    hub_rng_t *rng;
    hub_telemetry_t telemetry;
    uint8_t volume_pct;
    uint8_t monopoly_mode_pref; // Saved mode index for Monopoly cartridge
    uint8_t mic_mode_pref;      // Saved acoustic trigger mode (mic_trig_mode_t)
    uint8_t order_players_pref; // Saved player count (2..12) for Order cartridge
    bool prefs_dirty;
    bool exit_holding; // True while holding OK past HUB_EXIT_SHOW_MS to return Home

    void (*play_sfx)(void *user, sfx_id_t id, float speed_0_to_1);
    void (*adjust_volume)(void *user, int delta_steps);
    void (*save_monopoly_mode)(void *user, uint8_t mode_idx);
    void (*save_mic_mode)(void *user, uint8_t mode);
    void (*save_order_players)(void *user, uint8_t count);
    void (*record_roll)(void *user);
    void (*request_redraw)(void *user);
    void *user;
};

// --- Render Context Passed to Cartridges ---
typedef struct {
    uint8_t volume_pct;
    uint8_t osd_vol_alpha; // 0..255 global volume OSD overlay
    float exit_hold_progress; // 0.0 when hidden, (0..1] when holding OK to return
    uint32_t anim_time_ms;
    hub_telemetry_t telemetry;
} hub_render_ctx_t;

typedef enum {
    APPLET_ICON_MONOPOLY = 0,
    APPLET_ICON_ORDER    = 1,
    APPLET_ICON_DIAG     = 2
} applet_icon_kind_t;

// Thin 5-callback Cartridge Contract (pure C, zero dynamic allocation).
typedef struct {
    const char *id;
    const char *title_zh;
    const char *subtitle_zh;
    const char *category_zh;
    uint8_t accent_r;
    uint8_t accent_g;
    uint8_t accent_b;
    applet_icon_kind_t icon_kind;

    void (*on_enter)(void *ctx, hub_host_t *host, uint32_t now_ms);
    void (*on_button)(void *ctx, hub_host_t *host, const btn_event_t *ev, uint32_t now_ms);
    bool (*on_tick)(void *ctx, hub_host_t *host, uint32_t now_ms);
    void (*render_strip)(const void *ctx, const hub_render_ctx_t *rctx,
                         int y0, int y1, uint16_t *dst, bool swap_bytes);
    void (*on_exit)(void *ctx, hub_host_t *host);
} physlab_applet_t;

#ifdef __cplusplus
}
#endif
