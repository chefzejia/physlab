#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "hub_core.h"
#include "hw_audio.h"
#include "hw_button.h"
#include "hw_display.h"
#include "hw_i2c_batt.h"

static const char *TAG = "passport_hub";

#define NVS_NAMESPACE     "physlab_hub"
#define NVS_KEY_APPLET    "applet_idx"
#define NVS_KEY_MODE      "mono_mode"
#define NVS_KEY_MIC_MODE  "mic_mode"
#define NVS_KEY_ORDER_N   "order_n"
#define NVS_KEY_VOL_IDX   "vol_idx"
#define NVS_KEY_BATT_LOG  "batt_log"

#define FRAME_ANIM_MS     16u     // ~60 FPS for reel / exit progress bar
#define FRAME_DIAG_MS     50u     // ~20 Hz for live ADC mV / Mic meter in Hardware Diag
#define MIC_BADGE_POLL_MS 80u     // Low-cost icon state check in Monopoly (redraw on change only)
#define BATT_REFRESH_MS   10000u
#define NVS_SAVE_DELAY_MS 1500u

static batt_log_t s_batt_log;
static int s_last_audio_vol = -1;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000LL);
}

static void load_prefs(uint8_t *applet_idx, uint8_t *mode_idx, uint8_t *mic_mode,
                       uint8_t *order_n, uint8_t *vol_idx) {
    *applet_idx = 0u;
    *mode_idx = SPINNER_MODE_CYBER_0_12;
    *mic_mode = MIC_TRIG_SINGLE;
    *order_n = ORDER_DEFAULT_PLAYERS;
    *vol_idx = HUB_DEFAULT_VOL_IDX;

    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return;

    uint8_t a = 0, m = 0, mm = 0, on = 0, v = 0;
    if (nvs_get_u8(h, NVS_KEY_APPLET, &a) == ESP_OK && a < HUB_APPLET_COUNT) *applet_idx = a;
    if (nvs_get_u8(h, NVS_KEY_MODE, &m) == ESP_OK && m < SPINNER_MODE_COUNT) *mode_idx = m;
    if (nvs_get_u8(h, NVS_KEY_MIC_MODE, &mm) == ESP_OK && mm < MIC_TRIG_COUNT) *mic_mode = mm;
    if (nvs_get_u8(h, NVS_KEY_ORDER_N, &on) == ESP_OK &&
        on >= ORDER_MIN_PLAYERS && on <= ORDER_MAX_PLAYERS) *order_n = on;
    if (nvs_get_u8(h, NVS_KEY_VOL_IDX, &v) == ESP_OK && v < HUB_VOLUME_STEPS) *vol_idx = v;
    nvs_close(h);
}

static esp_err_t save_prefs(uint8_t applet_idx, uint8_t mode_idx, uint8_t mic_mode,
                            uint8_t order_n, uint8_t vol_idx) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save_prefs open failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_u8(h, NVS_KEY_APPLET, applet_idx);
    if (err == ESP_OK) err = nvs_set_u8(h, NVS_KEY_MODE, mode_idx);
    if (err == ESP_OK) err = nvs_set_u8(h, NVS_KEY_MIC_MODE, mic_mode);
    if (err == ESP_OK) err = nvs_set_u8(h, NVS_KEY_ORDER_N, order_n);
    if (err == ESP_OK) err = nvs_set_u8(h, NVS_KEY_VOL_IDX, vol_idx);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save_prefs write failed: %s", esp_err_to_name(err));
    }
    return err;
}

static uint32_t load_and_print_prev_batt_log(void) {
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) return 0u;

    size_t len = sizeof(s_batt_log);
    esp_err_t err = nvs_get_blob(h, NVS_KEY_BATT_LOG, &s_batt_log, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(s_batt_log) || s_batt_log.magic != BATT_LOG_MAGIC) {
        return 0u;
    }

    uint32_t prev_id = s_batt_log.session_id;
    batt_summary_t sum = batt_log_summarize(&s_batt_log);
    if (sum.valid) {
        ESP_LOGI(TAG, "Prev batt session #%lu: %u samples, %u min, SOC %d%%->%d%% (%dmV->%dmV), rolls=%u",
                 (unsigned long)prev_id, (unsigned)sum.sample_count, (unsigned)sum.elapsed_min,
                 (int)sum.start_soc, (int)sum.end_soc,
                 (int)sum.start_mv, (int)sum.end_mv, (unsigned)sum.total_rolls);
        if (sum.est_full_hours > 0.0f) {
            ESP_LOGI(TAG, "Prev batt rate: %.2f%%/h | est full runtime: %.2f h",
                     sum.drain_pct_per_hr, sum.est_full_hours);
        }
        batt_sample_t ordered[BATT_LOG_CAP];
        uint16_t n = batt_log_get_ordered(&s_batt_log, ordered, BATT_LOG_CAP);
        uint16_t start_i = (n > 12u) ? (uint16_t)(n - 12u) : 0u;
        for (uint16_t i = start_i; i < n; ++i) {
            ESP_LOGI(TAG, "  t=%umin soc=%d%% mv=%d pwr=%u rolls=%u",
                     (unsigned)ordered[i].uptime_min, (int)ordered[i].soc_pct,
                     (int)ordered[i].vcell_mv, (unsigned)ordered[i].pwr_state,
                     (unsigned)ordered[i].rolls);
        }
    }
    return prev_id;
}

static esp_err_t save_batt_log(const batt_log_t *log) {
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save_batt_log open failed: %s", esp_err_to_name(err));
        return err;
    }
    err = nvs_set_blob(h, NVS_KEY_BATT_LOG, log, sizeof(*log));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save_batt_log write failed: %s", esp_err_to_name(err));
    }
    return err;
}

static void audio_bridge_cb(void *user, sfx_id_t id, float speed) {
    hub_t *hub = (hub_t *)user;
    uint8_t vol = hub_volume_from_index(hub->volume_idx);
    if ((int)vol != s_last_audio_vol) {
        s_last_audio_vol = (int)vol;
        hw_audio_set_volume(vol);
    }
    hw_audio_trigger(id, speed);
}

typedef struct {
    const hub_t *hub;
    uint32_t frame_ms;
} render_job_t;

static void render_job_strip(const void *vctx, int y0, int y1,
                             uint16_t *dst, bool swap_bytes) {
    const render_job_t *job = (const render_job_t *)vctx;
    hub_render_strip(job->hub, job->frame_ms, y0, y1, dst, swap_bytes);
}

static uint32_t push_frame_timed_us(const hub_t *hub, uint32_t t_ms) {
    int64_t t0 = esp_timer_get_time();
    render_job_t job = { .hub = hub, .frame_ms = t_ms };
    (void)hw_display_render_frame(render_job_strip, &job);
    int64_t dt = esp_timer_get_time() - t0;
    return (dt > 0) ? (uint32_t)dt : 0u;
}

static TickType_t clamp_wait_ms(int32_t ms, TickType_t fallback) {
    if (ms <= 0) return pdMS_TO_TICKS(10);
    return pdMS_TO_TICKS((uint32_t)ms) < fallback ? pdMS_TO_TICKS((uint32_t)ms) : fallback;
}

void app_main(void) {
    // 1. Harvest 256-bit true hardware RNG seed BEFORE ADC1/I2S init.
    uint64_t hw_seed[4] = {0};
    bootloader_random_enable();
    esp_fill_random(hw_seed, sizeof(hw_seed));
    bootloader_random_disable();

    // 2. NVS init, restore prefs, and print previous battery discharge report.
    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);

    uint8_t saved_applet = 0u, saved_mode = 0u, saved_mic_mode = MIC_TRIG_SINGLE;
    uint8_t saved_order_n = ORDER_DEFAULT_PLAYERS;
    uint8_t saved_vol_idx = HUB_DEFAULT_VOL_IDX;
    load_prefs(&saved_applet, &saved_mode, &saved_mic_mode, &saved_order_n, &saved_vol_idx);
    uint32_t prev_session_id = load_and_print_prev_batt_log();
    batt_log_init(&s_batt_log, prev_session_id + 1u);

    static hub_t s_hub;
    hub_init(&s_hub, saved_applet, saved_vol_idx, saved_mode,
             hw_seed[0], hw_seed[1], hw_seed[2], hw_seed[3]);
    hub_set_mic_mode_pref(&s_hub, saved_mic_mode);
    hub_set_order_players_pref(&s_hub, saved_order_n);
    hub_rng_mix_u64(&s_hub.rng, (uint64_t)esp_timer_get_time());
    hub_set_sfx_callback(&s_hub, audio_bridge_cb, &s_hub);

    // 3. Display init -> draw initial Hub Home -> fade backlight to 65%.
    ESP_ERROR_CHECK(hw_display_init());
    (void)push_frame_timed_us(&s_hub, now_ms());
    hw_display_backlight_fade(HUB_BL_ACTIVE_PCT, 180u);

    // 4. Create shared event queue -> I2C0 -> Full-duplex Audio/Mic -> Battery -> Buttons.
    QueueHandle_t btn_q = xQueueCreate(16, sizeof(btn_event_t));
    ESP_ERROR_CHECK(btn_q ? ESP_OK : ESP_ERR_NO_MEM);

    uint8_t vol_pct = hub_volume_from_index(s_hub.volume_idx);
    esp_err_t audio_err = hw_audio_init(vol_pct, btn_q);
    if (audio_err != ESP_OK) {
        ESP_LOGW(TAG, "Audio init degraded: %s", esp_err_to_name(audio_err));
    } else {
        s_last_audio_vol = (int)vol_pct;
    }

    hub_telemetry_t tel = {
        .battery_pct    = -1,
        .battery_mv     = -1,
        .adc_mv         = -1,
        .adc_glitches   = 0u,
        .mic_level_pct  = -1,
        .mic_floor_pct  = 0u,
        .mic_blanked    = false,
        .mic_pending_2nd = false,
    };
    if (hw_battery_init() == ESP_OK) {
        int mv = -1, pct = -1;
        if (hw_battery_read(&mv, &pct) == ESP_OK) {
            tel.battery_mv = (int16_t)mv;
            tel.battery_pct = (int8_t)pct;
        }
    }

    ESP_ERROR_CHECK(hw_button_init(btn_q));

    tel.adc_mv = (int16_t)hw_button_get_live_mv();
    tel.adc_glitches = hw_button_get_glitch_count();
    hub_set_telemetry(&s_hub, &tel);

    uint32_t boot_t = now_ms();
    s_hub.last_activity_ms = boot_t;
    (void)push_frame_timed_us(&s_hub, boot_t);

    uint32_t last_batt_ms = boot_t;
    uint32_t last_batt_log_ms = boot_t;
    bool batt_log_started = false;
    if (tel.battery_pct >= 0) {
        batt_log_record(&s_batt_log, 0u, tel.battery_pct, tel.battery_mv,
                        s_hub.power_state, s_hub.session_rolls);
        save_batt_log(&s_batt_log);
        batt_log_started = true;
    }

    hub_power_state_t prev_pwr = s_hub.power_state;
    mic_trig_mode_t cur_hw_mic = MIC_TRIG_OFF;
    uint32_t last_mic_diag_log_ms = 0u;
    bool anim_active = false;
    uint32_t next_anim_frame_ms = 0u;
    uint32_t burst_start_ms = 0u;
    uint32_t burst_frames = 0u;
    uint64_t burst_sum_us = 0u;
    uint32_t burst_max_us = 0u;

    ESP_LOGI(TAG, "physlab Hub ready (%u applets, vol=%u%%, mic=%u, bl=%u%%, batt=%d%% %dmV, heap=%lu min=%lu)",
             (unsigned)HUB_APPLET_COUNT, (unsigned)vol_pct, (unsigned)s_hub.mic_mode_pref,
             (unsigned)HUB_BL_ACTIVE_PCT,
             (int)tel.battery_pct, (int)tel.battery_mv,
             (unsigned long)esp_get_free_heap_size(),
             (unsigned long)esp_get_minimum_free_heap_size());

    while (1) {
        uint32_t t = now_ms();
        bool in_diag = (s_hub.screen == HUB_SCREEN_APPLET && s_hub.active_idx == HUB_APPLET_DIAG);
        bool in_mono = (s_hub.screen == HUB_SCREEN_APPLET && s_hub.active_idx == HUB_APPLET_MONOPOLY);
        mic_trig_mode_t want_mic = MIC_TRIG_OFF;
        if (s_hub.power_state != HUB_PWR_SLEEP) {
            if (in_diag) want_mic = MIC_TRIG_SINGLE;
            else if (in_mono) want_mic = (mic_trig_mode_t)s_hub.mic_mode_pref;
        }
        if (want_mic != cur_hw_mic) {
            cur_hw_mic = want_mic;
            hw_audio_set_mic_mode(cur_hw_mic);
        }

        TickType_t wait_ticks;
        if (s_hub.power_state == HUB_PWR_SLEEP) {
            next_anim_frame_ms = 0u;
            int32_t to_log = (int32_t)(last_batt_log_ms + BATT_LOG_INTERVAL_MS - t);
            wait_ticks = clamp_wait_ms(to_log, pdMS_TO_TICKS(BATT_LOG_INTERVAL_MS));
        } else if ((s_hub.exit_hold_progress > 0.0f) || (anim_active && !in_diag)) {
            if (next_anim_frame_ms == 0u) {
                wait_ticks = 0;
            } else {
                int32_t rem = (int32_t)(next_anim_frame_ms - t);
                wait_ticks = (rem > 0) ? pdMS_TO_TICKS((uint32_t)rem) : 0;
            }
        } else if (in_diag) {
            next_anim_frame_ms = 0u;
            wait_ticks = pdMS_TO_TICKS(FRAME_DIAG_MS);
            int32_t to_evt = hub_next_wakeup_ms(&s_hub, t);
            if (to_evt >= 0) {
                TickType_t et = (to_evt == 0) ? 0 : clamp_wait_ms(to_evt, wait_ticks);
                if (et < wait_ticks) wait_ticks = et;
            }
        } else {
            next_anim_frame_ms = 0u;
            // Wake on next idle power transition, OSD/exit timer, NVS save, or battery refresh.
            uint32_t idle_target = (s_hub.power_state == HUB_PWR_ACTIVE)
                                   ? (s_hub.last_activity_ms + HUB_IDLE_DIM_MS)
                                   : (s_hub.last_activity_ms + HUB_IDLE_SLEEP_MS);
            wait_ticks = clamp_wait_ms((int32_t)(idle_target - t), pdMS_TO_TICKS(BATT_REFRESH_MS));
            int32_t to_evt = hub_next_wakeup_ms(&s_hub, t);
            if (to_evt >= 0) {
                TickType_t et = (to_evt == 0) ? 0 : clamp_wait_ms(to_evt, wait_ticks);
                if (et < wait_ticks) wait_ticks = et;
            }
            int32_t to_batt = (int32_t)(last_batt_ms + BATT_REFRESH_MS - t);
            TickType_t bt = clamp_wait_ms(to_batt, wait_ticks);
            if (bt < wait_ticks) wait_ticks = bt;
            if (s_hub.prefs_dirty) {
                int32_t to_nvs = (int32_t)(s_hub.prefs_dirty_ms + NVS_SAVE_DELAY_MS - t);
                TickType_t nt = clamp_wait_ms(to_nvs, wait_ticks);
                if (nt < wait_ticks) wait_ticks = nt;
            }
            if (in_mono && want_mic != MIC_TRIG_OFF && pdMS_TO_TICKS(MIC_BADGE_POLL_MS) < wait_ticks) {
                wait_ticks = pdMS_TO_TICKS(MIC_BADGE_POLL_MS);
            }
        }

        btn_event_t ev;
        bool need_redraw = false;

        if (xQueueReceive(btn_q, &ev, wait_ticks) == pdTRUE) {
            do {
                hub_handle_button(&s_hub, &ev, now_ms());
                if (s_hub.power_state != HUB_PWR_SLEEP) {
                    need_redraw = true;
                }
            } while (xQueueReceive(btn_q, &ev, 0) == pdTRUE);
        }

        t = now_ms();

        // Keep live ADC & Mic telemetry updated while awake.
        if (s_hub.power_state != HUB_PWR_SLEEP) {
            int16_t live_mv = (int16_t)hw_button_get_live_mv();
            uint32_t live_gl = hw_button_get_glitch_count();
            if (in_diag && (live_mv != tel.adc_mv || live_gl != tel.adc_glitches)) {
                need_redraw = true;
            }
            tel.adc_mv = live_mv;
            tel.adc_glitches = live_gl;

            mic_status_t ms;
            if (hw_audio_get_mic_status(&ms)) {
                int8_t new_lvl = (int8_t)ms.level_pct;
                if (in_diag) {
                    if (new_lvl != tel.mic_level_pct || ms.floor_pct != tel.mic_floor_pct ||
                        ms.blanked != tel.mic_blanked) {
                        need_redraw = true;
                    }
                    if (ms.last_peak > 250 && (t - last_mic_diag_log_ms >= 1000u)) {
                        last_mic_diag_log_ms = t;
                        ESP_LOGI(TAG, "Mic diag: floor=%d mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%% blank=%u",
                                 (int)ms.floor_mav, (int)ms.last_mav, (int)ms.last_peak,
                                 (unsigned)(ms.last_crest_x10 / 10u),
                                 (unsigned)(ms.last_crest_x10 % 10u),
                                 (unsigned)ms.last_zcr,
                                 (unsigned)ms.last_tail_pct,
                                 (unsigned)ms.blanked);
                    }
                } else if (in_mono && want_mic != MIC_TRIG_OFF) {
                    // Redraw Monopoly only when corner mic badge state actually changes.
                    if (tel.mic_level_pct < 0 || ms.blanked != tel.mic_blanked ||
                        ms.pending_second != tel.mic_pending_2nd) {
                        need_redraw = true;
                    }
                }
                tel.mic_level_pct = new_lvl;
                tel.mic_floor_pct = ms.floor_pct;
                tel.mic_blanked = ms.blanked;
                tel.mic_pending_2nd = ms.pending_second;
            } else {
                if (tel.mic_level_pct != -1) {
                    tel.mic_level_pct = -1;
                    if (in_diag || in_mono) need_redraw = true;
                }
            }
            hub_set_telemetry(&s_hub, &tel);
        }

        // Periodic CW2017 refresh & 5-minute NVS discharge ring logging.
        if ((s_hub.power_state != HUB_PWR_SLEEP && (t - last_batt_ms >= BATT_REFRESH_MS)) ||
            (!batt_log_started || (t - last_batt_log_ms >= BATT_LOG_INTERVAL_MS))) {
            last_batt_ms = t;
            int mv_i = -1, pct_i = -1;
            (void)hw_battery_read(&mv_i, &pct_i);
            int16_t mv = (int16_t)mv_i;
            int8_t pct = (int8_t)pct_i;
            if (mv != tel.battery_mv || pct != tel.battery_pct) {
                tel.battery_mv = mv;
                tel.battery_pct = pct;
                hub_set_telemetry(&s_hub, &tel);
                if (s_hub.power_state != HUB_PWR_SLEEP) need_redraw = true;
            }
            if (pct >= 0 && (!batt_log_started || (t - last_batt_log_ms >= BATT_LOG_INTERVAL_MS))) {
                batt_log_started = true;
                last_batt_log_ms = t;
                uint16_t up_min = (uint16_t)((t - boot_t) / 60000u);
                batt_log_record(&s_batt_log, up_min, pct, mv,
                                s_hub.power_state, s_hub.session_rolls);
                (void)save_batt_log(&s_batt_log);
                ESP_LOGI(TAG, "Batt log: t=%umin soc=%d%% mv=%d pwr=%u rolls=%u",
                         (unsigned)up_min, (int)pct, (int)mv,
                         (unsigned)s_hub.power_state, (unsigned)s_hub.session_rolls);
            }
        }

        bool still_anim = hub_tick(&s_hub, t);
        if (hub_consume_dirty(&s_hub) && s_hub.power_state != HUB_PWR_SLEEP) {
            need_redraw = true;
        }
        if (still_anim || anim_active) {
            if (s_hub.power_state != HUB_PWR_SLEEP) need_redraw = true;
        }
        anim_active = still_anim;
        hw_audio_set_voice_paused(anim_active);

        // Sync 3-stage display hardware transitions (zero stale GRAM flash on wake).
        if (s_hub.power_state != prev_pwr) {
            hub_power_state_t next_pwr = s_hub.power_state;
            if (prev_pwr == HUB_PWR_ACTIVE && next_pwr == HUB_PWR_DIM) {
                hw_display_backlight_fade(HUB_BL_DIM_PCT, 180u);
                ESP_LOGI(TAG, "Power: ACTIVE -> DIM (%u%%)", (unsigned)HUB_BL_DIM_PCT);
            } else if (next_pwr == HUB_PWR_SLEEP) {
                (void)hw_display_enter_sleep();
                need_redraw = false;
                burst_frames = 0u;
                burst_sum_us = 0u;
                burst_max_us = 0u;
                ESP_LOGI(TAG, "Power: -> SLEEP (ST7789 Sleep In)");
            } else if (prev_pwr == HUB_PWR_SLEEP && next_pwr == HUB_PWR_ACTIVE) {
                (void)hw_display_wake_prepare();
                (void)push_frame_timed_us(&s_hub, t);
                (void)hw_display_wake_finish(HUB_BL_ACTIVE_PCT);
                need_redraw = false;
                ESP_LOGI(TAG, "Power: SLEEP -> ACTIVE (%u%%)", (unsigned)HUB_BL_ACTIVE_PCT);
            } else if (prev_pwr == HUB_PWR_DIM && next_pwr == HUB_PWR_ACTIVE) {
                hw_display_backlight(HUB_BL_ACTIVE_PCT);
            }
            prev_pwr = next_pwr;
        }

        if (s_hub.prefs_dirty && !anim_active && !s_hub.ok_held &&
            (int32_t)(t - s_hub.prefs_dirty_ms) >= (int32_t)NVS_SAVE_DELAY_MS) {
            if (save_prefs(s_hub.active_idx, s_hub.monopoly_mode_pref,
                           s_hub.mic_mode_pref, s_hub.order_players_pref,
                           s_hub.volume_idx) == ESP_OK) {
                s_hub.prefs_dirty = false;
            } else {
                s_hub.prefs_dirty_ms = t + 3000u; // Retry with backoff after NVS error.
            }
        }

        if (need_redraw && s_hub.power_state != HUB_PWR_SLEEP) {
            bool pacing_anim = anim_active && !in_diag;
            if (pacing_anim) {
                if (burst_frames == 0u) burst_start_ms = t;
                next_anim_frame_ms = t + FRAME_ANIM_MS;
            }
            uint32_t frame_us = push_frame_timed_us(&s_hub, t);
            if (pacing_anim) {
                burst_frames++;
                burst_sum_us += frame_us;
                if (frame_us > burst_max_us) burst_max_us = frame_us;
            }
        }

        // Emit one concise perf summary when an animation burst settles.
        if (!anim_active && burst_frames >= 4u) {
            uint32_t wall_ms = t - burst_start_ms;
            if (wall_ms == 0u) wall_ms = 1u;
            float achieved_fps = ((float)burst_frames * 1000.0f) / (float)wall_ms;
            float avg_ms = ((float)burst_sum_us / (float)burst_frames) / 1000.0f;
            float max_ms = (float)burst_max_us / 1000.0f;
            ESP_LOGI(TAG, "Perf: %u frames in %lums (%.1f FPS) | render avg=%.1fms max=%.1fms | heap=%lu min=%lu",
                     (unsigned)burst_frames, (unsigned long)wall_ms, achieved_fps,
                     avg_ms, max_ms,
                     (unsigned long)esp_get_free_heap_size(),
                     (unsigned long)esp_get_minimum_free_heap_size());
            burst_frames = 0u;
            burst_sum_us = 0u;
            burst_max_us = 0u;
            next_anim_frame_ms = 0u;
        }
    }
}
