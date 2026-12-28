#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hub_types.h"

#ifdef __cplusplus
extern "C" {
#endif

void hub_ui_render_home_strip(uint8_t selected_idx, const hub_render_ctx_t *rctx,
                              int y0, int y1, uint16_t *dst, bool swap_bytes);

#ifdef __cplusplus
}
#endif
