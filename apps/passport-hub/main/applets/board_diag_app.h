#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hub_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool pulse_active;
    uint32_t pulse_start_ms;
    uint32_t pulse_count;
    bool mic_hit_active;
    uint32_t mic_hit_ms;
} board_diag_ctx_t;

extern const physlab_applet_t g_applet_board_diag;

#ifdef __cplusplus
}
#endif
