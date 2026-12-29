#include "phys_core.h"

#include <stddef.h>
#include <string.h>

// Timing & window constants mirror board_pins.h without pulling ESP-IDF headers.
#define DEC_CONFIRM_US     (40LL * 1000LL)
#define DEC_HOLD_US        (120LL * 1000LL)
#define DEC_LONG_PRESS_US  (500LL * 1000LL)

#define DEC_UP_MIN_MV      0
#define DEC_UP_MAX_MV      150
#define DEC_DOWN_MIN_MV    150
#define DEC_DOWN_MAX_MV    447
#define DEC_OK_MIN_MV      447
#define DEC_OK_MAX_MV      1900

// --- SplitMix64 & Xoshiro256** ---
static uint64_t splitmix64_next(uint64_t *x) {
    uint64_t z = (*x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static inline uint64_t rotl64(uint64_t x, int k) {
    return (x << k) | (x >> (64 - k));
}

void hub_rng_seed(hub_rng_t *rng, uint64_t s0, uint64_t s1, uint64_t s2, uint64_t s3) {
    uint64_t seed = s0 ^ rotl64(s1, 17) ^ rotl64(s2, 33) ^ rotl64(s3, 49);
    if (seed == 0) seed = 0x2545f4914f6cdd1dULL;
    rng->s[0] = splitmix64_next(&seed) ^ s0;
    rng->s[1] = splitmix64_next(&seed) ^ s1;
    rng->s[2] = splitmix64_next(&seed) ^ s2;
    rng->s[3] = splitmix64_next(&seed) ^ s3;
    if ((rng->s[0] | rng->s[1] | rng->s[2] | rng->s[3]) == 0) {
        rng->s[0] = 0x9e3779b97f4a7c15ULL;
        rng->s[1] = 0xbf58476d1ce4e5b9ULL;
        rng->s[2] = 0x94d049bb133111ebULL;
        rng->s[3] = 0x2545f4914f6cdd1dULL;
    }
}

void hub_rng_mix_u64(hub_rng_t *rng, uint64_t entropy) {
    uint64_t e = entropy;
    rng->s[0] ^= splitmix64_next(&e);
    rng->s[1] ^= splitmix64_next(&e);
    rng->s[2] ^= splitmix64_next(&e);
    rng->s[3] ^= splitmix64_next(&e);
    if ((rng->s[0] | rng->s[1] | rng->s[2] | rng->s[3]) == 0) {
        rng->s[0] = 0x9e3779b97f4a7c15ULL;
    }
    (void)hub_rng_u32(rng);
}

uint32_t hub_rng_u32(hub_rng_t *rng) {
    const uint64_t result = rotl64(rng->s[1] * 5ULL, 7) * 9ULL;
    const uint64_t t = rng->s[1] << 17;

    rng->s[2] ^= rng->s[0];
    rng->s[3] ^= rng->s[1];
    rng->s[1] ^= rng->s[2];
    rng->s[0] ^= rng->s[3];

    rng->s[2] ^= t;
    rng->s[3] = rotl64(rng->s[3], 45);
    return (uint32_t)(result >> 32);
}

uint32_t hub_rng_uniform(hub_rng_t *rng, uint32_t bound) {
    if (bound <= 1u) return 0u;
    const uint32_t limit = UINT32_MAX - (UINT32_MAX % bound);
    for (;;) {
        uint32_t r = hub_rng_u32(rng);
        if (r < limit) return r % bound;
    }
}

// --- Shared ADC Button Decoder ---
int btn_window_from_mv(int mv) {
    if (mv < 0) return BTN_ID_NONE; // Fail-closed: never treat ADC error as UP (0 mV).
    if (mv >= DEC_UP_MIN_MV && mv < DEC_UP_MAX_MV)     return BTN_ID_UP;
    if (mv >= DEC_DOWN_MIN_MV && mv < DEC_DOWN_MAX_MV) return BTN_ID_DOWN;
    if (mv >= DEC_OK_MIN_MV && mv < DEC_OK_MAX_MV)     return BTN_ID_OK;
    return BTN_ID_NONE;
}

void btn_decoder_init(btn_decoder_t *dec) {
    memset(dec, 0, sizeof(*dec));
    dec->locked = BTN_ID_NONE;
    dec->candidate = BTN_ID_NONE;
}

static void emit_event(btn_event_t *out, int *count, int max_events,
                       btn_id_t id, btn_ev_type_t type, int64_t ts) {
    if (out && *count < max_events) {
        out[*count].id = id;
        out[*count].type = type;
        out[*count].timestamp_us = ts;
        (*count)++;
    }
}

int btn_decoder_step(btn_decoder_t *dec, int mv, int64_t now_us,
                     btn_event_t *out_events, int max_events) {
    int count = 0;
    const int window = btn_window_from_mv(mv);

    if (window == dec->locked) {
        if (dec->pending && dec->locked >= 0) dec->glitch_count++;
        dec->pending = false;
        dec->candidate = BTN_ID_NONE;
    } else {
        if (!dec->pending || window != dec->candidate) {
            dec->pending = true;
            dec->candidate = window;
            dec->candidate_since_us = now_us;
        }
        const int64_t need_us = (dec->locked < 0) ? DEC_CONFIRM_US : DEC_HOLD_US;
        if (now_us - dec->candidate_since_us >= need_us) {
            const int prev = dec->locked;
            const int next = dec->candidate;
            dec->locked = next;
            dec->pending = false;
            dec->candidate = BTN_ID_NONE;

            if (prev >= 0) {
                if (!dec->long_fired) {
                    emit_event(out_events, &count, max_events,
                               (btn_id_t)prev, BTN_EV_SHORT_CLICK, now_us);
                }
                emit_event(out_events, &count, max_events,
                           (btn_id_t)prev, BTN_EV_RELEASE, now_us);
                dec->long_fired = false;
            }
            if (next >= 0) {
                dec->press_since_us = now_us;
                dec->long_fired = false;
                emit_event(out_events, &count, max_events,
                           (btn_id_t)next, BTN_EV_PRESS_DOWN, now_us);
            }
        }
    }

    if (dec->locked >= 0 && !dec->long_fired &&
        (now_us - dec->press_since_us >= DEC_LONG_PRESS_US)) {
        dec->long_fired = true;
        emit_event(out_events, &count, max_events,
                   (btn_id_t)dec->locked, BTN_EV_LONG_PRESS, now_us);
    }
    return count;
}

uint8_t hub_power_backlight_pct(hub_power_state_t state) {
    switch (state) {
        case HUB_PWR_ACTIVE: return HUB_BL_ACTIVE_PCT;
        case HUB_PWR_DIM:    return HUB_BL_DIM_PCT;
        case HUB_PWR_SLEEP:
        default:             return HUB_BL_OFF_PCT;
    }
}

// --- Battery Discharge Ring Logger ---
void batt_log_init(batt_log_t *log, uint32_t session_id) {
    memset(log, 0, sizeof(*log));
    log->magic = BATT_LOG_MAGIC;
    log->session_id = session_id;
}

void batt_log_record(batt_log_t *log, uint16_t uptime_min, int8_t soc_pct,
                     int16_t vcell_mv, hub_power_state_t pwr_state, uint16_t rolls) {
    if (!log || log->magic != BATT_LOG_MAGIC) return;
    uint16_t idx = log->write_idx % BATT_LOG_CAP;
    log->samples[idx].uptime_min = uptime_min;
    log->samples[idx].soc_pct    = soc_pct;
    log->samples[idx].pwr_state  = (uint8_t)pwr_state;
    log->samples[idx].vcell_mv   = vcell_mv;
    log->samples[idx].rolls      = rolls;
    log->write_idx = (uint16_t)((idx + 1u) % BATT_LOG_CAP);
    if (log->count < BATT_LOG_CAP) log->count++;
}

uint16_t batt_log_get_ordered(const batt_log_t *log, batt_sample_t *out_samples,
                              uint16_t out_cap) {
    if (!log || log->magic != BATT_LOG_MAGIC || log->count == 0u || !out_samples || out_cap == 0u) {
        return 0u;
    }
    uint16_t n = (log->count < out_cap) ? log->count : out_cap;
    uint16_t start = (log->count < BATT_LOG_CAP)
                     ? 0u
                     : (uint16_t)(log->write_idx % BATT_LOG_CAP);
    for (uint16_t i = 0; i < n; ++i) {
        uint16_t src = (uint16_t)((start + i) % BATT_LOG_CAP);
        out_samples[i] = log->samples[src];
    }
    return n;
}

batt_summary_t batt_log_summarize(const batt_log_t *log) {
    batt_summary_t sum;
    memset(&sum, 0, sizeof(sum));
    if (!log || log->magic != BATT_LOG_MAGIC || log->count == 0u) {
        return sum;
    }
    batt_sample_t ordered[BATT_LOG_CAP];
    uint16_t n = batt_log_get_ordered(log, ordered, BATT_LOG_CAP);
    if (n == 0u) return sum;

    const batt_sample_t *first = &ordered[0];
    const batt_sample_t *last  = &ordered[n - 1u];

    sum.valid        = true;
    sum.sample_count = n;
    sum.elapsed_min  = (last->uptime_min >= first->uptime_min)
                       ? (uint16_t)(last->uptime_min - first->uptime_min) : 0u;
    sum.start_soc    = first->soc_pct;
    sum.end_soc      = last->soc_pct;
    sum.start_mv     = first->vcell_mv;
    sum.end_mv       = last->vcell_mv;
    sum.total_rolls  = last->rolls;

    if (sum.elapsed_min >= 15u && first->soc_pct >= 0 && last->soc_pct >= 0 &&
        first->soc_pct > last->soc_pct) {
        float drop = (float)(first->soc_pct - last->soc_pct);
        float hours = (float)sum.elapsed_min / 60.0f;
        sum.drain_pct_per_hr = drop / hours;
        if (sum.drain_pct_per_hr > 0.01f) {
            sum.est_full_hours = 100.0f / sum.drain_pct_per_hr;
        }
    }
    return sum;
}
