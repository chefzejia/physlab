// Offline black-box streaming Eval for pure-C99 zero-NN wake_word V3 engine.
// Usage: eval_wakeword <dataset_dir>
#include <dirent.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wake_word.h"

extern const wake_word_model_t g_kw_kaishiyaohao_model;

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int16_t *read_wav_8k_mono(const char *path, uint32_t *out_samples) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t hdr[12];
    if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(f);
        return NULL;
    }
    uint16_t fmt = 0, ch = 0, bits = 0;
    uint32_t sr = 0, nsamples = 0;
    int16_t *pcm = NULL;
    uint8_t chdr[8];
    while (fread(chdr, 1, 8, f) == 8) {
        uint32_t csize = read_u32_le(chdr + 4);
        if (memcmp(chdr, "fmt ", 4) == 0) {
            uint8_t fbuf[16];
            if (csize < 16 || fread(fbuf, 1, 16, f) != 16) break;
            fmt = read_u16_le(fbuf);
            ch = read_u16_le(fbuf + 2);
            sr = read_u32_le(fbuf + 4);
            bits = read_u16_le(fbuf + 14);
            if (csize > 16) fseek(f, (long)(csize - 16), SEEK_CUR);
        } else if (memcmp(chdr, "data", 4) == 0) {
            if (fmt != 1 || ch != 1 || bits != 16 || sr != WAKE_SAMPLE_RATE) {
                fclose(f);
                return NULL;
            }
            nsamples = csize / 2u;
            pcm = (int16_t *)malloc((size_t)nsamples * sizeof(int16_t));
            if (!pcm) { fclose(f); return NULL; }
            if (fread(pcm, sizeof(int16_t), nsamples, f) != nsamples) {
                free(pcm);
                fclose(f);
                return NULL;
            }
            break;
        } else {
            fseek(f, (long)(csize + (csize & 1u)), SEEK_CUR);
        }
    }
    fclose(f);
    *out_samples = nsamples;
    return pcm;
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static char **list_wavs(const char *dir_path, uint32_t *out_count) {
    DIR *d = opendir(dir_path);
    if (!d) { *out_count = 0; return NULL; }
    uint32_t cap = 64, n = 0;
    char **list = (char **)malloc(cap * sizeof(char *));
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        size_t len = strlen(ent->d_name);
        if (len > 4 && strcmp(ent->d_name + len - 4, ".wav") == 0) {
            if (n == cap) {
                cap *= 2;
                list = (char **)realloc(list, cap * sizeof(char *));
            }
            list[n++] = strdup(ent->d_name);
        }
    }
    closedir(d);
    if (n > 1) qsort(list, n, sizeof(char *), cmp_str);
    *out_count = n;
    return list;
}

static char **load_lines(const char *path, uint32_t *out_count) {
    FILE *f = fopen(path, "r");
    if (!f) { *out_count = 0; return NULL; }
    uint32_t cap = 64, n = 0;
    char **lines = (char **)malloc(cap * sizeof(char *));
    char buf[256];
    while (fgets(buf, sizeof(buf), f)) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) buf[--len] = '\0';
        if (len == 0) continue;
        if (n == cap) {
            cap *= 2;
            lines = (char **)realloc(lines, cap * sizeof(char *));
        }
        lines[n++] = strdup(buf);
    }
    fclose(f);
    *out_count = n;
    return lines;
}

static uint32_t s_rng = 0x12345678u;
static float rand_gauss(void) {
    float s = 0.0f;
    for (int i = 0; i < 6; ++i) {
        s_rng = s_rng * 1664525u + 1013904223u;
        s += (float)(s_rng >> 8) / 16777216.0f;
    }
    return (s - 3.0f) * 1.4142135f;
}

static int16_t *build_padded(const int16_t *src, uint32_t n, uint32_t lead, uint32_t trail,
                             bool add_noise_eq, float snr_db, float gain, uint32_t *out_len) {
    uint32_t total = lead + n + trail;
    int16_t *buf = (int16_t *)calloc(total, sizeof(int16_t));
    if (!buf) return NULL;
    double e = 0.0;
    for (uint32_t i = 0; i < n; ++i) e += (double)src[i] * src[i];
    float rms = (float)sqrt(e / (double)(n ? n : 1u)) + 1.0f;
    float n_rms = add_noise_eq ? (rms / powf(10.0f, snr_db / 20.0f)) : 0.0f;
    float prev_x = 0.0f, pink = 0.0f;
    for (uint32_t i = 0; i < total; ++i) {
        float s = (i >= lead && i < lead + n) ? (float)src[i - lead] : 0.0f;
        if (add_noise_eq) {
            // High-shelf MEMS mic tilt + pink ambient noise at SNR=12dB
            float tilted = s - 0.35f * prev_x;
            prev_x = s;
            pink = 0.85f * pink + 0.52f * rand_gauss();
            s = (tilted + pink * n_rms) * gain;
        } else {
            s = s * gain;
        }
        if (s > 32767.0f) s = 32767.0f;
        if (s < -32768.0f) s = -32768.0f;
        buf[i] = (int16_t)s;
    }
    *out_len = total;
    return buf;
}

static int16_t *build_in_chat(const int16_t *chat, uint32_t chat_n, const int16_t *word, uint32_t word_n,
                              uint32_t *out_len) {
    uint32_t pre_n = (chat_n >= 16000u) ? 16000u : chat_n;   // 2.0 s prefix
    uint32_t suf_n = (chat_n >= 8000u) ? 8000u : chat_n;     // 1.0 s suffix
    uint32_t gap_n = 800u;                                   // 0.1 s gap
    uint32_t total = pre_n + gap_n + word_n + gap_n + suf_n;
    int16_t *buf = (int16_t *)calloc(total, sizeof(int16_t));
    if (!buf) return NULL;
    for (uint32_t i = 0; i < pre_n; ++i) {
        buf[i] = (int16_t)((int32_t)chat[i] * 7 / 10);
    }
    for (uint32_t i = 0; i < word_n; ++i) {
        buf[pre_n + gap_n + i] = (int16_t)((int32_t)word[i] * 85 / 100);
    }
    uint32_t suf_src = chat_n - suf_n;
    for (uint32_t i = 0; i < suf_n; ++i) {
        buf[pre_n + gap_n + word_n + gap_n + i] = (int16_t)((int32_t)chat[suf_src + i] * 7 / 10);
    }
    *out_len = total;
    return buf;
}

static bool run_clip(const wake_word_model_t *m, const int16_t *pcm, uint32_t n,
                     bool speaker_active, int32_t *out_peak, int32_t *out_trig_ms) {
    wake_word_t ww;
    wake_word_init(&ww, m);
    bool trig = false;
    int32_t peak = WAKE_DP_NEG_INF;
    int32_t trig_ms = -1;
    uint32_t pos = 0;
    while (pos < n) {
        uint32_t step = (n - pos < WAKE_HOP_SAMPLES) ? (n - pos) : WAKE_HOP_SAMPLES;
        uint32_t prev_evals = wake_word_total_evals(&ww);
        bool t = wake_word_feed_8k(&ww, pcm + pos, step, speaker_active);
        if (wake_word_total_evals(&ww) > prev_evals && wake_word_last_score(&ww) > peak) {
            peak = wake_word_last_score(&ww);
        }
        if (t && !trig) {
            trig = true;
            trig_ms = (int32_t)(((uint64_t)(pos + step) * 1000u) / WAKE_SAMPLE_RATE);
        }
        pos += step;
    }
    if (out_peak) *out_peak = peak;
    if (out_trig_ms) *out_trig_ms = trig_ms;
    return trig;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <dataset_dir>\n", argv[0]);
        return 2;
    }
    const char *root = argv[1];
    const wake_word_model_t *m = &g_kw_kaishiyaohao_model;
    uint32_t model_flash = (uint32_t)m->num_states * (uint32_t)m->feat_dim +
                           (uint32_t)m->num_states * 8u + (uint32_t)sizeof(*m);

    printf("=== physlab Pure-C99 Zero-NN Wake-Word V3 Black-Box Eval ===\n");
    printf("Model: S=%u, d=[%u..%u], feat_dim=%u, threshold_q8=%d (%.2f), consec=%u\n",
           m->num_states, m->d_min, m->d_max, m->feat_dim,
           (int)m->threshold_q8, (double)m->threshold_q8 / 256.0, m->min_consec_hits);
    printf("Budget: sizeof(wake_word_t)=%zu B (<=8192), model_flash=%u B (<=12288)\n\n",
           sizeof(wake_word_t), model_flash);

    char dir_buf[512], path_buf[768], chat_dir[512];
    uint32_t n_pos = 0, n_chat = 0;
    snprintf(dir_buf, sizeof(dir_buf), "%s/pos_test", root);
    snprintf(chat_dir, sizeof(chat_dir), "%s/chat_test", root);
    char **pos_files = list_wavs(dir_buf, &n_pos);
    char **chat_files = list_wavs(chat_dir, &n_chat);

    uint32_t tp_clean = 0, tp_noisy = 0, tp_inchat = 0, n_inchat = 0;
    double lat_sum = 0.0;
    int32_t lat_max = 0;
    uint32_t lead = 4800u, trail = 6400u; // 0.6s lead, 0.8s trail

    for (uint32_t i = 0; i < n_pos; ++i) {
        snprintf(path_buf, sizeof(path_buf), "%s/%s", dir_buf, pos_files[i]);
        uint32_t ns = 0;
        int16_t *raw = read_wav_8k_mono(path_buf, &ns);
        if (!raw) continue;
        uint32_t plen = 0;
        int16_t *clean = build_padded(raw, ns, lead, trail, false, 0.0f, 0.8f, &plen);
        int32_t peak = 0, trig_ms = -1;
        bool ok = run_clip(m, clean, plen, false, &peak, &trig_ms);
        uint32_t speech_end = ns;
        while (speech_end > 0u && abs((int)raw[speech_end - 1u]) <= 300) {
            speech_end--;
        }
        int32_t word_end_ms = (int32_t)(((uint64_t)(lead + speech_end) * 1000u) / WAKE_SAMPLE_RATE);
        if (ok) {
            tp_clean++;
            int32_t lat = trig_ms - word_end_ms;
            lat_sum += (double)lat;
            if (lat > lat_max) lat_max = lat;
        } else {
            printf("  [MISS clean] %s (peak=%d < thr=%d)\n", pos_files[i], (int)peak, (int)m->threshold_q8);
        }
        free(clean);

        s_rng = 0xCAFE0000u + i * 97u;
        int16_t *noisy = build_padded(raw, ns, lead, trail, true, 12.0f, 0.5f, &plen);
        int32_t npeak = 0;
        if (run_clip(m, noisy, plen, false, &npeak, NULL)) {
            tp_noisy++;
        } else {
            printf("  [MISS noisy] %s (peak=%d < thr=%d)\n", pos_files[i], (int)npeak, (int)m->threshold_q8);
        }
        free(noisy);

        if (n_chat > 0) {
            snprintf(path_buf, sizeof(path_buf), "%s/%s", chat_dir, chat_files[i % n_chat]);
            uint32_t cn = 0;
            int16_t *chat = read_wav_8k_mono(path_buf, &cn);
            if (chat) {
                n_inchat++;
                uint32_t elen = 0;
                int16_t *emb = build_in_chat(chat, cn, raw, ns, &elen);
                int32_t epeak = 0;
                if (emb && run_clip(m, emb, elen, false, &epeak, NULL)) {
                    tp_inchat++;
                } else {
                    printf("  [MISS inchat] %s (peak=%d < thr=%d)\n", pos_files[i], (int)epeak, (int)m->threshold_q8);
                }
                free(emb);
                free(chat);
            }
        }
        free(raw);
    }

    // 24 kHz decimation, echo blanking & NULL model binding sanity
    bool feed24_pos = false, feed24_neg = true, blank_ok = false, bind_null_ok = false;
    if (n_pos > 0) {
        snprintf(path_buf, sizeof(path_buf), "%s/%s", dir_buf, pos_files[0]);
        uint32_t ns = 0;
        int16_t *raw = read_wav_8k_mono(path_buf, &ns);
        if (raw) {
            uint32_t plen = 0;
            int16_t *clean = build_padded(raw, ns, lead, trail, false, 0.0f, 0.8f, &plen);
            blank_ok = !run_clip(m, clean, plen, true, NULL, NULL);

            wake_word_t wwn;
            wake_word_init(&wwn, m);
            wake_word_bind(&wwn, NULL);
            bind_null_ok = !wake_word_feed_8k(&wwn, clean, plen, false);

            uint32_t n24 = plen * 3u;
            int16_t *p24 = (int16_t *)malloc((size_t)n24 * sizeof(int16_t));
            for (uint32_t j = 0; j < plen; ++j) {
                int32_t a = clean[j];
                int32_t b = (j + 1u < plen) ? clean[j + 1u] : a;
                p24[j * 3u] = (int16_t)a;
                p24[j * 3u + 1u] = (int16_t)((2 * a + b) / 3);
                p24[j * 3u + 2u] = (int16_t)((a + 2 * b) / 3);
            }
            wake_word_t ww24;
            wake_word_init(&ww24, m);
            feed24_pos = wake_word_feed_24k(&ww24, p24, n24, false);
            int16_t sil24[24000] = {0};
            wake_word_init(&ww24, m);
            feed24_neg = !wake_word_feed_24k(&ww24, sil24, 24000, false);
            free(p24);
            free(clean);
            free(raw);
        }
    }

    printf("\n[1] Unseen Clean Positives : %u/%u (Recall=%.1f%%) | avg_rel_end=%.0fms max=%.0fms\n",
           tp_clean, n_pos, 100.0 * tp_clean / (n_pos ? n_pos : 1u),
           tp_clean ? lat_sum / tp_clean : 0.0, (double)lat_max);
    printf("[2] Unseen Noisy+EQ (12dB) : %u/%u (Recall=%.1f%%)\n",
           tp_noisy, n_pos, 100.0 * tp_noisy / (n_pos ? n_pos : 1u));
    printf("[+] Unseen In-Chat Pos     : %u/%u (Recall=%.1f%%)\n",
           tp_inchat, n_inchat, 100.0 * tp_inchat / (n_inchat ? n_inchat : 1u));
    printf("[+] 24kHz & Echo Blanking  : feed24_pos=%s feed24_sil_ok=%s speaker_blank_ok=%s bind_null_ok=%s\n",
           feed24_pos ? "PASS" : "FAIL", feed24_neg ? "PASS" : "FAIL",
           blank_ok ? "PASS" : "FAIL", bind_null_ok ? "PASS" : "FAIL");

    // 3. Unseen hard confusable negatives
    snprintf(path_buf, sizeof(path_buf), "%s/confusables.txt", root);
    uint32_t n_lbl = 0;
    char **lbls = load_lines(path_buf, &n_lbl);

    snprintf(dir_buf, sizeof(dir_buf), "%s/neg_test", root);
    uint32_t n_neg = 0;
    char **neg_files = list_wavs(dir_buf, &n_neg);
    uint32_t fp_neg = 0;
    for (uint32_t i = 0; i < n_neg; ++i) {
        snprintf(path_buf, sizeof(path_buf), "%s/%s", dir_buf, neg_files[i]);
        uint32_t ns = 0;
        int16_t *raw = read_wav_8k_mono(path_buf, &ns);
        if (!raw) continue;
        uint32_t plen = 0;
        int16_t *clean = build_padded(raw, ns, lead, trail, false, 0.0f, 0.8f, &plen);
        int32_t peak = 0;
        if (run_clip(m, clean, plen, false, &peak, NULL)) {
            fp_neg++;
            unsigned cid = 0;
            const char *phrase = "?";
            if (sscanf(neg_files[i], "c%u_", &cid) == 1 && cid < n_lbl) phrase = lbls[cid];
            printf("  [FP confusable] %s (\"%s\", peak=%d >= thr=%d)\n",
                   neg_files[i], phrase, (int)peak, (int)m->threshold_q8);
        }
        free(clean);
        free(raw);
    }
    printf("[3] Unseen Hard Confusable : %u/%u rejected (Reject=%.1f%%, FP=%u)\n",
           n_neg - fp_neg, n_neg, 100.0 * (n_neg - fp_neg) / (n_neg ? n_neg : 1u), fp_neg);

    // 4. Long continuous background stream (10+ min, unseen speakers + knocks + tones + pink noise)
    snprintf(path_buf, sizeof(path_buf), "%s/test_stream_10min.wav", root);
    uint32_t st_len = 0;
    int16_t *st_pcm = read_wav_8k_mono(path_buf, &st_len);
    uint32_t st_fp = 0;
    double st_sec = 0.0, elapsed = 0.0, fah = 0.0;
    int32_t st_peak = WAKE_DP_NEG_INF;
    if (st_pcm) {
        st_sec = (double)st_len / WAKE_SAMPLE_RATE;
        wake_word_t ww;
        wake_word_init(&ww, m);
        double t0 = now_sec();
        uint32_t pos = 0;
        while (pos < st_len) {
            uint32_t step = (st_len - pos < WAKE_HOP_SAMPLES) ? (st_len - pos) : WAKE_HOP_SAMPLES;
            if (wake_word_feed_8k(&ww, st_pcm + pos, step, false)) {
                st_fp++;
                double ts = (double)(pos + step) / WAKE_SAMPLE_RATE;
                printf("  [FP stream] t=%.2fs (score=%d)\n", ts, (int)wake_word_last_score(&ww));
            }
            if (wake_word_total_evals(&ww) > 0 && wake_word_last_score(&ww) > st_peak) {
                st_peak = wake_word_last_score(&ww);
            }
            pos += step;
        }
        elapsed = now_sec() - t0;
        fah = (st_sec > 0.0) ? ((double)st_fp * 3600.0 / st_sec) : 0.0;
        printf("[4] Continuous Stream      : %.1fs (%.2f min) | FP=%u | FA/h=%.2f | max_score=%d (%.2f)\n",
               st_sec, st_sec / 60.0, st_fp, fah, (int)st_peak, (double)st_peak / 256.0);
        printf("    Host speed             : %.3f ms per audio second (evals=%u)\n",
               (elapsed * 1000.0) / st_sec, wake_word_total_evals(&ww));
        free(st_pcm);
    }

    for (uint32_t i = 0; i < n_pos; ++i) free(pos_files[i]);
    free(pos_files);
    for (uint32_t i = 0; i < n_chat; ++i) free(chat_files[i]);
    free(chat_files);
    for (uint32_t i = 0; i < n_neg; ++i) free(neg_files[i]);
    free(neg_files);
    for (uint32_t i = 0; i < n_lbl; ++i) free(lbls[i]);
    free(lbls);

    double clean_rec = 100.0 * tp_clean / (n_pos ? n_pos : 1u);
    bool budget_ok = (sizeof(wake_word_t) <= 8192u) && (model_flash <= 12288u);
    bool pass = budget_ok && feed24_pos && feed24_neg && blank_ok && bind_null_ok &&
                (clean_rec >= 75.0) && (fah <= 10.0);
    printf("\nVERDICT: %s (clean_rec=%.1f%% gate>=75%%, FA/h=%.2f gate<=10.0, budget=%s)\n",
           pass ? "PASS" : "FAIL", clean_rec, fah, budget_ok ? "OK" : "OVER");
    return pass ? 0 : 1;
}
