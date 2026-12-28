#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hub_types.h"
#include "monopoly_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    spinner_t spinner;
    bool has_rolled;
    bool pre_spin_has_rolled;
    uint8_t pre_spin_value;
    bool has_locked_once;
    uint32_t last_lock_ms;
    uint32_t mode_osd_until_ms;
    bool mode_osd_active;
} monopoly_app_ctx_t;

extern const physlab_applet_t g_applet_monopoly;

#ifdef __cplusplus
}
#endif
