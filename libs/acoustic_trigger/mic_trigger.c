#include "mic_trigger.h"

#include <string.h>

#define FLOOR_MIN_Q8   (20u << 8)
#define FLOOR_MAX_Q8   (1200u << 8)
#define FLOOR_INIT_Q8  (40u << 8)

static uint32_t isqrt_u32(uint32_t n) {
    uint32_t res = 0u;
    uint32_t bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit != 0u) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static uint8_t mav_to_meter_pct(int32_t mav) {
    if (mav <= 0) return 0u;
    uint32_t v = isqrt_u32((uint32_t)mav * 3u);
    return (v > 100u) ? 100u : (uint8_t)v;
}

static uint32_t clamp_floor_q8(uint32_t q8) {
    if (q8 < FLOOR_MIN_Q8) return FLOOR_MIN_Q8;
    if (q8 > FLOOR_MAX_Q8) return FLOOR_MAX_Q8;
    return q8;
}

void mic_trigger_reset(mic_trigger_t *mt) {
    mic_trig_mode_t keep = mt->mode;
    memset(mt, 0, sizeof(*mt));
    mt->mode = (keep < MIC_TRIG_COUNT) ? keep : MIC_TRIG_OFF;
    mt->noise_floor_q8 = FLOOR_INIT_Q8;
    mt->status.floor_mav = (int16_t)(FLOOR_INIT_Q8 >> 8);
    mt->status.floor_pct = mav_to_meter_pct(mt->status.floor_mav);
}

void mic_trigger_init(mic_trigger_t *mt, mic_trig_mode_t mode) {
    mt->mode = (mode < MIC_TRIG_COUNT) ? mode : MIC_TRIG_OFF;
    mic_trigger_reset(mt);
}

void mic_trigger_set_mode(mic_trigger_t *mt, mic_trig_mode_t mode) {
    if (mode >= MIC_TRIG_COUNT) mode = MIC_TRIG_OFF;
    if (mt->mode == mode) return;
    mt->mode = mode;
    mt->cand_active = false;
    mt->cand_is_second = false;
    mt->cand_frames = 0u;
    mt->cand_peak_frame = 0u;
    mt->double_window_frames = 0u;
    mt->status.pending_second = false;
}

const char *mic_mode_label_zh(mic_trig_mode_t mode) {
    switch (mode) {
        case MIC_TRIG_SINGLE: return "单拍";
        case MIC_TRIG_DOUBLE: return "双拍";
        case MIC_TRIG_OFF:
        default:              return "关";
    }
}

static void update_status(mic_trigger_t *mt, int32_t mav, int32_t peak,
                          uint16_t crest_x10, uint16_t zcr, uint8_t tail_pct,
                          bool blanked) {
    uint8_t inst = mav_to_meter_pct(mav);
    if (inst >= mt->level_pct) mt->level_pct = inst;
    else if (mt->level_pct > 5u) {
        uint8_t decayed = (uint8_t)(mt->level_pct - 5u);
        mt->level_pct = (decayed > inst) ? decayed : inst;
    } else {
        mt->level_pct = inst;
    }

    int32_t floor_mav = (int32_t)(mt->noise_floor_q8 >> 8);
    mt->status.level_pct      = mt->level_pct;
    mt->status.floor_pct      = mav_to_meter_pct(floor_mav);
    mt->status.last_mav       = (int16_t)(mav > 32767 ? 32767 : mav);
    mt->status.last_peak      = (int16_t)(peak > 32767 ? 32767 : peak);
    mt->status.floor_mav      = (int16_t)(floor_mav > 32767 ? 32767 : floor_mav);
    mt->status.last_crest_x10 = crest_x10;
    mt->status.last_zcr       = zcr;
    mt->status.last_tail_pct  = tail_pct;
    mt->status.blanked        = blanked;
    mt->status.pending_second = (mt->double_window_frames > 0u);
}

mic_event_t mic_trigger_process(mic_trigger_t *mt, const int16_t *samples,
                                uint32_t count, bool speaker_active) {
    if (!mt || !samples || count == 0u) return MIC_EV_NONE;

    // 1-pole DC blocker + frame MAV/peak/active-normalized hysteresis-ZCR stats (integer math).
    int32_t zcr_thr = (int32_t)(mt->noise_floor_q8 >> 7); // 2 * floor_mav
    if (zcr_thr < 64) zcr_thr = 64;

    int32_t peak = 0;
    uint32_t sum_abs = 0u;
    uint16_t zcr = 0u;
    uint32_t active_samples = 0u;
    int8_t prev_sign = (mt->dc_prev_y > zcr_thr) ? 1 : ((mt->dc_prev_y < -zcr_thr) ? -1 : 0);
    for (uint32_t i = 0; i < count; ++i) {
        int32_t x = (int32_t)samples[i];
        int32_t y = x - mt->dc_prev_x + ((mt->dc_prev_y * 253) >> 8);
        if (y > 32767) y = 32767;
        if (y < -32767) y = -32767;
        mt->dc_prev_x = x;
        mt->dc_prev_y = y;

        if (y > zcr_thr) {
            if (prev_sign < 0) zcr++;
            prev_sign = 1;
            active_samples++;
        } else if (y < -zcr_thr) {
            if (prev_sign > 0) zcr++;
            prev_sign = -1;
            active_samples++;
        }

        int32_t ay = (y < 0) ? -y : y;
        if (ay > peak) peak = ay;
        sum_abs += (uint32_t)ay;
    }

    if (active_samples >= 24u && active_samples < count) {
        uint32_t norm = ((uint32_t)zcr * count) / active_samples;
        zcr = (norm > 255u) ? 255u : (uint16_t)norm;
    }

    const int32_t mav = (int32_t)(sum_abs / count);
    const uint16_t crest_x10 = (uint16_t)((peak * 10) / (mav > 0 ? mav : 1));

    // Echo blanking gate: suppress detection during speaker playback + reverb tail.
    if (speaker_active) {
        mt->blank_frames = MIC_BLANK_TAIL_FRAMES;
    }
    if (mt->blank_frames > 0u) {
        mt->blank_frames--;
        if (mt->refractory_frames > 0u) mt->refractory_frames--;
        if (mt->cooldown_frames > 0u) mt->cooldown_frames--;
        mt->cand_active = false;
        mt->cand_is_second = false;
        mt->cand_frames = 0u;
        mt->cand_peak_frame = 0u;
        mt->double_window_frames = 0u;
        int32_t floor_mav = (int32_t)(mt->noise_floor_q8 >> 8);
        mt->prev_mav[0] = floor_mav;
        mt->prev_mav[1] = floor_mav;
        mt->prev_mav[2] = floor_mav;
        update_status(mt, mav, peak, crest_x10, zcr, 0u, true);
        return MIC_EV_NONE;
    }

    // Initial ambient floor calibration window (never triggers).
    if (mt->warmup_frames < MIC_WARMUP_FRAMES) {
        uint32_t mq8 = (uint32_t)(mav > 0 ? mav : 0) << 8;
        if (mt->warmup_frames == 0u) {
            mt->noise_floor_q8 = clamp_floor_q8(mq8);
        } else {
            int32_t diff = (int32_t)mq8 - (int32_t)mt->noise_floor_q8;
            mt->noise_floor_q8 = clamp_floor_q8((uint32_t)((int32_t)mt->noise_floor_q8 + (diff / 8)));
        }
        mt->warmup_frames++;
        mt->prev_mav[2] = mt->prev_mav[1];
        mt->prev_mav[1] = mt->prev_mav[0];
        mt->prev_mav[0] = mav;
        update_status(mt, mav, peak, crest_x10, zcr, 0u, false);
        return MIC_EV_NONE;
    }

    if (mt->refractory_frames > 0u) mt->refractory_frames--;
    if (mt->cooldown_frames > 0u) mt->cooldown_frames--;
    if (!mt->cand_active && mt->double_window_frames > 0u) mt->double_window_frames--;

    int32_t floor_mav = (int32_t)(mt->noise_floor_q8 >> 8);
    if (floor_mav < 20) floor_mav = 20;

    // Adaptive ambient noise floor update (frozen during active knock candidates).
    if (!mt->cand_active && mav < floor_mav * 4) {
        uint32_t mq8 = (uint32_t)(mav > 0 ? mav : 0) << 8;
        int32_t diff = (int32_t)mq8 - (int32_t)mt->noise_floor_q8;
        int32_t step = (diff >= 0) ? (diff / 32) : (diff / 64);
        mt->noise_floor_q8 = clamp_floor_q8((uint32_t)((int32_t)mt->noise_floor_q8 + step));
        floor_mav = (int32_t)(mt->noise_floor_q8 >> 8);
        if (floor_mav < 20) floor_mav = 20;
    }

    mic_event_t ev = MIC_EV_NONE;
    int32_t report_mav = mav;
    int32_t report_peak = peak;
    uint16_t report_crest = crest_x10;
    uint16_t report_zcr = zcr;
    uint8_t report_tail_pct = mt->status.last_tail_pct;

    if (mt->mode != MIC_TRIG_OFF) {
        int32_t base_mav = mt->prev_mav[0];
        if (mt->prev_mav[1] < base_mav) base_mav = mt->prev_mav[1];
        if (mt->prev_mav[2] < base_mav) base_mav = mt->prev_mav[2];
        if (base_mav < floor_mav) base_mav = floor_mav;

        bool is_second_cand = (mt->mode == MIC_TRIG_DOUBLE && mt->double_window_frames > 0u);
        // Calibrated for ES8311 +18 dB desk capture (floor ~46-83, palm slap peak ~2200-2800).
        const int32_t min_peak = is_second_cand
                                 ? ((floor_mav * 14 > 1800) ? (floor_mav * 14) : 1800)
                                 : ((floor_mav * 18 > 2200) ? (floor_mav * 18) : 2200);
        const int32_t min_mav  = is_second_cand
                                 ? ((floor_mav * 3  > 240)  ? (floor_mav * 3)  : 240)
                                 : ((floor_mav * 4  > 320)  ? (floor_mav * 4)  : 320);

        if (!mt->cand_active) {
            if (mt->refractory_frames == 0u && mt->cooldown_frames == 0u &&
                peak >= min_peak && mav >= min_mav && mav >= base_mav * 3) {
                mt->cand_active = true;
                mt->cand_is_second = is_second_cand;
                mt->cand_frames = 0u;
                mt->cand_peak_frame = 0u;
                mt->cand_peak_max = peak;
                mt->cand_mav_max = mav;
                mt->cand_crest_max = crest_x10;
                mt->cand_zcr = zcr;
                mt->cand_tail_mav = 0;
                mt->cand_tail_cnt = 0u;
            }
        } else {
            mt->cand_frames++;
            if (mt->cand_frames == 1u) {
                if (peak > mt->cand_peak_max) mt->cand_peak_max = peak;
                if (crest_x10 > mt->cand_crest_max) mt->cand_crest_max = crest_x10;
                if (mav > mt->cand_mav_max) {
                    mt->cand_mav_max = mav;
                    mt->cand_zcr = zcr;
                    mt->cand_peak_frame = 1u;
                }
            }
            uint8_t tail_start = (uint8_t)(3u + mt->cand_peak_frame);
            uint8_t tail_end = (uint8_t)(tail_start + 1u);
            if (mt->cand_frames >= tail_start) {
                mt->cand_tail_mav += mav;
                mt->cand_tail_cnt++;
            }
            if (mt->cand_frames >= tail_end) {
                int32_t tail_mav = mt->cand_tail_mav / (int32_t)mt->cand_tail_cnt;
                uint32_t tail_pct_u32 = (mt->cand_mav_max > 0)
                                        ? ((uint32_t)tail_mav * 100u / (uint32_t)mt->cand_mav_max)
                                        : 100u;
                uint8_t tail_pct = (tail_pct_u32 > 255u) ? 255u : (uint8_t)tail_pct_u32;

                bool fast_decay      = (tail_mav * 10 <= mt->cand_mav_max * 5);
                bool low_zcr         = (mt->cand_zcr <= 70u);
                bool is_second       = mt->cand_is_second;

                report_peak = mt->cand_peak_max;
                report_mav = mt->cand_mav_max;
                report_crest = mt->cand_crest_max;
                report_zcr = mt->cand_zcr;
                report_tail_pct = tail_pct;
                mt->cand_active = false;
                mt->cand_is_second = false;
                mt->cand_frames = 0u;
                mt->cand_peak_frame = 0u;

                if (fast_decay && low_zcr) {
                    mt->refractory_frames = MIC_REFRACTORY_FRAMES;
                    if (mt->mode == MIC_TRIG_SINGLE) {
                        mt->cooldown_frames = MIC_COOLDOWN_FRAMES;
                        mt->status.trigger_count++;
                        ev = MIC_EV_TRIGGER;
                    } else if (is_second) {
                        mt->double_window_frames = 0u;
                        mt->cooldown_frames = MIC_COOLDOWN_FRAMES;
                        mt->status.trigger_count++;
                        ev = MIC_EV_TRIGGER;
                    } else {
                        mt->double_window_frames = MIC_DOUBLE_WINDOW_FRAMES;
                        ev = MIC_EV_FIRST_KNOCK;
                    }
                }
            }
        }
    }

    mt->prev_mav[2] = mt->prev_mav[1];
    mt->prev_mav[1] = mt->prev_mav[0];
    mt->prev_mav[0] = mav;
    update_status(mt, report_mav, report_peak, report_crest, report_zcr, report_tail_pct, false);
    return ev;
}
