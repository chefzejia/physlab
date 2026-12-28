#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef void (*hw_strip_render_fn)(const void *ctx, int y0, int y1,
                                   uint16_t *dst, bool swap_bytes);

esp_err_t hw_display_init(void);
void hw_display_backlight(uint8_t percent);
void hw_display_backlight_fade(uint8_t target_pct, uint32_t duration_ms);
esp_err_t hw_display_enter_sleep(void);
esp_err_t hw_display_wake_prepare(void);
esp_err_t hw_display_wake_finish(uint8_t target_pct);
esp_err_t hw_display_render_frame(hw_strip_render_fn render_fn, const void *ctx);
