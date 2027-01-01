// Host CLI: stream an 8 kHz 16-bit mono WAV through wake_word.c and dump active-VAD
// [72 * 13] Q6 Window-CMVN base feature windows (WWF2, zero training-serving skew).
// Usage: ww_extract <in.wav> <out.wwf> [hop_stride=4]
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wake_word.h"

#define WWF2_ELEMS (WAKE_WIN_FRAMES * WAKE_BASE_DIM)

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int16_t *read_wav_8k_mono(const char *path, uint32_t *out_samples) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "Cannot open WAV: %s\n", path);
        return NULL;
    }
    uint8_t hdr[12];
    if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fprintf(stderr, "Invalid RIFF/WAVE header: %s\n", path);
        fclose(f);
        return NULL;
    }
    uint16_t audio_fmt = 0, channels = 0, bits = 0;
    uint32_t sample_rate = 0;
    int16_t *pcm = NULL;
    uint32_t nsamples = 0;

    uint8_t chdr[8];
    while (fread(chdr, 1, 8, f) == 8) {
        uint32_t csize = read_u32_le(chdr + 4);
        if (memcmp(chdr, "fmt ", 4) == 0) {
            uint8_t fbuf[16];
            if (csize < 16 || fread(fbuf, 1, 16, f) != 16) break;
            audio_fmt = read_u16_le(fbuf);
            channels = read_u16_le(fbuf + 2);
            sample_rate = read_u32_le(fbuf + 4);
            bits = read_u16_le(fbuf + 14);
            if (csize > 16) fseek(f, (long)(csize - 16), SEEK_CUR);
        } else if (memcmp(chdr, "data", 4) == 0) {
            if (audio_fmt != 1 || channels != 1 || bits != 16 || sample_rate != WAKE_SAMPLE_RATE) {
                fprintf(stderr, "Expected 8kHz 16-bit mono PCM in %s (got fmt=%u ch=%u sr=%u bits=%u)\n",
                        path, audio_fmt, channels, sample_rate, bits);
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
    if (!pcm) {
        fprintf(stderr, "No data chunk in %s\n", path);
        return NULL;
    }
    *out_samples = nsamples;
    return pcm;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <in.wav> <out.wwf> [hop_stride=4]\n", argv[0]);
        return 2;
    }
    uint32_t hop_stride = (argc >= 4) ? (uint32_t)atoi(argv[3]) : WAKE_EVAL_EVERY_HOPS;
    if (hop_stride == 0u) hop_stride = 1u;

    uint32_t nsamples = 0;
    int16_t *pcm = read_wav_8k_mono(argv[1], &nsamples);
    if (!pcm) return 1;

    FILE *out = fopen(argv[2], "wb");
    if (!out) {
        perror("fopen out");
        free(pcm);
        return 1;
    }
    uint32_t magic = 0x32465757u; // "WWF2"
    uint32_t win_frames = WAKE_WIN_FRAMES;
    uint32_t base_dim = WAKE_BASE_DIM;
    fwrite(&magic, sizeof(uint32_t), 1, out);
    fwrite(&win_frames, sizeof(uint32_t), 1, out);
    fwrite(&base_dim, sizeof(uint32_t), 1, out);

    wake_word_t ww;
    wake_word_init(&ww, NULL);

    int16_t base_buf[WWF2_ELEMS];
    uint32_t dumped = 0;
    uint32_t pos = 0;
    uint32_t hops_since = 0;

    while (pos + WAKE_HOP_SAMPLES <= nsamples) {
        (void)wake_word_feed_8k(&ww, pcm + pos, WAKE_HOP_SAMPLES, false);
        pos += WAKE_HOP_SAMPLES;
        hops_since++;
        if (hops_since >= hop_stride) {
            hops_since = 0;
            if (wake_word_extract_window(&ww, base_buf, WWF2_ELEMS)) {
                uint32_t hop_idx = wake_word_total_hops(&ww);
                fwrite(&hop_idx, sizeof(uint32_t), 1, out);
                fwrite(base_buf, sizeof(int16_t), WWF2_ELEMS, out);
                dumped++;
            }
        }
    }

    fclose(out);
    free(pcm);
    (void)dumped;
    return 0;
}
