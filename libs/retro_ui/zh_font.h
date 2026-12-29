// Font types and lookup API for retro_ui (implemented in zh_font_core.c).
// Apps bind their own sorted 16x16 1-bit MSB-first zh_glyph_t table (32 bytes/glyph) via zh_font_bind().
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZH_FONT_SIZE     16u
#define ZH_FONT_BYTES    32u
#define ASCII_FONT_W     8u
#define ASCII_FONT_H     12u

typedef struct {
    uint32_t codepoint;
    uint8_t bitmap[ZH_FONT_BYTES];
} zh_glyph_t;

void zh_font_bind(const zh_glyph_t *glyphs, uint32_t count);
const uint8_t *zh_font_find(uint32_t codepoint);
const uint8_t *ascii_font_find(char ch);
uint32_t zh_utf8_next(const char **p);

#ifdef __cplusplus
}
#endif
