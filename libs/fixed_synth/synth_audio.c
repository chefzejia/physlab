#include "synth_audio.h"

#include <math.h>
#include <string.h>

enum {
    VOICE_SINE_BELL = 0,
    VOICE_RATCHET   = 1,
    VOICE_BOOP      = 2
};

// Exact 256-entry Q15 sine lookup table: round(sin(2*pi*i/256) * 32767).
static const int16_t s_sin_lut[256] = {
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,
      6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,
     18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,
     27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,
     32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,
     32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,
     27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,
     18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,
      6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,
     -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530,
    -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790,
    -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971,
    -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
    -32767, -32757, -32728, -32678, -32609, -32521, -32412, -32285,
    -32137, -31971, -31785, -31580, -31356, -31113, -30852, -30571,
    -30273, -29956, -29621, -29268, -28898, -28510, -28105, -27683,
    -27245, -26790, -26319, -25832, -25329, -24811, -24279, -23731,
    -23170, -22594, -22005,  -21403, -20787, -20159, -19519, -18868,
    -18204, -17530, -16846, -16151, -15446, -14732, -14010, -13279,
    -12539, -11793, -11039, -10278,  -9512,  -8739,  -7962,  -7179,
     -6393,  -5602,  -4808,  -4011,  -3212,  -2410,  -1608,   -804,
};

static inline float clampf(float x, float lo, float hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline uint32_t xorshift32(uint32_t *state) {
    uint32_t x = *state;
    if (x == 0u) x = 0x6d2b79f5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

static inline int32_t fast_noise_q15(uint32_t *state) {
    uint32_t r = xorshift32(state);
    return (int32_t)(r & 0xFFFFu) - 32768;
}

static inline int32_t lut_sin_q15(uint32_t phase) {
    uint32_t idx = phase >> 24;
    int32_t frac = (int32_t)((phase >> 16) & 0xFFu);
    int32_t s0 = s_sin_lut[idx];
    int32_t s1 = s_sin_lut[(idx + 1u) & 255u];
    return s0 + (((s1 - s0) * frac) >> 8);
}

static inline uint32_t q30_mul_q31(uint32_t a, uint32_t b) {
    return (uint32_t)(((uint64_t)a * (uint64_t)b) >> 31);
}

static inline uint32_t ms_to_samples(uint32_t ms) {
    return (ms * SYNTH_SAMPLE_RATE_HZ) / 1000u;
}

static synth_voice_t *alloc_voice(synth_t *syn) {
    synth_voice_t *oldest = &syn->voices[0];
    for (uint32_t i = 0; i < SYNTH_MAX_VOICES; ++i) {
        if (!syn->voices[i].active) return &syn->voices[i];
        if (syn->voices[i].age > oldest->age) oldest = &syn->voices[i];
    }
    return oldest;
}

// Compute all float/exp parameters once at trigger time; synth_render is 100% integer.
static void spawn_voice(synth_t *syn, uint8_t kind, uint32_t delay_ms, uint32_t dur_ms,
                        float freq_start, float freq_end, float amp, float decay,
                        float noise_amp) {
    synth_voice_t *v = alloc_voice(syn);
    memset(v, 0, sizeof(*v));
    v->active = true;
    v->kind = kind;
    v->delay = ms_to_samples(delay_ms);
    v->dur = ms_to_samples(dur_ms);
    if (v->dur == 0u) v->dur = 1u;

    const double phase_scale = 4294967296.0 / (double)SYNTH_SAMPLE_RATE_HZ;
    v->phase_inc = (uint32_t)((double)freq_start * phase_scale + 0.5);
    const uint32_t inc_end = (uint32_t)((double)freq_end * phase_scale + 0.5);
    v->phase_inc_step = (int32_t)(((int64_t)inc_end - (int64_t)v->phase_inc) / (int64_t)v->dur);

    v->env_q30 = (uint32_t)(clampf(amp, 0.0f, 1.0f) * 1073741824.0f + 0.5f);
    double env_mul = exp(-(double)decay / (double)v->dur);
    if (env_mul > 1.0) env_mul = 1.0;
    v->env_mul_q31 = (uint32_t)(env_mul * 2147483648.0 + 0.5);

    if (kind == VOICE_SINE_BELL) {
        v->harm_q30 = 1u << 30;
        double hmul = exp(-4.0 / (double)v->dur);
        v->harm_mul_q31 = (uint32_t)(hmul * 2147483648.0 + 0.5);
    } else if (kind == VOICE_BOOP) {
        v->harm_q30 = 1u << 30;
        // Linear decrement per sample from 1.0 down to 0.5 (zero divisions in synth_render).
        v->harm_mul_q31 = (1u << 29) / v->dur;
    }

    v->noise_amp_q15 = (int32_t)(clampf(noise_amp, 0.0f, 1.0f) * 32768.0f + 0.5f);
    v->noise_state = xorshift32(&syn->seed);
}

void synth_init(synth_t *syn, uint8_t initial_volume_pct) {
    memset(syn, 0, sizeof(*syn));
    int32_t vol = (int32_t)(((uint32_t)(initial_volume_pct > 100u ? 100u : initial_volume_pct) * 32768u) / 100u);
    syn->volume_target_q15 = vol;
    syn->volume_current_q15 = vol;
    syn->seed = 0x9e3779b9u;
}

void synth_set_volume(synth_t *syn, uint8_t volume_pct) {
    uint32_t pct = (volume_pct > 100u) ? 100u : (uint32_t)volume_pct;
    syn->volume_target_q15 = (int32_t)((pct * 32768u) / 100u);
}

void synth_trigger(synth_t *syn, sfx_id_t id, float speed_0_to_1) {
    const float spd = clampf(speed_0_to_1, 0.0f, 1.0f);

    switch (id) {
        case SFX_RATCHET_TICK: {
            const float f0 = 1480.0f + spd * 820.0f;
            const float f1 = f0 * 0.58f;
            spawn_voice(syn, VOICE_RATCHET, 0u, 15u, f0, f1, 0.44f + 0.14f * spd, 12.0f, 0.55f);
            break;
        }
        case SFX_LOCK_NORMAL:
            spawn_voice(syn, VOICE_SINE_BELL, 0u, 180u, 1046.5f, 1046.5f, 0.55f, 6.0f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 0u, 120u, 2093.0f, 2093.0f, 0.18f, 9.0f, 0.0f);
            break;
        case SFX_LOCK_HIGH:
            spawn_voice(syn, VOICE_SINE_BELL, 0u, 150u, 1174.66f, 1174.66f, 0.48f, 6.5f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 48u, 210u, 1760.0f, 1760.0f, 0.56f, 5.2f, 0.0f);
            break;
        case SFX_LOCK_JACKPOT:
            spawn_voice(syn, VOICE_SINE_BELL, 0u,   180u, 1046.5f,  1046.5f,  0.46f, 6.0f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 55u,  190u, 1318.51f, 1318.51f, 0.46f, 5.5f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 110u, 220u, 1567.98f, 1567.98f, 0.50f, 4.8f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 165u, 260u, 2093.0f,  2093.0f,  0.52f, 4.5f, 0.0f);
            break;
        case SFX_LOCK_ZERO:
            spawn_voice(syn, VOICE_BOOP, 0u,   190u, 430.0f, 155.0f, 0.56f, 3.6f, 0.0f);
            spawn_voice(syn, VOICE_BOOP, 155u, 110u, 220.0f, 135.0f, 0.30f, 5.5f, 0.0f);
            break;
        case SFX_UI_CLICK:
            spawn_voice(syn, VOICE_RATCHET, 0u, 12u, 1850.0f, 950.0f, 0.28f, 14.0f, 0.25f);
            break;
        case SFX_HUB_ENTER:
            // Rising dual blip (C6 -> G6).
            spawn_voice(syn, VOICE_SINE_BELL, 0u,  95u,  1046.5f,  1046.5f,  0.38f, 7.5f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 42u, 140u, 1567.98f, 1567.98f, 0.44f, 6.5f, 0.0f);
            break;
        case SFX_HUB_EXIT:
            // Descending dual blip (G6 -> C6).
            spawn_voice(syn, VOICE_SINE_BELL, 0u,  95u,  1567.98f, 1567.98f, 0.38f, 7.5f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 42u, 150u, 1046.5f,  1046.5f,  0.42f, 6.5f, 0.0f);
            break;
        case SFX_DIAG_SCALE:
            // Clear 4-note acoustic check arpeggio (C5 -> E5 -> G5 -> C6, ~420 ms).
            spawn_voice(syn, VOICE_SINE_BELL, 0u,   130u, 523.25f, 523.25f, 0.48f, 5.5f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 95u,  130u, 659.25f, 659.25f, 0.48f, 5.5f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 190u, 140u, 783.99f, 783.99f, 0.50f, 5.2f, 0.0f);
            spawn_voice(syn, VOICE_SINE_BELL, 285u, 190u, 1046.5f, 1046.5f, 0.54f, 4.8f, 0.0f);
            break;
        case SFX_MODE_SWITCH:
            // Crisp 2-step mechanical cartridge detent.
            spawn_voice(syn, VOICE_RATCHET,   0u,  12u, 1600.0f, 900.0f,  0.34f, 14.0f, 0.35f);
            spawn_voice(syn, VOICE_SINE_BELL, 18u, 65u, 1318.5f, 1318.5f, 0.38f, 9.0f,  0.0f);
            break;
        case SFX_VOL_STEP:
            if (speed_0_to_1 < 0.0f) {
                // Soft low thump for mute or ladder boundary clamp.
                spawn_voice(syn, VOICE_BOOP, 0u, 65u, 280.0f, 190.0f, 0.32f, 7.0f, 0.0f);
            } else {
                const float f = 523.25f + spd * 523.25f; // C5 -> C6
                spawn_voice(syn, VOICE_SINE_BELL, 0u, 75u, f, f, 0.40f, 8.5f, 0.0f);
            }
            break;
        case SFX_NONE:
        default:
            break;
    }
}

bool synth_has_active_voices(const synth_t *syn) {
    for (uint32_t i = 0; i < SYNTH_MAX_VOICES; ++i) {
        if (syn->voices[i].active) return true;
    }
    return false;
}

void synth_render(synth_t *syn, int16_t *out, uint32_t frames) {
    // Fast idle path: zero CPU spent when no voices are playing and volume is settled.
    if (!synth_has_active_voices(syn) &&
        syn->volume_current_q15 == syn->volume_target_q15) {
        memset(out, 0, frames * sizeof(int16_t));
        return;
    }

    const int32_t vol_step = 262; // ~0.008 in Q15

    for (uint32_t f = 0; f < frames; ++f) {
        int32_t diff = syn->volume_target_q15 - syn->volume_current_q15;
        if (diff > vol_step) syn->volume_current_q15 += vol_step;
        else if (diff < -vol_step) syn->volume_current_q15 -= vol_step;
        else syn->volume_current_q15 = syn->volume_target_q15;

        int32_t mix_q15 = 0;
        bool any = false;

        for (uint32_t i = 0; i < SYNTH_MAX_VOICES; ++i) {
            synth_voice_t *v = &syn->voices[i];
            if (!v->active) continue;
            any = true;

            if (v->delay > 0u) {
                v->delay--;
                continue;
            }

            if (v->age >= v->dur) {
                v->active = false;
                continue;
            }

            int32_t fade_q15 = 32768;
            if (v->age < 28u) fade_q15 = (int32_t)(v->age * 1170u);
            const uint32_t rem = v->dur - v->age;
            if (rem < 64u) fade_q15 = (fade_q15 * (int32_t)(rem << 9)) >> 15;

            const uint32_t p = v->phase;
            int32_t sig = 0;
            if (v->kind == VOICE_RATCHET) {
                int32_t body = lut_sin_q15(p) + ((lut_sin_q15(p << 1) * 11469) >> 15);
                int32_t click = 0;
                if (v->age < 38u) {
                    int32_t click_env_q15 = (int32_t)((38u - v->age) * 862u);
                    int32_t n_q15 = fast_noise_q15(&v->noise_state);
                    click = (int32_t)((((int64_t)n_q15 * click_env_q15) >> 15) * v->noise_amp_q15 >> 15);
                }
                sig = (int32_t)(((int64_t)body * 23593) >> 15) + click;
            } else if (v->kind == VOICE_BOOP) {
                int32_t s1 = lut_sin_q15(p);
                int32_t s3 = lut_sin_q15(p * 3u);
                int32_t harm_q15 = (int32_t)(v->harm_q30 >> 15);
                int32_t h_term = (int32_t)(((int64_t)s3 * 7209) >> 15);
                sig = (int32_t)(((int64_t)s1 * 25559 + (int64_t)h_term * harm_q15) >> 15);
                v->harm_q30 = (v->harm_q30 > v->harm_mul_q31) ? (v->harm_q30 - v->harm_mul_q31) : 0u;
            } else {
                int32_t s1 = lut_sin_q15(p);
                int32_t s2 = lut_sin_q15(p << 1);
                int32_t harm_q15 = (int32_t)(v->harm_q30 >> 15);
                int32_t h_term = (int32_t)(((int64_t)s2 * 6554) >> 15);
                sig = (int32_t)(((int64_t)s1 * 26214 + (int64_t)h_term * harm_q15) >> 15);
                v->harm_q30 = q30_mul_q31(v->harm_q30, v->harm_mul_q31);
            }

            int32_t env_q15 = (int32_t)(v->env_q30 >> 15);
            int32_t env_eff_q15 = (int32_t)(((int64_t)env_q15 * fade_q15) >> 15);
            mix_q15 += (int32_t)(((int64_t)sig * env_eff_q15) >> 15);

            v->env_q30 = q30_mul_q31(v->env_q30, v->env_mul_q31);
            v->phase += v->phase_inc;
            v->phase_inc += (uint32_t)v->phase_inc_step;
            v->age++;
        }

        if (!any || syn->volume_current_q15 <= 3) {
            out[f] = 0;
        } else {
            int64_t x = ((int64_t)mix_q15 * syn->volume_current_q15) >> 15;
            x = (x * 29491) >> 15; // * 0.90
            int32_t clipped;
            if (x > 39321) {
                clipped = 26865; // Matches cubic branch at x=39321 (continuous, zero step jump).
            } else if (x < -39321) {
                clipped = -26865;
            } else {
                int64_t x2 = (x * x) >> 15;
                int64_t x3 = (x2 * x) >> 15;
                clipped = (int32_t)(x - ((x3 * 7209) >> 15));
            }
            if (clipped > 32767) clipped = 32767;
            if (clipped < -32767) clipped = -32767;
            out[f] = (int16_t)clipped;
        }
    }
}
