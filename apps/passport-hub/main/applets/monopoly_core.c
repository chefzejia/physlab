#include "monopoly_core.h"
#include "hub_core.h"

#include <string.h>

// Mode 0 (default): 0-12, 28-weight 3-tier decreasing distribution.
// 0: 1 (3.57%), 1..6: 3 each (10.71%), 7..9: 2 each (7.14%), 10..12: 1 each (3.57%)
// Exact mean = 144 / 28 = 5.142857
static const uint8_t s_weights_cyber_0_12[13] = {
    1,
    3, 3, 3, 3, 3, 3,
    2, 2, 2,
    1, 1, 1
};

uint32_t spinner_mode_total_weight(spinner_mode_t mode) {
    switch (mode) {
        case SPINNER_MODE_CYBER_0_12:  return 28u;
        case SPINNER_MODE_STD_1_12:    return 12u;
        case SPINNER_MODE_CLASSIC_1_6: return 6u;
        default:                       return 28u;
    }
}

uint8_t spinner_mode_weight_of(spinner_mode_t mode, uint8_t value) {
    switch (mode) {
        case SPINNER_MODE_CYBER_0_12:
            return (value <= 12u) ? s_weights_cyber_0_12[value] : 0u;
        case SPINNER_MODE_STD_1_12:
            return (value >= 1u && value <= 12u) ? 1u : 0u;
        case SPINNER_MODE_CLASSIC_1_6:
            return (value >= 1u && value <= 6u) ? 1u : 0u;
        default:
            return 0u;
    }
}

uint8_t spinner_mode_min_value(spinner_mode_t mode) {
    return (mode == SPINNER_MODE_CYBER_0_12) ? 0u : 1u;
}

uint8_t spinner_mode_max_value(spinner_mode_t mode) {
    return (mode == SPINNER_MODE_CLASSIC_1_6) ? 6u : 12u;
}

uint8_t spinner_sample_value(spinner_mode_t mode, hub_rng_t *rng) {
    const uint32_t total = spinner_mode_total_weight(mode);
    const uint32_t pick = hub_rng_uniform(rng, total);

    if (mode == SPINNER_MODE_CYBER_0_12) {
        uint32_t acc = 0;
        for (uint8_t v = 0; v <= 12u; ++v) {
            acc += s_weights_cyber_0_12[v];
            if (pick < acc) return v;
        }
        return 12u;
    }
    return (uint8_t)(1u + pick);
}

spinner_tier_t spinner_classify_tier(spinner_mode_t mode, uint8_t value) {
    if (value == 0u) return SPINNER_TIER_HALT;
    if (mode == SPINNER_MODE_CLASSIC_1_6) {
        return (value == 6u) ? SPINNER_TIER_JACKPOT : SPINNER_TIER_NORMAL;
    }
    if (value >= 12u) return SPINNER_TIER_JACKPOT;
    if (value >= 7u)  return SPINNER_TIER_HIGH;
    return SPINNER_TIER_NORMAL;
}

const char *spinner_mode_title_zh(spinner_mode_t mode) {
    switch (mode) {
        case SPINNER_MODE_CYBER_0_12:  return "大富翁";
        case SPINNER_MODE_STD_1_12:    return "均匀";
        case SPINNER_MODE_CLASSIC_1_6: return "单骰";
        default:                       return "大富翁";
    }
}

const char *spinner_mode_range_label(spinner_mode_t mode) {
    switch (mode) {
        case SPINNER_MODE_CYBER_0_12:  return "0-12";
        case SPINNER_MODE_STD_1_12:    return "1-12";
        case SPINNER_MODE_CLASSIC_1_6: return "1-6";
        default:                       return "0-12";
    }
}

const char *spinner_mode_subtitle_zh(spinner_mode_t mode) {
    (void)mode;
    return "摇号中";
}

const char *spinner_tier_badge_zh(spinner_tier_t tier) {
    switch (tier) {
        case SPINNER_TIER_HALT:    return "原地不动";
        case SPINNER_TIER_JACKPOT: return "最大";
        case SPINNER_TIER_HIGH:
        case SPINNER_TIER_NORMAL:
        default:                   return "前进";
    }
}

void spinner_history_push(spinner_history_t *hist, uint8_t value, spinner_tier_t tier) {
    uint8_t keep = hist->count < SPINNER_HISTORY_CAP ? hist->count : (SPINNER_HISTORY_CAP - 1u);
    for (int i = (int)keep; i > 0; --i) {
        hist->entries[i] = hist->entries[i - 1];
    }
    hist->entries[0].value = value;
    hist->entries[0].tier = (uint8_t)tier;
    if (hist->count < SPINNER_HISTORY_CAP) {
        hist->count++;
    }
}

static uint8_t pick_non_repeating_neighbor(spinner_mode_t mode, uint8_t avoid_a,
                                           uint8_t avoid_b, hub_rng_t *rng) {
    const uint8_t min_v = spinner_mode_min_value(mode);
    const uint8_t max_v = spinner_mode_max_value(mode);
    const uint32_t span = (uint32_t)(max_v - min_v + 1u);
    for (int tries = 0; tries < 16; ++tries) {
        uint8_t candidate = (uint8_t)(min_v + hub_rng_uniform(rng, span));
        if (candidate != avoid_a && candidate != avoid_b) return candidate;
    }
    for (uint8_t v = min_v; v <= max_v; ++v) {
        if (v != avoid_a && v != avoid_b) return v;
    }
    return min_v;
}

static void build_idle_reel(spinner_t *sp) {
    const uint8_t min_v = spinner_mode_min_value(sp->mode);
    const uint8_t max_v = spinner_mode_max_value(sp->mode);
    const uint8_t start_v = (sp->mode == SPINNER_MODE_CLASSIC_1_6) ? 3u : 6u;
    sp->reel_len = 3u;
    sp->reel[0] = (start_v > min_v) ? (uint8_t)(start_v - 1u) : max_v;
    sp->reel[1] = start_v;
    sp->reel[2] = (start_v < max_v) ? (uint8_t)(start_v + 1u) : min_v;
    sp->pos = 1.0f;
    sp->speed_norm = 0.0f;
    sp->lock_progress = 1.0f;
    sp->display_value = start_v;
    sp->target_value = start_v;
    sp->target_tier = spinner_classify_tier(sp->mode, start_v);
    sp->last_crossed_slot = 1;
}

void spinner_init(spinner_t *sp, spinner_mode_t mode) {
    memset(sp, 0, sizeof(*sp));
    sp->mode = (mode < SPINNER_MODE_COUNT) ? mode : SPINNER_MODE_CYBER_0_12;
    sp->state = SPINNER_STATE_IDLE;
    build_idle_reel(sp);
}

void spinner_set_mode(spinner_t *sp, spinner_mode_t mode) {
    if (mode >= SPINNER_MODE_COUNT) mode = SPINNER_MODE_CYBER_0_12;
    sp->mode = mode;
    sp->state = SPINNER_STATE_IDLE;
    build_idle_reel(sp);
}

uint8_t spinner_trigger_spin(spinner_t *sp, hub_rng_t *rng, uint32_t now_ms) {
    const uint8_t prev_display = sp->display_value;
    const uint8_t target = spinner_sample_value(sp->mode, rng);
    const spinner_tier_t tier = spinner_classify_tier(sp->mode, target);

    const uint8_t len = (uint8_t)(13u + hub_rng_uniform(rng, 5u));
    const uint8_t target_idx = (uint8_t)(len - 2u);

    sp->reel[0] = prev_display;
    sp->reel[target_idx] = target;

    for (uint8_t i = 1; i < target_idx; ++i) {
        uint8_t avoid_b = (i == (uint8_t)(target_idx - 1u)) ? target : 255u;
        sp->reel[i] = pick_non_repeating_neighbor(sp->mode, sp->reel[i - 1], avoid_b, rng);
    }

    uint8_t min_v = spinner_mode_min_value(sp->mode);
    uint8_t max_v = spinner_mode_max_value(sp->mode);
    if (sp->mode == SPINNER_MODE_CYBER_0_12 && target != max_v &&
        hub_rng_uniform(rng, 3u) == 0u) {
        sp->reel[len - 1u] = max_v;
    } else if (sp->mode == SPINNER_MODE_CYBER_0_12 && target != min_v &&
               hub_rng_uniform(rng, 4u) == 0u) {
        sp->reel[len - 1u] = min_v;
    } else {
        sp->reel[len - 1u] = pick_non_repeating_neighbor(sp->mode, target, 255u, rng);
    }

    sp->reel_len = len;
    sp->target_value = target;
    sp->target_tier = tier;
    sp->state = SPINNER_STATE_SPINNING;
    sp->state_start_ms = now_ms;
    sp->last_crossed_slot = 0;
    sp->pos = 0.0f;
    sp->speed_norm = 1.0f;
    sp->lock_progress = 0.0f;
    sp->display_value = sp->reel[0];
    return target;
}

void spinner_cancel_spin(spinner_t *sp, uint8_t restore_value) {
    const uint8_t min_v = spinner_mode_min_value(sp->mode);
    const uint8_t max_v = spinner_mode_max_value(sp->mode);
    if (restore_value < min_v) restore_value = min_v;
    if (restore_value > max_v) restore_value = max_v;

    sp->state = SPINNER_STATE_IDLE;
    sp->reel_len = 3u;
    sp->reel[0] = (restore_value > min_v) ? (uint8_t)(restore_value - 1u) : max_v;
    sp->reel[1] = restore_value;
    sp->reel[2] = (restore_value < max_v) ? (uint8_t)(restore_value + 1u) : min_v;
    sp->pos = 1.0f;
    sp->speed_norm = 0.0f;
    sp->lock_progress = 1.0f;
    sp->display_value = restore_value;
    sp->target_value = restore_value;
    sp->target_tier = spinner_classify_tier(sp->mode, restore_value);
    sp->last_crossed_slot = 1;
}

spinner_step_out_t spinner_slam_stop(spinner_t *sp, uint32_t now_ms) {
    spinner_step_out_t out;
    memset(&out, 0, sizeof(out));
    if (sp->state != SPINNER_STATE_SPINNING) return out;

    const uint8_t target_idx = (uint8_t)(sp->reel_len - 2u);
    sp->pos = (float)target_idx;
    sp->display_value = sp->target_value;
    sp->speed_norm = 0.0f;
    sp->state = SPINNER_STATE_LOCK_FX;
    sp->state_start_ms = now_ms;
    sp->lock_progress = 0.0f;
    spinner_history_push(&sp->history, sp->target_value, sp->target_tier);

    out.locked_now = true;
    out.locked_tier = sp->target_tier;
    out.locked_value = sp->target_value;
    out.anim_active = true;
    return out;
}

spinner_step_out_t spinner_update(spinner_t *sp, uint32_t now_ms) {
    spinner_step_out_t out;
    memset(&out, 0, sizeof(out));

    if (sp->state == SPINNER_STATE_IDLE) {
        sp->speed_norm = 0.0f;
        sp->lock_progress = 1.0f;
        out.anim_active = false;
        return out;
    }

    const uint32_t elapsed = now_ms - sp->state_start_ms;
    const uint8_t target_idx = (uint8_t)(sp->reel_len - 2u);

    if (sp->state == SPINNER_STATE_SPINNING) {
        if (elapsed >= SPINNER_SPIN_DURATION_MS) {
            sp->pos = (float)target_idx;
            sp->display_value = sp->target_value;
            sp->speed_norm = 0.0f;
            sp->state = SPINNER_STATE_LOCK_FX;
            sp->state_start_ms = now_ms;
            sp->lock_progress = 0.0f;
            spinner_history_push(&sp->history, sp->target_value, sp->target_tier);

            out.locked_now = true;
            out.locked_tier = sp->target_tier;
            out.locked_value = sp->target_value;
            out.anim_active = true;
            return out;
        }

        if (elapsed < SPINNER_EASE_DURATION_MS) {
            const float t = (float)elapsed / (float)SPINNER_EASE_DURATION_MS;
            const float inv = 1.0f - t;
            const float ease = 1.0f - inv * inv * inv;
            sp->pos = ease * ((float)target_idx + 0.12f);
            sp->speed_norm = inv * inv;
        } else {
            const float u = (float)(elapsed - SPINNER_EASE_DURATION_MS) /
                            (float)(SPINNER_SPIN_DURATION_MS - SPINNER_EASE_DURATION_MS);
            const float settle = (1.0f - u) * (1.0f - u);
            sp->pos = (float)target_idx + 0.12f * settle;
            sp->speed_norm = 0.05f * (1.0f - u);
        }

        int32_t nearest = (int32_t)(sp->pos + 0.5f);
        if (nearest < 0) nearest = 0;
        if (nearest > (int32_t)target_idx) nearest = (int32_t)target_idx;
        sp->display_value = sp->reel[nearest];

        int32_t crossed = (int32_t)sp->pos;
        if (crossed > (int32_t)target_idx) crossed = (int32_t)target_idx;
        if (crossed > sp->last_crossed_slot) {
            sp->last_crossed_slot = crossed;
            out.tick_triggered = true;
            out.tick_speed = sp->speed_norm;
        }

        out.anim_active = true;
        return out;
    }

    const uint32_t fx_dur = (sp->target_tier == SPINNER_TIER_JACKPOT)
                            ? SPINNER_JACKPOT_FX_MS
                            : SPINNER_LOCK_FX_MS;
    if (elapsed >= fx_dur) {
        sp->state = SPINNER_STATE_IDLE;
        sp->lock_progress = 1.0f;
        sp->pos = (float)target_idx;
        sp->display_value = sp->target_value;
        out.anim_active = false;
        return out;
    }

    sp->lock_progress = (float)elapsed / (float)fx_dur;
    sp->pos = (float)target_idx;
    sp->speed_norm = 0.0f;
    sp->display_value = sp->target_value;
    out.anim_active = true;
    return out;
}
