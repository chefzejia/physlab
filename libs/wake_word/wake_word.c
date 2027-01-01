// Pure C99/C11 fixed-point zero-NN wake-word engine (no float, no double, no math.h).
// Window-CMVN 5-frame spliced MFCC + Structured Semi-Markov Monotonic DP.
#include "wake_word.h"

#include <stddef.h>
#include <string.h>

static const int16_t s_hann256_half_q15[128] = {
        0,     5,    20,    45,    80,   124,   179,   243,   317,   401,   495,   598,   711,   833,   965,  1106,
     1257,  1416,  1585,  1763,  1949,  2145,  2349,  2561,  2782,  3011,  3249,  3494,  3747,  4008,  4276,  4552,
     4834,  5124,  5421,  5724,  6034,  6350,  6672,  7000,  7334,  7673,  8018,  8367,  8722,  9081,  9444,  9812,
    10184, 10559, 10938, 11321, 11706, 12094, 12485, 12879, 13274, 13671, 14070, 14470, 14872, 15274, 15677, 16081,
    16484, 16888, 17291, 17694, 18096, 18497, 18897, 19295, 19691, 20085, 20477, 20867, 21254, 21638, 22019, 22396,
    22770, 23139, 23505, 23866, 24223, 24575, 24922, 25264, 25601, 25932, 26257, 26576, 26889, 27195, 27495, 27789,
    28075, 28354, 28626, 28891, 29148, 29397, 29638, 29871, 30096, 30313, 30521, 30721, 30912, 31094, 31267, 31432,
    31587, 31732, 31869, 31996, 32114, 32222, 32320, 32409, 32488, 32557, 32617, 32666, 32706, 32736, 32756, 32766,
};

static const int16_t s_cos256_q15[128] = {
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,  32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,  27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,  18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,   6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
         0,   -804,  -1608,  -2410,  -3212,  -4011,  -4808,  -5602,  -6393,  -7179,  -7962,  -8739,  -9512, -10278, -11039, -11793,
    -12539, -13279, -14010, -14732, -15446, -16151, -16846, -17530, -18204, -18868, -19519, -20159, -20787, -21403, -22005, -22594,
    -23170, -23731, -24279, -24811, -25329, -25832, -26319, -26790, -27245, -27683, -28105, -28510, -28898, -29268, -29621, -29956,
    -30273, -30571, -30852, -31113, -31356, -31580, -31785, -31971, -32137, -32285, -32412, -32521, -32609, -32678, -32728, -32757,
};

static const int16_t s_sin256_q15[128] = {
         0,    804,   1608,   2410,   3212,   4011,   4808,   5602,   6393,   7179,   7962,   8739,   9512,  10278,  11039,  11793,
     12539,  13279,  14010,  14732,  15446,  16151,  16846,  17530,  18204,  18868,  19519,  20159,  20787,  21403,  22005,  22594,
     23170,  23731,  24279,  24811,  25329,  25832,  26319,  26790,  27245,  27683,  28105,  28510,  28898,  29268,  29621,  29956,
     30273,  30571,  30852,  31113,  31356,  31580,  31785,  31971,  32137,  32285,  32412,  32521,  32609,  32678,  32728,  32757,
     32767,  32757,  32728,  32678,  32609,  32521,  32412,  32285,  32137,  31971,  31785,  31580,  31356,  31113,  30852,  30571,
     30273,  29956,  29621,  29268,  28898,  28510,  28105,  27683,  27245,  26790,  26319,  25832,  25329,  24811,  24279,  23731,
     23170,  22594,  22005,  21403,  20787,  20159,  19519,  18868,  18204,  17530,  16846,  16151,  15446,  14732,  14010,  13279,
     12539,  11793,  11039,  10278,   9512,   8739,   7962,   7179,   6393,   5602,   4808,   4011,   3212,   2410,   1608,    804,
};

static const uint8_t s_mel_bin_start[WAKE_NUM_MEL] = { 5u, 7u, 10u, 12u, 15u, 18u, 22u, 25u, 29u, 34u, 38u, 43u, 49u, 55u, 61u, 69u, 76u, 85u, 94u, 104u };
static const uint8_t s_mel_bin_count[WAKE_NUM_MEL] = { 4u, 4u, 4u, 5u, 6u, 6u, 6u, 8u, 8u, 8u, 10u, 11u, 11u, 13u, 14u, 15u, 17u, 18u, 19u, 21u };
static const uint16_t s_mel_w_offset[WAKE_NUM_MEL] = { 0u, 4u, 8u, 12u, 17u, 23u, 29u, 35u, 43u, 51u, 59u, 69u, 80u, 91u, 104u, 118u, 133u, 150u, 168u, 187u };
static const uint16_t s_mel_weights_q15[208] = {
    16384, 32767, 21845, 10922, 10922, 21845, 32767, 16384, 16384, 32767, 21845, 10922, 10922, 21845, 32767, 21845,
    10922, 10922, 21845, 32767, 24575, 16384,  8192,  8192, 16384, 24575, 32767, 21845, 10922, 10922, 21845, 32767,
    24575, 16384,  8192,  8192, 16384, 24575, 32767, 26214, 19660, 13107,  6553,  6553, 13107, 19660, 26214, 32767,
    24575, 16384,  8192,  8192, 16384, 24575, 32767, 26214, 19660, 13107,  6553,  6553, 13107, 19660, 26214, 32767,
    27306, 21845, 16384, 10922,  5461,  5461, 10922, 16384, 21845, 27306, 32767, 27306, 21845, 16384, 10922,  5461,
     5461, 10922, 16384, 21845, 27306, 32767, 27306, 21845, 16384, 10922,  5461,  5461, 10922, 16384, 21845, 27306,
    32767, 28671, 24575, 20479, 16384, 12288,  8192,  4096,  4096,  8192, 12288, 16384, 20479, 24575, 28671, 32767,
    28086, 23405, 18724, 14043,  9362,  4681,  4681,  9362, 14043, 18724, 23405, 28086, 32767, 29126, 25485, 21845,
    18204, 14563, 10922,  7282,  3641,  3641,  7282, 10922, 14563, 18204, 21845, 25485, 29126, 32767, 29126, 25485,
    21845, 18204, 14563, 10922,  7282,  3641,  3641,  7282, 10922, 14563, 18204, 21845, 25485, 29126, 32767, 29490,
    26214, 22937, 19660, 16384, 13107,  9830,  6553,  3277,  3277,  6553,  9830, 13107, 16384, 19660, 22937, 26214,
    29490, 32767, 29490, 26214, 22937, 19660, 16384, 13107,  9830,  6553,  3277,  3277,  6553,  9830, 13107, 16384,
    19660, 22937, 26214, 29490, 32767, 30036, 27306, 24575, 21845, 19114, 16384, 13653, 10922,  8192,  5461,  2731,
};

static const int16_t s_dct_q14[WAKE_NUM_CEP * WAKE_NUM_MEL] = {
      5165,   5038,   4787,   4418,   3940,   3365,   2707,   1983,   1209,    407,   -407,  -1209,  -1983,  -2707,  -3365,  -3940,  -4418,  -4787,  -5038,  -5165,
      5117,   4616,   3664,   2352,    810,   -810,  -2352,  -3664,  -4616,  -5117,  -5117,  -4616,  -3664,  -2352,   -810,    810,   2352,   3664,   4616,   5117,
      5038,   3940,   1983,   -407,  -2707,  -4418,  -5165,  -4787,  -3365,  -1209,   1209,   3365,   4787,   5165,   4418,   2707,    407,  -1983,  -3940,  -5038,
      4927,   3045,      0,  -3045,  -4927,  -4927,  -3045,      0,   3045,   4927,   4927,   3045,      0,  -3045,  -4927,  -4927,  -3045,      0,   3045,   4927,
      4787,   1983,  -1983,  -4787,  -4787,  -1983,   1983,   4787,   4787,   1983,  -1983,  -4787,  -4787,  -1983,   1983,   4787,   4787,   1983,  -1983,  -4787,
      4616,    810,  -3664,  -5117,  -2352,   2352,   5117,   3664,   -810,  -4616,  -4616,   -810,   3664,   5117,   2352,  -2352,  -5117,  -3664,    810,   4616,
      4418,   -407,  -4787,  -3940,   1209,   5038,   3365,  -1983,  -5165,  -2707,   2707,   5165,   1983,  -3365,  -5038,  -1209,   3940,   4787,    407,  -4418,
      4192,  -1601,  -5181,  -1601,   4192,   4192,  -1601,  -5181,  -1601,   4192,   4192,  -1601,  -5181,  -1601,   4192,   4192,  -1601,  -5181,  -1601,   4192,
      3940,  -2707,  -4787,   1209,   5165,    407,  -5038,  -1983,   4418,   3365,  -3365,  -4418,   1983,   5038,   -407,  -5165,  -1209,   4787,   2707,  -3940,
      3664,  -3664,  -3664,   3664,   3664,  -3664,  -3664,   3664,   3664,  -3664,  -3664,   3664,   3664,  -3664,  -3664,   3664,   3664,  -3664,  -3664,   3664,
      3365,  -4418,  -1983,   5038,    407,  -5165,   1209,   4787,  -2707,  -3940,   3940,   2707,  -4787,  -1209,   5165,   -407,  -5038,   1983,   4418,  -3365,
      3045,  -4927,      0,   4927,  -3045,  -3045,   4927,      0,  -4927,   3045,   3045,  -4927,      0,   4927,  -3045,  -3045,   4927,      0,  -4927,   3045,
};

static const int32_t s_inv_d_q12[WAKE_MAX_SEG_DUR + 1u] = {
    0, 4096, 2048, 1365, 1024, 819, 683, 585, 512, 455, 410, 372, 341
};

static const int8_t s_splice_offsets[WAKE_SPLICE_FRAMES] = { -4, -2, 0, 2, 4 };

static uint32_t isqrt64(uint64_t x) {
    uint64_t op = x;
    uint64_t res = 0u;
    uint64_t one = (uint64_t)1u << 62;
    while (one > op) {
        one >>= 2;
    }
    while (one != 0u) {
        if (op >= res + one) {
            op -= res + one;
            res = (res >> 1) + one;
        } else {
            res >>= 1;
        }
        one >>= 2;
    }
    return (uint32_t)res;
}

static int16_t fast_log2_q8(uint32_t v) {
    if (v == 0u) return 0;
    uint32_t msb = 0u;
    uint32_t t = v;
    while (t > 1u) {
        t >>= 1;
        msb++;
    }
    uint32_t m = (msb >= 8u) ? (v >> (msb - 8u)) : (v << (8u - msb));
    uint32_t frac = m - 256u;
    // Quadratic refinement for log2(1 + x): max error < 0.006 bits.
    uint32_t frac_q8 = frac + ((frac * (256u - frac)) >> 10);
    uint32_t out = (msb << 8) + frac_q8;
    if (out > 32767u) out = 32767u;
    return (int16_t)out;
}

static inline int16_t hann_q15(uint32_t i) {
    return (i < (WAKE_FFT_SIZE / 2u))
               ? s_hann256_half_q15[i]
               : s_hann256_half_q15[(WAKE_FFT_SIZE - 1u) - i];
}

static inline int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// In-place 128-point radix-2 DIT forward FFT using 256-entry half-circle LUTs.
static void fft128_forward(int32_t *re, int32_t *im) {
    const uint32_t n = WAKE_FFT_SIZE / 2u;
    for (uint32_t i = 1u, j = 0u; i < n; ++i) {
        uint32_t bit = n >> 1;
        while (j & bit) {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if (i < j) {
            int32_t tr = re[i]; re[i] = re[j]; re[j] = tr;
            int32_t ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }

    for (uint32_t len = 2u; len <= n; len <<= 1) {
        uint32_t half = len >> 1;
        uint32_t step = WAKE_FFT_SIZE / len;
        for (uint32_t base = 0u; base < n; base += len) {
            for (uint32_t k = 0u; k < half; ++k) {
                uint32_t tw_idx = k * step;
                int32_t wr = s_cos256_q15[tw_idx];
                int32_t wi = -s_sin256_q15[tw_idx];
                uint32_t i0 = base + k;
                uint32_t i1 = i0 + half;
                int32_t ur = re[i0];
                int32_t ui = im[i0];
                int32_t vr = (int32_t)(((int64_t)re[i1] * wr - (int64_t)im[i1] * wi) / 32768LL);
                int32_t vi = (int32_t)(((int64_t)re[i1] * wi + (int64_t)im[i1] * wr) / 32768LL);
                re[i0] = ur + vr;
                im[i0] = ui + vi;
                re[i1] = ur - vr;
                im[i1] = ui - vi;
            }
        }
    }
}

static void compute_hop_cepstrum(wake_word_t *ww) {
    int32_t *re = ww->scratch.fft.re;
    int32_t *im = ww->scratch.fft.im;
    uint32_t p = ww->pcm_pos;

    // Pack 256 real windowed samples into 128 complex even/odd pairs.
    for (uint32_t k = 0u; k < (WAKE_FFT_SIZE / 2u); ++k) {
        uint32_t i0 = (p + (k << 1)) & (WAKE_FFT_SIZE - 1u);
        uint32_t i1 = (i0 + 1u) & (WAKE_FFT_SIZE - 1u);
        int32_t x0 = (int32_t)(((int64_t)ww->pcm_ring[i0] * hann_q15(k << 1)) / 32768LL);
        int32_t x1 = (int32_t)(((int64_t)ww->pcm_ring[i1] * hann_q15((k << 1) + 1u)) / 32768LL);
        re[k] = x0;
        im[k] = x1;
    }

    fft128_forward(re, im);

    uint32_t mag[WAKE_FFT_SIZE / 2u];
    mag[0] = 0u;
    for (uint32_t k = 1u; k < (WAKE_FFT_SIZE / 2u); ++k) {
        uint32_t mk = (WAKE_FFT_SIZE / 2u) - k;
        int32_t zr = re[k];
        int32_t zi = im[k];
        int32_t cr = re[mk];
        int32_t ci = -im[mk];

        int32_t er = (zr + cr) / 2;
        int32_t ei = (zi + ci) / 2;
        int32_t or_ = (zi - ci) / 2;
        int32_t oi = (cr - zr) / 2;

        int32_t wr = s_cos256_q15[k];
        int32_t wi = -s_sin256_q15[k];
        int32_t tr = (int32_t)(((int64_t)wr * or_ - (int64_t)wi * oi) / 32768LL);
        int32_t ti = (int32_t)(((int64_t)wr * oi + (int64_t)wi * or_) / 32768LL);

        int32_t xr = er + tr;
        int32_t xi = ei + ti;
        mag[k] = isqrt64((uint64_t)((int64_t)xr * xr + (int64_t)xi * xi));
    }

    int16_t mel_q8[WAKE_NUM_MEL];
    uint64_t mel_lin_sum = 0u;
    int16_t mel_pk_q8 = 0;
    for (uint32_t m = 0u; m < WAKE_NUM_MEL; ++m) {
        uint32_t b0 = s_mel_bin_start[m];
        uint32_t cnt = s_mel_bin_count[m];
        uint32_t woff = s_mel_w_offset[m];
        uint64_t acc = 0u;
        for (uint32_t i = 0u; i < cnt; ++i) {
            acc += (uint64_t)mag[b0 + i] * (uint64_t)s_mel_weights_q15[woff + i];
        }
        uint32_t mel_val = (uint32_t)(acc >> 15);
        if (mel_val < 1u) mel_val = 1u;
        mel_lin_sum += (uint64_t)mel_val;
        mel_q8[m] = fast_log2_q8(mel_val);
        if (mel_q8[m] > mel_pk_q8) mel_pk_q8 = mel_q8[m];
    }

    uint32_t total_mel = (mel_lin_sum > 0xFFFFFFFFuLL) ? 0xFFFFFFFFu : (uint32_t)mel_lin_sum;
    if (total_mel < 1u) total_mel = 1u;

    // 36 dB intra-frame Mel floor clamp before DCT so clean/noisy fricatives match.
    int16_t mel_floor_q8 = (int16_t)(mel_pk_q8 - 1536);
    if (mel_floor_q8 < 0) mel_floor_q8 = 0;
    for (uint32_t m = 0u; m < WAKE_NUM_MEL; ++m) {
        if (mel_q8[m] < mel_floor_q8) mel_q8[m] = mel_floor_q8;
    }

    uint8_t row = ww->ring_pos;
    ww->elog_ring[row] = fast_log2_q8(total_mel);
    for (uint32_t c = 0u; c < WAKE_NUM_CEP; ++c) {
        const int16_t *drow = s_dct_q14 + c * WAKE_NUM_MEL;
        int64_t sum = 0;
        for (uint32_t m = 0u; m < WAKE_NUM_MEL; ++m) {
            sum += (int64_t)mel_q8[m] * (int64_t)drow[m];
        }
        int32_t v = (int32_t)(sum / 16384LL);
        ww->cep_ring[row][c] = (int16_t)clamp_i32(v, -32768, 32767);
    }

    ww->ring_pos = (uint8_t)((row + 1u) % WAKE_WIN_FRAMES);
    if (ww->ring_filled < WAKE_WIN_FRAMES) {
        ww->ring_filled++;
    }
}

static bool prepare_window_base(wake_word_t *ww) {
    if (ww->ring_filled < WAKE_WIN_FRAMES) {
        ww->vad_active = 0u;
        return false;
    }

    int16_t elog[WAKE_WIN_FRAMES];
    int32_t e_pk = -32768;
    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        uint32_t src = (ww->ring_pos + t) % WAKE_WIN_FRAMES;
        int16_t e = ww->elog_ring[src];
        elog[t] = e;
        if ((int32_t)e > e_pk) e_pk = (int32_t)e;
    }

    // Require active total spectral energy >= 8.0 bits in Q8.
    if (e_pk < 2048) {
        ww->vad_active = 0u;
        return false;
    }
    int32_t e_thr = e_pk - 1536; // 36 dB (6.0 bits) below window total-energy peak
    if (e_thr < 2048) e_thr = 2048;

    int32_t mu[WAKE_NUM_CEP];
    memset(mu, 0, sizeof(mu));
    uint32_t act_cnt = 0u;

    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        if ((int32_t)elog[t] >= e_thr) {
            uint32_t src = (ww->ring_pos + t) % WAKE_WIN_FRAMES;
            act_cnt++;
            for (uint32_t c = 0u; c < WAKE_NUM_CEP; ++c) {
                mu[c] += (int32_t)ww->cep_ring[src][c];
            }
        }
    }

    if (act_cnt < 12u) {
        ww->vad_active = 0u;
        return false;
    }
    ww->vad_active = 1u;

    for (uint32_t c = 0u; c < WAKE_NUM_CEP; ++c) {
        mu[c] /= (int32_t)act_cnt;
    }

    // Scalar RMS over active CMN cepstra preserves relative spectral balance.
    uint64_t sq_acc = 0u;
    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        if ((int32_t)elog[t] >= e_thr) {
            uint32_t src = (ww->ring_pos + t) % WAKE_WIN_FRAMES;
            for (uint32_t c = 0u; c < WAKE_NUM_CEP; ++c) {
                int32_t d = (int32_t)ww->cep_ring[src][c] - mu[c];
                sq_acc += (uint64_t)((int64_t)d * d);
            }
        }
    }
    int32_t rms_q8 = (int32_t)isqrt64(sq_acc / (uint64_t)(act_cnt * WAKE_NUM_CEP)) + 128;

    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        if ((int32_t)elog[t] < e_thr) {
            // Zero inactive cepstra so digital-zero silence never leaks -speaker_tilt into splices.
            for (uint32_t c = 0u; c < WAKE_NUM_CEP; ++c) {
                ww->base_feat[t][c] = 0;
            }
            continue;
        }
        uint32_t src = (ww->ring_pos + t) % WAKE_WIN_FRAMES;
        for (uint32_t c = 0u; c < WAKE_NUM_CEP; ++c) {
            int32_t d = (int32_t)ww->cep_ring[src][c] - mu[c];
            int32_t nv = (int32_t)(((int64_t)d * 64LL) / (int64_t)rms_q8);
            ww->base_feat[t][c] = (int16_t)clamp_i32(nv, -256, 256);
        }
    }

    // 39 dB dynamic floor clamp on total log-energy before computing delta-energy.
    int32_t e_floor = e_pk - 1664;
    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        if ((int32_t)elog[t] < e_floor) {
            elog[t] = (int16_t)e_floor;
        }
    }

    // Edge-padded energy delta normalized by active energy-delta RMS.
    int32_t de[WAKE_WIN_FRAMES];
    uint64_t de_sq_acc = 0u;
    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        uint32_t tp = (t + 1u < WAKE_WIN_FRAMES) ? (t + 1u) : (WAKE_WIN_FRAMES - 1u);
        uint32_t tm = (t > 0u) ? (t - 1u) : 0u;
        int32_t d = ((int32_t)elog[tp] - (int32_t)elog[tm]) / 2;
        de[t] = d;
        if ((int32_t)elog[t] >= e_thr) {
            de_sq_acc += (uint64_t)((int64_t)d * d);
        }
    }
    int32_t de_rms_q8 = (int32_t)isqrt64(de_sq_acc / (uint64_t)act_cnt) + 64;

    for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
        int32_t nv = (int32_t)(((int64_t)de[t] * 64LL) / (int64_t)de_rms_q8);
        ww->base_feat[t][WAKE_NUM_CEP] = (int16_t)clamp_i32(nv, -256, 256);
    }

    return true;
}

static bool score_current_window(wake_word_t *ww) {
    const wake_word_model_t *m = ww->model;
    if (!m || m->num_states == 0u || m->num_states > WAKE_MAX_STATES ||
        m->d_min == 0u || m->d_max < m->d_min || m->d_max > WAKE_MAX_SEG_DUR ||
        m->feat_dim != WAKE_FEAT_DIM || !m->weights || !m->biases_q8 || !m->gains_q16) {
        return false;
    }

    if (!prepare_window_base(ww)) {
        ww->last_score = WAKE_DP_NEG_INF;
        ww->consec_hits = 0u;
        return false;
    }
    ww->total_evals++;

    int32_t *dp_prev = ww->scratch.dp.dp_prev;
    int32_t *dp_curr = ww->scratch.dp.dp_curr;
    int32_t *e_psum = ww->scratch.dp.e_psum;
    const uint32_t S = m->num_states;
    const uint32_t d_min = m->d_min;
    const uint32_t d_max = m->d_max;
    const int32_t cap_pos = (int32_t)m->cap_pos_q8;
    const int32_t cap_neg = (int32_t)m->cap_neg_q8;

    for (uint32_t t = 0u; t <= WAKE_WIN_FRAMES; ++t) {
        dp_prev[t] = WAKE_DP_NEG_INF;
    }

    for (uint32_t s = 0u; s < S; ++s) {
        const int8_t *w_row = m->weights + s * WAKE_FEAT_DIM;
        const int64_t gain = (int64_t)m->gains_q16[s];
        const int32_t bias = m->biases_q8[s];

        e_psum[0] = 0;
        for (uint32_t t = 0u; t < WAKE_WIN_FRAMES; ++t) {
            int32_t dot = 0;
            uint32_t idx = 0u;
            for (uint32_t sp = 0u; sp < WAKE_SPLICE_FRAMES; ++sp) {
                int32_t tf = (int32_t)t + (int32_t)s_splice_offsets[sp];
                if (tf < 0) tf = 0;
                else if (tf >= (int32_t)WAKE_WIN_FRAMES) tf = (int32_t)WAKE_WIN_FRAMES - 1;
                const int16_t *bf = ww->base_feat[tf];
                for (uint32_t d = 0u; d < WAKE_BASE_DIM; ++d) {
                    dot += (int32_t)bf[d] * (int32_t)w_row[idx++];
                }
            }
            int32_t e_q8 = (int32_t)(((int64_t)dot * gain) / 65536LL) + bias;
            e_q8 = clamp_i32(e_q8, -16384, 16384);
            e_psum[t + 1u] = e_psum[t] + e_q8;
        }

        for (uint32_t t = 0u; t <= WAKE_WIN_FRAMES; ++t) {
            dp_curr[t] = WAKE_DP_NEG_INF;
        }

        uint32_t t_start = (s + 1u) * d_min;
        for (uint32_t t = t_start; t <= WAKE_WIN_FRAMES; ++t) {
            uint32_t d_hi = (s == 0u) ? t : (t - s * d_min);
            if (d_hi > d_max) d_hi = d_max;
            int32_t best_t = WAKE_DP_NEG_INF;
            for (uint32_t d = d_min; d <= d_hi; ++d) {
                int32_t prev = (s == 0u) ? 0 : dp_prev[t - d];
                if (s > 0u && prev <= (WAKE_DP_NEG_INF / 2)) {
                    continue;
                }
                int32_t seg_sum = e_psum[t] - e_psum[t - d];
                int32_t seg_mean = (int32_t)(((int64_t)seg_sum * (int64_t)s_inv_d_q12[d]) / 4096LL);
                seg_mean = clamp_i32(seg_mean, cap_neg, cap_pos);
                int32_t cand = prev + seg_mean;
                if (cand > best_t) best_t = cand;
            }
            dp_curr[t] = best_t;
        }

        memcpy(dp_prev, dp_curr, (WAKE_WIN_FRAMES + 1u) * sizeof(int32_t));
    }

    uint32_t st_end = S * d_min;
    if (st_end < (WAKE_WIN_FRAMES - WAKE_END_SLACK)) {
        st_end = WAKE_WIN_FRAMES - WAKE_END_SLACK;
    }
    int32_t best = WAKE_DP_NEG_INF;
    for (uint32_t t = st_end; t <= WAKE_WIN_FRAMES; ++t) {
        if (dp_prev[t] > best) best = dp_prev[t];
    }

    ww->last_score = best;
    if (best >= m->threshold_q8) {
        if (ww->consec_hits < 255u) ww->consec_hits++;
        uint8_t req = (m->min_consec_hits == 0u) ? 1u : m->min_consec_hits;
        if (ww->consec_hits >= req) {
            ww->consec_hits = 0u;
            ww->cooldown_hops = WAKE_COOLDOWN_HOPS;
            return true;
        }
    } else {
        ww->consec_hits = 0u;
    }
    return false;
}

bool wake_word_extract_window(wake_word_t *ww, int16_t *out_base_q6, uint32_t max_elems) {
    const uint32_t total = WAKE_WIN_FRAMES * WAKE_BASE_DIM;
    if (!ww || !out_base_q6 || max_elems < total) return false;
    if (!prepare_window_base(ww)) return false;
    memcpy(out_base_q6, ww->base_feat, total * sizeof(int16_t));
    return true;
}

static bool push_sample_8k(wake_word_t *ww, int16_t raw, bool speaker_active) {
    // 1-pole DC blocker: y = x - prev_x + (prev_y * 251) / 256.
    int32_t x = (int32_t)raw;
    int32_t y = x - ww->dc_prev_x + (int32_t)(((int64_t)ww->dc_prev_y * 251LL) / 256LL);
    ww->dc_prev_x = x;
    ww->dc_prev_y = y;
    y = clamp_i32(y, -32768, 32767);

    ww->pcm_ring[ww->pcm_pos] = (int16_t)y;
    ww->pcm_pos = (uint16_t)((ww->pcm_pos + 1u) & (WAKE_FFT_SIZE - 1u));
    ww->hop_fill++;

    if (ww->hop_fill < WAKE_HOP_SAMPLES) {
        return false;
    }
    ww->hop_fill = 0u;
    ww->total_hops++;

    compute_hop_cepstrum(ww);

    if (speaker_active) {
        ww->blank_hops = WAKE_BLANK_HOPS;
        ww->consec_hits = 0u;
        return false;
    }
    if (ww->blank_hops > 0u) {
        ww->blank_hops--;
        ww->consec_hits = 0u;
        return false;
    }
    if (ww->cooldown_hops > 0u) {
        ww->cooldown_hops--;
        ww->consec_hits = 0u;
        return false;
    }

    ww->hops_since_eval++;
    if (ww->hops_since_eval < WAKE_EVAL_EVERY_HOPS) {
        return false;
    }
    ww->hops_since_eval = 0u;

    if (!ww->model) {
        return false;
    }
    return score_current_window(ww);
}

void wake_word_init(wake_word_t *ww, const wake_word_model_t *model) {
    if (!ww) return;
    memset(ww, 0, sizeof(*ww));
    ww->model = model;
    ww->last_score = WAKE_DP_NEG_INF;
}

void wake_word_bind(wake_word_t *ww, const wake_word_model_t *model) {
    if (!ww) return;
    ww->model = model;
    ww->consec_hits = 0u;
    ww->cooldown_hops = 0u;
    ww->last_score = WAKE_DP_NEG_INF;
}

void wake_word_reset(wake_word_t *ww) {
    if (!ww) return;
    const wake_word_model_t *m = ww->model;
    memset(ww, 0, sizeof(*ww));
    ww->model = m;
    ww->last_score = WAKE_DP_NEG_INF;
}

bool wake_word_feed_8k(wake_word_t *ww, const int16_t *pcm,
                       uint32_t count, bool speaker_active) {
    if (!ww || !pcm || count == 0u) return false;
    bool triggered = false;
    for (uint32_t i = 0u; i < count; ++i) {
        if (push_sample_8k(ww, pcm[i], speaker_active)) {
            triggered = true;
        }
    }
    return triggered;
}

bool wake_word_feed_24k(wake_word_t *ww, const int16_t *pcm,
                        uint32_t count, bool speaker_active) {
    if (!ww || !pcm || count == 0u) return false;
    bool triggered = false;
    for (uint32_t i = 0u; i < count; ++i) {
        ww->dec_acc += (int32_t)pcm[i];
        ww->dec_cnt++;
        if (ww->dec_cnt == 3u) {
            int16_t s8 = (int16_t)(ww->dec_acc / 3);
            ww->dec_acc = 0;
            ww->dec_cnt = 0u;
            if (push_sample_8k(ww, s8, speaker_active)) {
                triggered = true;
            }
        }
    }
    return triggered;
}

int32_t wake_word_last_score(const wake_word_t *ww) {
    return ww ? ww->last_score : WAKE_DP_NEG_INF;
}

uint32_t wake_word_total_hops(const wake_word_t *ww) {
    return ww ? ww->total_hops : 0u;
}

uint32_t wake_word_total_evals(const wake_word_t *ww) {
    return ww ? ww->total_evals : 0u;
}
