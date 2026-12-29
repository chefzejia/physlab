// Reusable pure C primitives for physlab devices:
// - Xoshiro256** / SplitMix64 PRNG
// - Fail-closed ADC resistor-ladder button decoder
// - 3-stage power-saving backlight state enum & helper
// - 5-min battery discharge ring logger & runtime estimator
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

// --- Shared PRNG ---
void hub_rng_seed(hub_rng_t *rng, uint64_t s0, uint64_t s1, uint64_t s2, uint64_t s3);
void hub_rng_mix_u64(hub_rng_t *rng, uint64_t entropy);
uint32_t hub_rng_u32(hub_rng_t *rng);
uint32_t hub_rng_uniform(hub_rng_t *rng, uint32_t bound);

// --- Shared ADC button decoder ---
void btn_decoder_init(btn_decoder_t *dec);
int btn_window_from_mv(int mv);
int btn_decoder_step(btn_decoder_t *dec, int mv, int64_t now_us,
                     btn_event_t *out_events, int max_events);

// --- Power helper ---
uint8_t hub_power_backlight_pct(hub_power_state_t state);

// --- Battery Discharge Ring Logger ---
void batt_log_init(batt_log_t *log, uint32_t session_id);
void batt_log_record(batt_log_t *log, uint16_t uptime_min, int8_t soc_pct,
                     int16_t vcell_mv, hub_power_state_t pwr_state, uint16_t rolls);
// Copies samples chronologically (oldest first) into out_samples[0..out_cap-1].
uint16_t batt_log_get_ordered(const batt_log_t *log, batt_sample_t *out_samples,
                              uint16_t out_cap);
batt_summary_t batt_log_summarize(const batt_log_t *log);

#ifdef __cplusplus
}
#endif
