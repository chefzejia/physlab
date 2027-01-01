// Pure C fixed-point offline acoustic knock / double-knock trigger detector.
// Designed for 24 kHz 16-bit mono PCM (256 samples = 10.67 ms per frame).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIC_FRAME_SAMPLES        256u
#define MIC_WARMUP_FRAMES        20u   // ~213 ms initial ambient floor calibration
#define MIC_BLANK_TAIL_FRAMES    12u   // ~128 ms echo blanking after speaker drops below -38 dBFS
#define MIC_REFRACTORY_FRAMES    4u    // ~43 ms single-knock reverb suppression (~85-96 ms min gap incl. eval)
#define MIC_DOUBLE_WINDOW_FRAMES 56u   // ~597 ms window for second knock after 1st eval
#define MIC_COOLDOWN_FRAMES      20u   // ~213 ms post-trigger cooldown

typedef enum {
    MIC_TRIG_OFF    = 0,
    MIC_TRIG_SINGLE = 1,
    MIC_TRIG_DOUBLE = 2,
    MIC_TRIG_VOICE  = 3,
    MIC_TRIG_COUNT  = 4
} mic_trig_mode_t;

typedef enum {
    MIC_EV_NONE        = 0,
    MIC_EV_FIRST_KNOCK = 1,
    MIC_EV_TRIGGER     = 2
} mic_event_t;

typedef struct {
    uint8_t  level_pct;       // Smoothed live meter 0..100
    uint8_t  floor_pct;       // Adaptive noise floor marker 0..100
    int16_t  last_mav;        // Mean absolute value of latest/trigger frame
    int16_t  last_peak;       // Peak |sample| of latest/trigger frame
    int16_t  floor_mav;       // Current adaptive ambient floor MAV
    uint16_t last_crest_x10;  // peak * 10 / max(mav, 1)
    uint16_t last_zcr;        // Hysteresis zero-crossing count of latest/evaluated frame
    uint8_t  last_tail_pct;   // Tail/peak MAV ratio (0..255%) on evaluated candidate
    bool     blanked;         // True during speaker echo blanking gate
    bool     pending_second;  // True while waiting for 2nd knock in DOUBLE mode
    uint32_t trigger_count;   // Cumulative triggers since reset
} mic_status_t;

typedef struct {
    mic_trig_mode_t mode;
    int32_t  dc_prev_x;
    int32_t  dc_prev_y;
    uint32_t noise_floor_q8;  // Q8 adaptive floor MAV, clamped [20<<8, 1200<<8]
    int32_t  prev_mav[3];
    uint16_t warmup_frames;
    uint16_t blank_frames;
    uint16_t refractory_frames;
    uint16_t cooldown_frames;
    uint16_t double_window_frames;
    bool     cand_active;
    bool     cand_is_second;
    uint8_t  cand_frames;
    uint8_t  cand_peak_frame;
    int32_t  cand_peak_max;
    int32_t  cand_mav_max;
    uint16_t cand_crest_max;
    uint16_t cand_zcr;
    int32_t  cand_tail_mav;
    uint8_t  cand_tail_cnt;
    uint8_t  level_pct;
    mic_status_t status;
} mic_trigger_t;

void mic_trigger_init(mic_trigger_t *mt, mic_trig_mode_t mode);
void mic_trigger_reset(mic_trigger_t *mt);
void mic_trigger_set_mode(mic_trigger_t *mt, mic_trig_mode_t mode);
mic_event_t mic_trigger_process(mic_trigger_t *mt, const int16_t *samples,
                                uint32_t count, bool speaker_active);
const char *mic_mode_label_zh(mic_trig_mode_t mode);

#ifdef __cplusplus
}
#endif
