// Black-box offline acoustic Eval scorecard for physlab mic_trigger.
// Feeds synthetic, real-desk-calibrated 24 kHz mono PCM frames strictly via public API.
#include "mic_trigger.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAMPLE_RATE_HZ 24000.0f
#define FRAME_MS       ((float)MIC_FRAME_SAMPLES * 1000.0f / SAMPLE_RATE_HZ)
#define MAX_LATENCIES  256
#define MAX_LAT_MS     75.0f

static uint32_t s_rng = 0x2468ace1u;

static int16_t rand_range(int16_t amp) {
    s_rng = s_rng * 1664525u + 1013904223u;
    int32_t span = (int32_t)amp * 2 + 1;
    return (int16_t)(((int32_t)(s_rng >> 16) % span) - (int32_t)amp);
}

static void fill_ambient(int16_t *pcm, int16_t amp) {
    for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
        pcm[i] = rand_range(amp);
    }
}

static void warmup(mic_trigger_t *mt, int16_t amb_amp, int frames) {
    int16_t pcm[MIC_FRAME_SAMPLES];
    for (int f = 0; f < frames; ++f) {
        fill_ambient(pcm, amb_amp);
        (void)mic_trigger_process(mt, pcm, MIC_FRAME_SAMPLES, false);
    }
}

static int cmp_float(const void *a, const void *b) {
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

static float calc_p99(float *arr, int n) {
    if (n <= 0) return 0.0f;
    qsort(arr, (size_t)n, sizeof(float), cmp_float);
    int idx = (int)ceilf(0.99f * (float)n) - 1;
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    return arr[idx];
}

// Feed a damped sinusoidal impulse starting at offset_samples from frame 0.
// Returns true if MIC_EV_TRIGGER fired and writes latency (ms from onset to event).
static bool feed_impulse(mic_trigger_t *mt, float amp, uint32_t offset_samples,
                         float tau_ms, float freq_hz, int16_t amb_amp,
                         int total_frames, bool spk_active,
                         mic_event_t *out_ev, float *out_latency_ms) {
    int16_t pcm[MIC_FRAME_SAMPLES];
    float tau_samps = tau_ms * SAMPLE_RATE_HZ / 1000.0f;
    mic_event_t got = MIC_EV_NONE;
    bool triggered = false;
    for (int kf = 0; kf < total_frames; ++kf) {
        for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
            int32_t raw_idx = (int32_t)((uint32_t)kf * MIC_FRAME_SAMPLES + i) - (int32_t)offset_samples;
            float s = (float)rand_range(amb_amp);
            if (raw_idx >= 0) {
                float idx = (float)raw_idx;
                float env = (raw_idx < 24) ? (idx / 24.0f) : expf(-(idx - 24.0f) / tau_samps);
                s += sinf(2.0f * 3.14159265f * freq_hz * idx / SAMPLE_RATE_HZ) * amp * env;
            }
            if (s > 32767.0f) s = 32767.0f;
            if (s < -32767.0f) s = -32767.0f;
            pcm[i] = (int16_t)s;
        }
        mic_event_t ev = mic_trigger_process(mt, pcm, MIC_FRAME_SAMPLES, spk_active);
        if (ev != MIC_EV_NONE) {
            got = ev;
            if (ev == MIC_EV_TRIGGER && !triggered) {
                int32_t end_sample = (kf + 1) * (int32_t)MIC_FRAME_SAMPLES;
                if (out_latency_ms) {
                    *out_latency_ms = (float)(end_sample - (int32_t)offset_samples) * 1000.0f / SAMPLE_RATE_HZ;
                }
                triggered = true;
            }
        }
    }
    if (out_ev) *out_ev = got;
    return triggered;
}

static int run_neg_suite(int *out_cases, int *out_fp) {
    int cases = 0;
    int fp = 0;
    int16_t pcm[MIC_FRAME_SAMPLES];
    mic_trigger_t mt;

    // 1. 30 s quiet ambient (+18 dB floor ~25..55), SINGLE & DOUBLE
    for (int m = 0; m < 2; ++m) {
        cases++;
        mic_trigger_init(&mt, (m == 0) ? MIC_TRIG_SINGLE : MIC_TRIG_DOUBLE);
        warmup(&mt, 50, 30);
        int local_fp = 0;
        for (int f = 0; f < 2813; ++f) { // ~30 s
            fill_ambient(pcm, (f & 1) ? 55 : 45);
            if (mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_TRIGGER) local_fp++;
        }
        if (local_fp) {
            fprintf(stderr, "  [NEG FAIL] quiet ambient mode=%d fp=%d\n", m, local_fp);
            fp += local_fp;
        }
    }

    // 2. 30 s modulated multi-formant speech (scaled from real desk capture /4: peak 700..1900)
    for (int m = 0; m < 2; ++m) {
        cases++;
        mic_trigger_init(&mt, (m == 0) ? MIC_TRIG_SINGLE : MIC_TRIG_DOUBLE);
        warmup(&mt, 50, 30);
        uint32_t sidx = 0u;
        int local_fp = 0;
        for (int f = 0; f < 2813; ++f) {
            float syll_env = 0.55f + 0.45f * sinf(2.0f * 3.14159265f * 3.2f * (float)f / 93.75f);
            float amp = 750.0f + 1100.0f * syll_env;
            for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
                float t = (float)sidx++ / SAMPLE_RATE_HZ;
                float w = 0.50f * sinf(2.0f * 3.14159265f * 220.0f * t) +
                          0.32f * sinf(2.0f * 3.14159265f * 440.0f * t) +
                          0.18f * sinf(2.0f * 3.14159265f * 660.0f * t);
                pcm[i] = (int16_t)(w * amp + (float)rand_range(40));
            }
            if (mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_TRIGGER) local_fp++;
        }
        if (local_fp) {
            fprintf(stderr, "  [NEG FAIL] speech mode=%d fp=%d\n", m, local_fp);
            fp += local_fp;
        }
    }

    // 3. 20 plosive speech utterances (peak 3600..4800 + 140..240 ms vowel) x 2 modes
    for (int m = 0; m < 2; ++m) {
        for (int u = 0; u < 20; ++u) {
            cases++;
            mic_trigger_init(&mt, (m == 0) ? MIC_TRIG_SINGLE : MIC_TRIG_DOUBLE);
            warmup(&mt, 50, 30);
            float p_amp = 3600.0f + (float)((u % 5) * 300);
            int vowel_frames = 14 + (u % 9); // ~150..235 ms
            uint32_t p_idx = 0u;
            int local_fp = 0;
            for (int f = 0; f < vowel_frames; ++f) {
                for (uint32_t i = 0; i < MIC_FRAME_SAMPLES; ++i) {
                    float t = (float)p_idx++ / SAMPLE_RATE_HZ;
                    float v = (0.60f * sinf(2.0f * 3.14159265f * 220.0f * t) +
                               0.40f * sinf(2.0f * 3.14159265f * 440.0f * t)) * 2200.0f;
                    if (f == 0 && i >= 96u && i < 124u) {
                        v = sinf(2.0f * 3.14159265f * 600.0f * t) * p_amp;
                    }
                    pcm[i] = (int16_t)(v + (float)rand_range(40));
                }
                if (mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_TRIGGER) local_fp++;
            }
            if (local_fp) {
                fprintf(stderr, "  [NEG FAIL] plosive mode=%d u=%d p_amp=%.0f fp=%d\n", m, u, p_amp, local_fp);
                fp += local_fp;
            }
        }
    }

    // 4. 16 high-frequency sibilant/clatter bursts (3800..6500 Hz, peak 3500..8000)
    for (int i = 0; i < 16; ++i) {
        cases++;
        mic_trigger_init(&mt, MIC_TRIG_SINGLE);
        warmup(&mt, 50, 30);
        float freq = 3800.0f + (float)(i * 180);
        float amp = 3500.0f + (float)((i % 4) * 1500);
        uint32_t off = (uint32_t)((i % 8) * 32);
        if (feed_impulse(&mt, amp, off, 22.0f, freq, 45, 9, false, NULL, NULL)) {
            fprintf(stderr, "  [NEG FAIL] hf burst i=%d freq=%.0f amp=%.0f\n", i, freq, amp);
            fp++;
        }
    }

    // 5. 10 speaker-active + reverb-tail echo blasts inside blanking window
    for (int i = 0; i < 10; ++i) {
        cases++;
        mic_trigger_init(&mt, MIC_TRIG_SINGLE);
        warmup(&mt, 50, 30);
        bool case_fp = false;
        for (int f = 0; f < 6; ++f) {
            for (uint32_t s = 0; s < MIC_FRAME_SAMPLES; ++s) {
                float t = (float)(f * (int)MIC_FRAME_SAMPLES + (int)s) / SAMPLE_RATE_HZ;
                pcm[s] = (int16_t)(sinf(2.0f * 3.14159265f * 1046.5f * t) * 22000.0f);
            }
            if (mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, true) == MIC_EV_TRIGGER) case_fp = true;
        }
        int delay_f = i % 5; // 0..4 frames into 12-frame blanking tail
        for (int f = 0; f < delay_f; ++f) {
            fill_ambient(pcm, 50);
            if (mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false) == MIC_EV_TRIGGER) case_fp = true;
        }
        if (feed_impulse(&mt, 26000.0f, 32u, 10.0f, 320.0f, 50, 6, false, NULL, NULL)) {
            case_fp = true;
        }
        if (case_fp) {
            fprintf(stderr, "  [NEG FAIL] echo blast i=%d delay_f=%d\n", i, delay_f);
            fp++;
        }
    }

    // 6. 16 single-knock + realistic 320 Hz table bounce trials in DOUBLE mode
    for (int i = 0; i < 16; ++i) {
        cases++;
        mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
        warmup(&mt, 50, 30);
        uint32_t off = (uint32_t)((i % 8) * 32);
        mic_event_t ev1 = MIC_EV_NONE;
        (void)feed_impulse(&mt, 9000.0f, off, 10.0f, 320.0f, 50, 6, false, &ev1, NULL);
        // Realistic 320 Hz damped bounce inside MIC_REFRACTORY_FRAMES (no Nyquist square).
        mic_event_t bounce_ev = MIC_EV_NONE;
        bool bounce_hit = feed_impulse(&mt, 5500.0f, 0u, 6.0f, 320.0f, 50, 6, false, &bounce_ev, NULL);
        if (bounce_hit || mt.status.trigger_count > 0u) {
            fprintf(stderr, "  [NEG FAIL] double bounce i=%d off=%u ev=%d\n", i, off, (int)bounce_ev);
            fp++;
        }
    }

    *out_cases = cases;
    *out_fp = fp;
    return (fp == 0) ? 0 : 1;
}

static int run_single_pos_suite(int *out_cases, int *out_tp, float *out_p99) {
    typedef struct {
        const char *name;
        float amp;
        float tau_ms;
        float freq_hz;
        int16_t amb;
    } surface_t;

    const surface_t surfaces[4] = {
        { "wood_320hz",     9000.0f,  15.0f, 320.0f, 50 },
        { "hollow_240hz",   8500.0f,  24.0f, 240.0f, 50 },
        { "clipped_slam",  65000.0f,  10.0f, 320.0f, 50 },
        { "crisp_900hz",    7500.0f,  10.0f, 900.0f, 50 },
    };

    float lats[MAX_LATENCIES];
    int n_lat = 0;
    int cases = 0, tp = 0;
    mic_trigger_t mt;

    for (int s = 0; s < 4; ++s) {
        for (int ph = 0; ph < 8; ++ph) {
            cases++;
            mic_trigger_init(&mt, MIC_TRIG_SINGLE);
            warmup(&mt, surfaces[s].amb, 30);
            float lat = 0.0f;
            if (feed_impulse(&mt, surfaces[s].amp, (uint32_t)(ph * 32),
                             surfaces[s].tau_ms, surfaces[s].freq_hz,
                             surfaces[s].amb, 9, false, NULL, &lat)) {
                tp++;
                if (n_lat < MAX_LATENCIES) lats[n_lat++] = lat;
            } else {
                fprintf(stderr, "  [POS-1 FAIL] %s phase=%d\n", surfaces[s].name, ph * 32);
            }
        }
    }

    // 4 noisy-cafe knocks (floor ~120)
    for (int ph = 0; ph < 4; ++ph) {
        cases++;
        mic_trigger_init(&mt, MIC_TRIG_SINGLE);
        warmup(&mt, 240, 35);
        float lat = 0.0f;
        if (feed_impulse(&mt, 11000.0f, (uint32_t)(ph * 64), 12.0f, 320.0f,
                         240, 9, false, NULL, &lat)) {
            tp++;
            if (n_lat < MAX_LATENCIES) lats[n_lat++] = lat;
        } else {
            fprintf(stderr, "  [POS-1 FAIL] cafe_floor120 phase=%d\n", ph * 64);
        }
    }

    *out_cases = cases;
    *out_tp = tp;
    *out_p99 = calc_p99(lats, n_lat);
    return (tp == cases && *out_p99 <= MAX_LAT_MS) ? 0 : 1;
}

static int run_double_pos_suite(int *out_cases, int *out_tp, float *out_p99) {
    const int gaps_ms[6] = { 120, 160, 220, 320, 480, 580 };
    float lats[MAX_LATENCIES];
    int n_lat = 0;
    int cases = 0, tp = 0;
    int16_t pcm[MIC_FRAME_SAMPLES];
    mic_trigger_t mt;

    for (int g = 0; g < 6; ++g) {
        for (int ph = 0; ph < 4; ++ph) {
            cases++;
            mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
            warmup(&mt, 50, 30);

            uint32_t off1 = (uint32_t)(ph * 64);
            mic_event_t ev1 = MIC_EV_NONE;
            (void)feed_impulse(&mt, 9500.0f, off1, 10.0f, 320.0f, 50, 6, false, &ev1, NULL);
            if (ev1 != MIC_EV_FIRST_KNOCK) {
                fprintf(stderr, "  [POS-2 FAIL] gap=%d ph=%d missed 1st knock\n", gaps_ms[g], ph * 64);
                continue;
            }

            // Fill ambient gap between knock 1 frames (6 * 10.67 ms = 64 ms) and knock 2 onset.
            int total_gap_samples = (int)((float)gaps_ms[g] * SAMPLE_RATE_HZ / 1000.0f) + (int)off1;
            int consumed = 6 * (int)MIC_FRAME_SAMPLES;
            int rem_samples = total_gap_samples - consumed;
            if (rem_samples < 0) rem_samples = 0;
            int gap_frames = rem_samples / (int)MIC_FRAME_SAMPLES;
            uint32_t off2 = (uint32_t)(rem_samples % (int)MIC_FRAME_SAMPLES);
            for (int f = 0; f < gap_frames; ++f) {
                fill_ambient(pcm, 50);
                (void)mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false);
            }

            float amp2 = 2800.0f + (float)((g % 4) * 550);
            float lat = 0.0f;
            if (feed_impulse(&mt, amp2, off2, 8.5f, 340.0f, 50, 8, false, NULL, &lat)) {
                tp++;
                if (n_lat < MAX_LATENCIES) lats[n_lat++] = lat;
            } else {
                fprintf(stderr, "  [POS-2 FAIL] gap=%d ph=%d amp2=%.0f missed 2nd knock\n",
                        gaps_ms[g], ph * 64, amp2);
            }
        }
    }

    *out_cases = cases;
    *out_tp = tp;
    *out_p99 = calc_p99(lats, n_lat);
    return (tp == cases && *out_p99 <= MAX_LAT_MS) ? 0 : 1;
}

static int run_consec_post_echo_suite(int *out_cases, int *out_tp, float *out_p99) {
    float lats[MAX_LATENCIES];
    int n_lat = 0;
    int cases = 0, tp = 0;
    int16_t pcm[MIC_FRAME_SAMPLES];
    mic_trigger_t mt;

    for (int ph = 0; ph < 8; ++ph) {
        cases++;
        mic_trigger_init(&mt, MIC_TRIG_DOUBLE);
        warmup(&mt, 50, 30);

        // 1st double-knock
        mic_event_t ev1 = MIC_EV_NONE;
        (void)feed_impulse(&mt, 9000.0f, (uint32_t)(ph * 32), 10.0f, 320.0f, 50, 6, false, &ev1, NULL);
        for (int f = 0; f < 10; ++f) {
            fill_ambient(pcm, 50);
            (void)mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false);
        }
        bool first_ok = feed_impulse(&mt, 4000.0f, 0u, 9.0f, 320.0f, 50, 7, false, NULL, NULL);
        if (!first_ok) {
            fprintf(stderr, "  [POS-3 FAIL] ph=%d 1st round missed\n", ph * 32);
            continue;
        }

        // 600 ms speaker playback (1046.5 Hz tone) + 128 ms blanking drain + ~30 ms quiet gap
        for (int f = 0; f < 56; ++f) {
            for (uint32_t s = 0; s < MIC_FRAME_SAMPLES; ++s) {
                float t = (float)(f * (int)MIC_FRAME_SAMPLES + (int)s) / SAMPLE_RATE_HZ;
                pcm[s] = (int16_t)(sinf(2.0f * 3.14159265f * 1046.5f * t) * 18000.0f);
            }
            (void)mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, true);
        }
        for (int f = 0; f < (int)MIC_BLANK_TAIL_FRAMES + 3; ++f) {
            fill_ambient(pcm, 50);
            (void)mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false);
        }

        // Immediate 2nd double-knock
        mic_event_t ev3 = MIC_EV_NONE;
        (void)feed_impulse(&mt, 9000.0f, (uint32_t)(ph * 32), 10.0f, 320.0f, 50, 6, false, &ev3, NULL);
        for (int f = 0; f < 10; ++f) {
            fill_ambient(pcm, 50);
            (void)mic_trigger_process(&mt, pcm, MIC_FRAME_SAMPLES, false);
        }
        float lat = 0.0f;
        if (ev3 == MIC_EV_FIRST_KNOCK &&
            feed_impulse(&mt, 4000.0f, 0u, 9.0f, 320.0f, 50, 7, false, NULL, &lat)) {
            tp++;
            if (n_lat < MAX_LATENCIES) lats[n_lat++] = lat;
        } else {
            fprintf(stderr, "  [POS-3 FAIL] ph=%d post-echo 2nd round missed (ev3=%d)\n", ph * 32, (int)ev3);
        }
    }

    *out_cases = cases;
    *out_tp = tp;
    *out_p99 = calc_p99(lats, n_lat);
    return (tp == cases && *out_p99 <= MAX_LAT_MS) ? 0 : 1;
}

int main(void) {
    int fail = 0;
    int neg_n = 0, neg_fp = 0;
    int p1_n = 0, p1_tp = 0; float p1_p99 = 0.0f;
    int p2_n = 0, p2_tp = 0; float p2_p99 = 0.0f;
    int p3_n = 0, p3_tp = 0; float p3_p99 = 0.0f;

    fail |= run_neg_suite(&neg_n, &neg_fp);
    fail |= run_single_pos_suite(&p1_n, &p1_tp, &p1_p99);
    fail |= run_double_pos_suite(&p2_n, &p2_tp, &p2_p99);
    fail |= run_consec_post_echo_suite(&p3_n, &p3_tp, &p3_p99);

    int total_n = neg_n + p1_n + p2_n + p3_n;
    int total_ok = (neg_n - neg_fp) + p1_tp + p2_tp + p3_tp;
    if (total_ok < 0) total_ok = 0;

    printf("=== physlab Acoustic Black-Box Eval ===\n");
    printf("[NEG] False-positive reject : %2d/%2d ok | FP=%d | FPR=%.2f%% (gate 0.00%%)\n",
           neg_n - neg_fp, neg_n, neg_fp, 100.0f * (float)neg_fp / (float)neg_n);
    printf("[POS] Single multi-phase    : %2d/%2d ok | Recall=%.1f%% | Max/P99=%.1fms (gate <=%.0fms)\n",
           p1_tp, p1_n, 100.0f * (float)p1_tp / (float)p1_n, p1_p99, MAX_LAT_MS);
    printf("[POS] Double rhythm/soft2nd : %2d/%2d ok | Recall=%.1f%% | Max/P99=%.1fms (gate <=%.0fms)\n",
           p2_tp, p2_n, 100.0f * (float)p2_tp / (float)p2_n, p2_p99, MAX_LAT_MS);
    printf("[POS] Consec post-echo 2x   : %2d/%2d ok | Recall=%.1f%% | Max/P99=%.1fms (gate <=%.0fms)\n",
           p3_tp, p3_n, 100.0f * (float)p3_tp / (float)p3_n, p3_p99, MAX_LAT_MS);
    printf("TOTAL: %d/%d (%s)\n", total_ok, total_n, fail ? "FAIL" : "PASS");
    return fail;
}
