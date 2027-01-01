// Pure C99/C11 fixed-point zero-NN wake-word detector (no float, no double, no math.h).
// Architecture: 120-3900 Hz Mel -> MFCC (C1..C12) -> Window-CMVN + 5-frame splice
// -> Structured Discriminative Semi-Markov Monotonic DP.
// Target: <= 8 KB SRAM state, <= 12 KB Flash model table.
// Internal rate: 8 kHz 16-bit mono PCM (3:1 boxcar decimation from 24 kHz).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WAKE_SAMPLE_RATE      8000u
#define WAKE_FFT_SIZE         256u   // 32 ms window @ 8 kHz
#define WAKE_HOP_SAMPLES      160u   // 20 ms hop @ 8 kHz
#define WAKE_NUM_MEL          20u    // 120-3900 Hz triangular Mel filterbank
#define WAKE_NUM_CEP          12u    // MFCC C1..C12 (drop C0 for loudness invariance)
#define WAKE_BASE_DIM         13u    // 12 CMVN-MFCC + 1 normalized delta-energy
#define WAKE_SPLICE_FRAMES    5u     // Frame offsets {-4, -2, 0, +2, +4}
#define WAKE_FEAT_DIM         65u    // WAKE_SPLICE_FRAMES * WAKE_BASE_DIM
#define WAKE_WIN_FRAMES       72u    // 72 * 20 ms = 1.44 s sliding window
#define WAKE_EVAL_EVERY_HOPS  2u     // Score every 40 ms
#define WAKE_BLANK_HOPS       12u    // 240 ms echo blanking after speaker drops
#define WAKE_COOLDOWN_HOPS    60u    // 1.20 s refractory after trigger
#define WAKE_MAX_STATES       16u
#define WAKE_MAX_SEG_DUR      12u
#define WAKE_END_SLACK        4u     // Best DP path ending in [L - 4 .. L]
#define WAKE_DP_NEG_INF       (-100000000)

typedef struct {
    uint8_t num_states;          // 1..WAKE_MAX_STATES
    uint8_t d_min;               // Minimum frames per state (>= 1)
    uint8_t d_max;               // Maximum frames per state (d_min..WAKE_MAX_SEG_DUR)
    uint8_t min_consec_hits;     // Consecutive eval hops >= threshold_q8 to fire
    uint16_t feat_dim;           // Must equal WAKE_FEAT_DIM (65)
    int16_t cap_pos_q8;          // Per-segment upper mean clamp (Q8, e.g. +512 = +2.0)
    int16_t cap_neg_q8;          // Per-segment lower mean clamp (Q8, e.g. -1024 = -4.0)
    int32_t threshold_q8;        // Total path score threshold (Q8: 256 = 1.0)
    const int8_t *weights;       // [num_states * feat_dim], row-major
    const int32_t *biases_q8;    // [num_states], Q8 logit bias
    const int32_t *gains_q16;    // [num_states], maps int32 dot(x_q6, w_i8) -> Q8 via / 65536
} wake_word_model_t;

typedef struct {
    const wake_word_model_t *model;
    union {
        struct {
            int32_t re[WAKE_FFT_SIZE / 2u];
            int32_t im[WAKE_FFT_SIZE / 2u];
        } fft;                                         // 1024 B
        struct {
            int32_t dp_prev[WAKE_WIN_FRAMES + 1u];
            int32_t dp_curr[WAKE_WIN_FRAMES + 1u];
            int32_t e_psum[WAKE_WIN_FRAMES + 1u];
        } dp;                                          // 876 B
    } scratch;
    int16_t pcm_ring[WAKE_FFT_SIZE];                   // 512 B sliding 8 kHz window
    int16_t cep_ring[WAKE_WIN_FRAMES][WAKE_NUM_CEP];   // 1728 B Q8 MFCC C1..C12
    int16_t elog_ring[WAKE_WIN_FRAMES];                // 144 B Q8 mean log2(mel)
    int16_t base_feat[WAKE_WIN_FRAMES][WAKE_BASE_DIM]; // 1872 B Q6 CMVN-MFCC + dE
    int32_t dc_prev_x;
    int32_t dc_prev_y;
    int32_t dec_acc;
    int32_t last_score;
    uint32_t total_hops;
    uint32_t total_evals;
    uint16_t pcm_pos;
    uint16_t hop_fill;
    uint8_t dec_cnt;
    uint8_t ring_pos;
    uint8_t ring_filled;
    uint8_t hops_since_eval;
    uint8_t consec_hits;
    uint8_t cooldown_hops;
    uint8_t blank_hops;
    uint8_t vad_active;
} wake_word_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(wake_word_t) <= 8192u, "wake_word_t exceeds 8 KB SRAM budget");
#endif

void wake_word_init(wake_word_t *ww, const wake_word_model_t *model);
void wake_word_bind(wake_word_t *ww, const wake_word_model_t *model);
void wake_word_reset(wake_word_t *ww);

// Feed 8 kHz or 24 kHz 16-bit mono PCM. Returns true on wake trigger edge.
bool wake_word_feed_8k(wake_word_t *ww, const int16_t *pcm,
                       uint32_t count, bool speaker_active);
bool wake_word_feed_24k(wake_word_t *ww, const int16_t *pcm,
                        uint32_t count, bool speaker_active);

// Extract current [72 * 13] Q6 Window-CMVN base features (returns false if window not ready or silent).
// Shares exact integer math with wake_word_feed_* scoring (zero training-serving skew).
bool wake_word_extract_window(wake_word_t *ww, int16_t *out_base_q6, uint32_t max_elems);

int32_t wake_word_last_score(const wake_word_t *ww);
uint32_t wake_word_total_hops(const wake_word_t *ww);
uint32_t wake_word_total_evals(const wake_word_t *ww);

#ifdef __cplusplus
}
#endif
