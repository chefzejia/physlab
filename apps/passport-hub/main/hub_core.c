#include "hub_core.h"
#include "hub_ui.h"
#include "zh_font.h"

#include <stddef.h>
#include <string.h>

static const uint8_t s_volume_ladder[HUB_VOLUME_STEPS] = {
    0, 20, 40, 60, 75, 90, 100
};

static const physlab_applet_t *const s_applets[HUB_APPLET_COUNT] = {
    &g_applet_monopoly,
    &g_applet_order,
    &g_applet_board_diag,
};

uint8_t hub_volume_from_index(uint8_t idx) {
    if (idx >= HUB_VOLUME_STEPS) idx = HUB_VOLUME_STEPS - 1u;
    return s_volume_ladder[idx];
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
    hub->prefs_dirty_ms = 0u;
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
        hub->prefs_dirty_ms = 0u;
    }
}

static void host_save_mic_mode(void *user, uint8_t mode) {
    hub_t *hub = (hub_t *)user;
    if (mode < MIC_TRIG_COUNT) {
        hub->mic_mode_pref = mode;
        hub->host_iface.mic_mode_pref = mode;
        hub->prefs_dirty = true;
        hub->prefs_dirty_ms = 0u;
    }
}

static void host_save_order_players(void *user, uint8_t count) {
    hub_t *hub = (hub_t *)user;
    if (count >= ORDER_MIN_PLAYERS && count <= ORDER_MAX_PLAYERS) {
        hub->order_players_pref = count;
        hub->host_iface.order_players_pref = count;
        hub->prefs_dirty = true;
        hub->prefs_dirty_ms = 0u;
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

static bool hub_in_stay_awake_monopoly(const hub_t *hub) {
    return hub && hub->screen == HUB_SCREEN_APPLET && hub->active_idx == HUB_APPLET_MONOPOLY;
}

const physlab_applet_t *hub_get_applet(uint8_t idx) {
    if (idx >= HUB_APPLET_COUNT) return s_applets[0];
    return s_applets[idx];
}

void hub_init(hub_t *hub, uint8_t saved_applet_idx, uint8_t saved_vol_idx,
              uint8_t saved_monopoly_mode, uint64_t s0, uint64_t s1,
              uint64_t s2, uint64_t s3) {
    memset(hub, 0, sizeof(*hub));
    zh_font_bind(g_zh_glyphs, g_zh_glyph_count);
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
        if (hub->prefs_dirty && hub->prefs_dirty_ms == 0u) {
            hub->prefs_dirty_ms = now_ms;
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
    }
    if (hub->prefs_dirty && hub->prefs_dirty_ms == 0u) {
        hub->prefs_dirty_ms = now_ms;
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

    // Idle backlight transition: Monopoly dims after 30 s and stays awake indefinitely;
    // other screens dim after 15 s and sleep after 2 min.
    bool stay_awake = hub_in_stay_awake_monopoly(hub);
    uint32_t dim_ms = stay_awake ? HUB_MONOPOLY_DIM_MS : HUB_IDLE_DIM_MS;
    uint32_t idle_ms = now_ms - hub->last_activity_ms;
    if (!stay_awake && idle_ms >= HUB_IDLE_SLEEP_MS) {
        hub->power_state = HUB_PWR_SLEEP;
        hub->ok_held = false;
        hub->host_iface.exit_holding = false;
        hub->exit_hold_progress = 0.0f;
        return false;
    } else if (idle_ms >= dim_ms) {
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

int32_t hub_next_power_ms(const hub_t *hub, uint32_t now_ms) {
    if (!hub || hub->power_state == HUB_PWR_SLEEP) return -1;
    bool stay_awake = hub_in_stay_awake_monopoly(hub);
    uint32_t target;
    if (hub->power_state == HUB_PWR_ACTIVE) {
        target = hub->last_activity_ms + (stay_awake ? HUB_MONOPOLY_DIM_MS : HUB_IDLE_DIM_MS);
    } else if (stay_awake) {
        return -1;
    } else {
        target = hub->last_activity_ms + HUB_IDLE_SLEEP_MS;
    }
    int32_t rem = (int32_t)(target - now_ms);
    return (rem > 0) ? rem : 0;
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
