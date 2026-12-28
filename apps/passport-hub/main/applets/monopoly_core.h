#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hub_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SPINNER_MODE_CYBER_0_12  = 0, // Default: 28-weight 3-tier decreasing (0-12)
    SPINNER_MODE_STD_1_12    = 1, // Uniform 1-12
    SPINNER_MODE_CLASSIC_1_6 = 2, // Uniform 1-6
    SPINNER_MODE_COUNT       = 3
} spinner_mode_t;

typedef enum {
    SPINNER_TIER_HALT    = 0,
    SPINNER_TIER_NORMAL  = 1,
    SPINNER_TIER_HIGH    = 2,
    SPINNER_TIER_JACKPOT = 3
} spinner_tier_t;

typedef enum {
    SPINNER_STATE_IDLE     = 0,
    SPINNER_STATE_SPINNING = 1,
    SPINNER_STATE_LOCK_FX  = 2
} spinner_state_t;

#define SPINNER_SPIN_DURATION_MS  500u
#define SPINNER_EASE_DURATION_MS  460u
#define SPINNER_LOCK_FX_MS        380u
#define SPINNER_JACKPOT_FX_MS     850u
#define SPINNER_HISTORY_CAP       5u
#define SPINNER_MAX_REEL_SLOTS    20u

uint32_t spinner_mode_total_weight(spinner_mode_t mode);
uint8_t spinner_mode_weight_of(spinner_mode_t mode, uint8_t value);
uint8_t spinner_mode_min_value(spinner_mode_t mode);
uint8_t spinner_mode_max_value(spinner_mode_t mode);
uint8_t spinner_sample_value(spinner_mode_t mode, hub_rng_t *rng);
spinner_tier_t spinner_classify_tier(spinner_mode_t mode, uint8_t value);

const char *spinner_mode_title_zh(spinner_mode_t mode);
const char *spinner_mode_range_label(spinner_mode_t mode);
const char *spinner_mode_subtitle_zh(spinner_mode_t mode);
const char *spinner_tier_badge_zh(spinner_tier_t tier);

typedef struct {
    uint8_t value;
    uint8_t tier;
} spinner_hist_entry_t;

typedef struct {
    spinner_hist_entry_t entries[SPINNER_HISTORY_CAP];
    uint8_t count;
} spinner_history_t;

void spinner_history_push(spinner_history_t *hist, uint8_t value, spinner_tier_t tier);

typedef struct {
    spinner_state_t state;
    spinner_mode_t mode;
    uint8_t reel[SPINNER_MAX_REEL_SLOTS];
    uint8_t reel_len;
    uint8_t target_value;
    spinner_tier_t target_tier;
    uint32_t state_start_ms;
    int32_t last_crossed_slot;
    float pos;
    float speed_norm;
    float lock_progress;
    uint8_t display_value;
    spinner_history_t history;
} spinner_t;

typedef struct {
    bool tick_triggered;
    float tick_speed;
    bool locked_now;
    spinner_tier_t locked_tier;
    uint8_t locked_value;
    bool anim_active;
} spinner_step_out_t;

void spinner_init(spinner_t *sp, spinner_mode_t mode);
void spinner_set_mode(spinner_t *sp, spinner_mode_t mode);
uint8_t spinner_trigger_spin(spinner_t *sp, hub_rng_t *rng, uint32_t now_ms);
void spinner_cancel_spin(spinner_t *sp, uint8_t restore_value);
spinner_step_out_t spinner_slam_stop(spinner_t *sp, uint32_t now_ms);
spinner_step_out_t spinner_update(spinner_t *sp, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
