#include "hub_core.h"
#include "hub_ui.h"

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

static const uint8_t s_volume_ladder[HUB_VOLUME_STEPS] = {
    0, 20, 40, 60, 75, 90, 100
};

static const physlab_applet_t *const s_applets[HUB_APPLET_COUNT] = {
    &g_applet_monopoly,
    &g_applet_order,
    &g_applet_board_diag,
};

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

uint8_t hub_volume_from_index(uint8_t idx) {
    if (idx >= HUB_VOLUME_STEPS) idx = HUB_VOLUME_STEPS - 1u;
    return s_volume_ladder[idx];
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

// --- Hub Host Callbacks ---
static void emit_sfx(hub_t *hub, sfx_id_t id, float speed) {
    if (hub->on_sfx) hub->on_sfx(hub->sfx_user, id, speed);
}

static void host_play_sfx(void *user, sfx_id_t id, float speed) {
    emit_sfx((hub_t *)user, id, speed);
}

static void host_adjust_volume(void *user, int delta_steps) {
    hub_t *hub = (hub_t *)user;
    int prev = (int)hub->volume_idx;
    int next = prev + delta_steps;
    if (next < 0) next = 0;
    if (next >= (int)HUB_VOLUME_STEPS) next = (int)HUB_VOLUME_STEPS - 1;
    hub->volume_idx = (uint8_t)next;
    hub->host_iface.volume_pct = hub_volume_from_index(hub->volume_idx);
    hub->vol_osd_active = true;
    hub->vol_osd_until_ms = 0u; // Stamped in hub_handle_button / hub_tick
    hub->ui_dirty = true;
    hub->prefs_dirty = true;
    float sfx_param = (next == 0 || next == prev)
                      ? -1.0f
                      : ((float)next / (float)(HUB_VOLUME_STEPS - 1u));
    emit_sfx(hub, SFX_VOL_STEP, sfx_param);
}

static void host_save_monopoly_mode(void *user, uint8_t mode_idx) {
    hub_t *hub = (hub_t *)user;
    if (mode_idx < SPINNER_MODE_COUNT) {
        hub->monopoly_mode_pref = mode_idx;
        hub->host_iface.monopoly_mode_pref = mode_idx;
        hub->prefs_dirty = true;
    }
}

static void host_save_mic_mode(void *user, uint8_t mode) {
    hub_t *hub = (hub_t *)user;
    if (mode < MIC_TRIG_COUNT) {
        hub->mic_mode_pref = mode;
        hub->host_iface.mic_mode_pref = mode;
        hub->prefs_dirty = true;
    }
}

static void host_save_order_players(void *user, uint8_t count) {
    hub_t *hub = (hub_t *)user;
    if (count >= ORDER_MIN_PLAYERS && count <= ORDER_MAX_PLAYERS) {
        hub->order_players_pref = count;
        hub->host_iface.order_players_pref = count;
        hub->prefs_dirty = true;
    }
}

static void host_record_roll(void *user) {
    hub_t *hub = (hub_t *)user;
    hub->session_rolls++;
}

static void host_request_redraw(void *user) {
    hub_t *hub = (hub_t *)user;
    hub->ui_dirty = true;
}

const physlab_applet_t *hub_get_applet(uint8_t idx) {
    if (idx >= HUB_APPLET_COUNT) return s_applets[0];
    return s_applets[idx];
}

void hub_init(hub_t *hub, uint8_t saved_applet_idx, uint8_t saved_vol_idx,
              uint8_t saved_monopoly_mode, uint64_t s0, uint64_t s1,
              uint64_t s2, uint64_t s3) {
    memset(hub, 0, sizeof(*hub));
    hub->screen = HUB_SCREEN_HOME;
    hub->selected_idx = (saved_applet_idx < HUB_APPLET_COUNT) ? saved_applet_idx : 0u;
    hub->active_idx = hub->selected_idx;
    hub->volume_idx = (saved_vol_idx < HUB_VOLUME_STEPS) ? saved_vol_idx : HUB_DEFAULT_VOL_IDX;
    hub->monopoly_mode_pref = (saved_monopoly_mode < SPINNER_MODE_COUNT) ? saved_monopoly_mode : 0u;
    hub->mic_mode_pref = MIC_TRIG_SINGLE;
    hub->order_players_pref = ORDER_DEFAULT_PLAYERS;
    hub->telemetry.battery_pct = -1;
    hub->telemetry.battery_mv = -1;
    hub->telemetry.adc_mv = -1;
    hub->telemetry.mic_level_pct = -1;
    hub->power_state = HUB_PWR_ACTIVE;
    hub->last_activity_ms = 0u;
    hub->wake_swallow_btn = -1;
    hub->session_rolls = 0u;

    hub_rng_seed(&hub->rng, s0, s1, s2, s3);

    hub->host_iface.rng = &hub->rng;
    hub->host_iface.telemetry = hub->telemetry;
    hub->host_iface.volume_pct = hub_volume_from_index(hub->volume_idx);
    hub->host_iface.monopoly_mode_pref = hub->monopoly_mode_pref;
    hub->host_iface.mic_mode_pref = hub->mic_mode_pref;
    hub->host_iface.order_players_pref = hub->order_players_pref;
    hub->host_iface.play_sfx = host_play_sfx;
    hub->host_iface.adjust_volume = host_adjust_volume;
    hub->host_iface.save_monopoly_mode = host_save_monopoly_mode;
    hub->host_iface.save_mic_mode = host_save_mic_mode;
    hub->host_iface.save_order_players = host_save_order_players;
    hub->host_iface.record_roll = host_record_roll;
    hub->host_iface.request_redraw = host_request_redraw;
    hub->host_iface.user = hub;
}

void hub_set_sfx_callback(hub_t *hub,
                          void (*cb)(void *user, sfx_id_t id, float speed),
                          void *user) {
    hub->on_sfx = cb;
    hub->sfx_user = user;
}

void hub_set_telemetry(hub_t *hub, const hub_telemetry_t *tel) {
    if (!tel) return;
    hub->telemetry = *tel;
    hub->host_iface.telemetry = *tel;
}

void hub_set_mic_mode_pref(hub_t *hub, uint8_t mode) {
    if (!hub || mode >= MIC_TRIG_COUNT) return;
    hub->mic_mode_pref = mode;
    hub->host_iface.mic_mode_pref = mode;
}

void hub_set_order_players_pref(hub_t *hub, uint8_t count) {
    if (!hub || count < ORDER_MIN_PLAYERS || count > ORDER_MAX_PLAYERS) return;
    hub->order_players_pref = count;
    hub->host_iface.order_players_pref = count;
}

static void enter_selected_applet(hub_t *hub, uint32_t now_ms) {
    hub->active_idx = hub->selected_idx;
    hub->screen = HUB_SCREEN_APPLET;
    hub->ok_held = false;
    hub->host_iface.exit_holding = false;
    hub->exit_hold_progress = 0.0f;
    hub->vol_osd_active = false;
    hub->ui_dirty = true;
    // Release-isolation guard: swallow OK events until this entering press releases.
    hub->ignore_ok_until_release = true;
    hub->prefs_dirty = true;
    hub->prefs_dirty_ms = now_ms;

    memset(&hub->app_ctx, 0, sizeof(hub->app_ctx));
    const physlab_applet_t *app = hub_get_applet(hub->active_idx);
    if (app->on_enter) app->on_enter(&hub->app_ctx, &hub->host_iface, now_ms);
    emit_sfx(hub, SFX_HUB_ENTER, 1.0f);
}

static void exit_to_home(hub_t *hub, uint32_t now_ms) {
    const physlab_applet_t *app = hub_get_applet(hub->active_idx);
    if (app->on_exit) app->on_exit(&hub->app_ctx, &hub->host_iface);
    hub->screen = HUB_SCREEN_HOME;
    hub->ok_held = false;
    hub->host_iface.exit_holding = false;
    hub->exit_hold_progress = 0.0f;
    hub->vol_osd_active = false;
    hub->ui_dirty = true;
    // Release-isolation guard: releasing OK after exiting must not re-enter an applet.
    hub->ignore_ok_until_release = true;
    hub->prefs_dirty_ms = now_ms;
    emit_sfx(hub, SFX_HUB_EXIT, 1.0f);
}

void hub_handle_button(hub_t *hub, const btn_event_t *ev, uint32_t now_ms) {
    if (!ev) return;

    // Virtual acoustic trigger bypasses physical-key guards; never wakes SLEEP.
    if (ev->id == BTN_ID_MIC) {
        if (hub->power_state == HUB_PWR_SLEEP || hub->screen != HUB_SCREEN_APPLET) {
            return;
        }
        hub->last_activity_ms = now_ms;
        if (hub->power_state == HUB_PWR_DIM) {
            hub->power_state = HUB_PWR_ACTIVE;
        }
        const physlab_applet_t *app = hub_get_applet(hub->active_idx);
        if (app->on_button) {
            app->on_button(&hub->app_ctx, &hub->host_iface, ev, now_ms);
        }
        if (hub->host_iface.prefs_dirty) {
            hub->prefs_dirty = true;
            hub->prefs_dirty_ms = now_ms;
            hub->host_iface.prefs_dirty = false;
        }
        return;
    }

    hub->last_activity_ms = now_ms;

    // Swallow the entire press->release cycle of the key that woke the screen.
    if (hub->wake_swallow_btn >= 0) {
        if ((int8_t)ev->id == hub->wake_swallow_btn) {
            if (ev->type == BTN_EV_RELEASE) {
                hub->wake_swallow_btn = -1;
            }
            return;
        }
    }

    // Screen asleep: any fresh PRESS_DOWN only wakes the screen (no accidental spin/nav).
    if (hub->power_state == HUB_PWR_SLEEP) {
        if (ev->type == BTN_EV_PRESS_DOWN) {
            hub->power_state = HUB_PWR_ACTIVE;
            hub->wake_swallow_btn = (int8_t)ev->id;
        }
        return;
    }

    // Screen dimmed (25%): brighten immediately AND handle the button with zero latency.
    if (hub->power_state == HUB_PWR_DIM) {
        hub->power_state = HUB_PWR_ACTIVE;
    }

    // Release-isolation guard applies identically on Home and inside Applets.
    if (ev->id == BTN_ID_OK && hub->ignore_ok_until_release) {
        if (ev->type == BTN_EV_RELEASE) {
            hub->ignore_ok_until_release = false;
        }
        return;
    }

    if (hub->screen == HUB_SCREEN_HOME) {
        if (ev->type == BTN_EV_PRESS_DOWN && ev->id == BTN_ID_UP) {
            hub->selected_idx = (uint8_t)((hub->selected_idx + HUB_APPLET_COUNT - 1u) % HUB_APPLET_COUNT);
            emit_sfx(hub, SFX_UI_CLICK, 0.8f);
        } else if (ev->type == BTN_EV_PRESS_DOWN && ev->id == BTN_ID_DOWN) {
            hub->selected_idx = (uint8_t)((hub->selected_idx + 1u) % HUB_APPLET_COUNT);
            emit_sfx(hub, SFX_UI_CLICK, 0.8f);
        } else if (ev->type == BTN_EV_PRESS_DOWN && ev->id == BTN_ID_OK) {
            enter_selected_applet(hub, now_ms);
        }
        return;
    }

    // HUB_SCREEN_APPLET
    if (ev->id == BTN_ID_OK) {
        if (ev->type == BTN_EV_PRESS_DOWN) {
            hub->ok_held = true;
            hub->ok_hold_start_ms = now_ms;
            hub->host_iface.exit_holding = false;
            hub->exit_hold_progress = 0.0f;
        } else if (ev->type == BTN_EV_RELEASE) {
            bool had_bar = (hub->exit_hold_progress > 0.0f);
            hub->ok_held = false;
            hub->host_iface.exit_holding = false;
            hub->exit_hold_progress = 0.0f;
            if (had_bar) hub->ui_dirty = true;
        }
    }

    const physlab_applet_t *app = hub_get_applet(hub->active_idx);
    bool was_osd = hub->vol_osd_active;
    if (app->on_button) {
        app->on_button(&hub->app_ctx, &hub->host_iface, ev, now_ms);
    }
    if (hub->vol_osd_active && (!was_osd || hub->vol_osd_until_ms == 0u)) {
        hub->vol_osd_until_ms = now_ms + HUB_VOL_OSD_MS;
        hub->prefs_dirty_ms = now_ms;
    }
    if (hub->host_iface.prefs_dirty) {
        hub->prefs_dirty = true;
        hub->prefs_dirty_ms = now_ms;
        hub->host_iface.prefs_dirty = false;
    }
}

bool hub_tick(hub_t *hub, uint32_t now_ms) {
    if (hub->power_state == HUB_PWR_SLEEP) {
        return false;
    }

    bool anim = false;

    if (hub->vol_osd_active) {
        if ((int32_t)(hub->vol_osd_until_ms - now_ms) <= 0) {
            hub->vol_osd_active = false;
            hub->ui_dirty = true;
        }
    }

    if (hub->screen == HUB_SCREEN_APPLET) {
        if (hub->ok_held) {
            hub->last_activity_ms = now_ms;
            uint32_t held_ms = now_ms - hub->ok_hold_start_ms;
            if (held_ms >= HUB_EXIT_HOLD_MS) {
                exit_to_home(hub, now_ms);
                return false;
            }
            if (held_ms >= HUB_EXIT_SHOW_MS) {
                hub->host_iface.exit_holding = true;
                hub->exit_hold_progress = (float)(held_ms - HUB_EXIT_SHOW_MS) /
                                          (float)(HUB_EXIT_HOLD_MS - HUB_EXIT_SHOW_MS);
                if (hub->exit_hold_progress > 1.0f) hub->exit_hold_progress = 1.0f;
                anim = true;
            } else {
                hub->host_iface.exit_holding = false;
                hub->exit_hold_progress = 0.0f;
            }
        } else {
            hub->host_iface.exit_holding = false;
        }

        const physlab_applet_t *app = hub_get_applet(hub->active_idx);
        if (app->on_tick) {
            bool app_busy = app->on_tick(&hub->app_ctx, &hub->host_iface, now_ms);
            if (app_busy) {
                anim = true;
                // Do not treat board_diag's passive live telemetry poll as user activity.
                if (hub->active_idx != HUB_APPLET_DIAG) {
                    hub->last_activity_ms = now_ms;
                }
            }
        }
    }

    // 3-stage idle backlight transition (only when no active user action / spin).
    uint32_t idle_ms = now_ms - hub->last_activity_ms;
    if (idle_ms >= HUB_IDLE_SLEEP_MS) {
        hub->power_state = HUB_PWR_SLEEP;
        hub->ok_held = false;
        hub->host_iface.exit_holding = false;
        hub->exit_hold_progress = 0.0f;
        return false;
    } else if (idle_ms >= HUB_IDLE_DIM_MS) {
        if (hub->power_state == HUB_PWR_ACTIVE) {
            hub->power_state = HUB_PWR_DIM;
        }
    }

    return anim;
}

bool hub_consume_dirty(hub_t *hub) {
    if (!hub || !hub->ui_dirty) return false;
    hub->ui_dirty = false;
    return true;
}

int32_t hub_next_wakeup_ms(const hub_t *hub, uint32_t now_ms) {
    if (!hub || hub->power_state == HUB_PWR_SLEEP) return -1;
    int32_t best = -1;

    if (hub->vol_osd_active) {
        int32_t rem = (int32_t)(hub->vol_osd_until_ms - now_ms);
        if (rem < 0) rem = 0;
        if (best < 0 || rem < best) best = rem;
    }
    if (hub->screen == HUB_SCREEN_APPLET && hub->active_idx == HUB_APPLET_MONOPOLY &&
        hub->app_ctx.monopoly.mode_osd_active) {
        int32_t rem = (int32_t)(hub->app_ctx.monopoly.mode_osd_until_ms - now_ms);
        if (rem < 0) rem = 0;
        if (best < 0 || rem < best) best = rem;
    }
    if (hub->screen == HUB_SCREEN_APPLET && hub->ok_held && !hub->host_iface.exit_holding) {
        int32_t rem = (int32_t)(hub->ok_hold_start_ms + HUB_EXIT_SHOW_MS - now_ms);
        if (rem < 0) rem = 0;
        if (best < 0 || rem < best) best = rem;
    }
    return best;
}

void hub_render_strip(const hub_t *hub, uint32_t now_ms, int y0, int y1,
                      uint16_t *dst, bool swap_bytes) {
    hub_render_ctx_t rctx;
    rctx.volume_pct = hub_volume_from_index(hub->volume_idx);
    rctx.exit_hold_progress = hub->exit_hold_progress;
    rctx.anim_time_ms = now_ms;
    rctx.telemetry = hub->telemetry;
    rctx.osd_vol_alpha = hub->vol_osd_active ? 255u : 0u;

    if (hub->screen == HUB_SCREEN_HOME) {
        hub_ui_render_home_strip(hub->selected_idx, &rctx, y0, y1, dst, swap_bytes);
        return;
    }

    const physlab_applet_t *app = hub_get_applet(hub->active_idx);
    app->render_strip(&hub->app_ctx, &rctx, y0, y1, dst, swap_bytes);
}
