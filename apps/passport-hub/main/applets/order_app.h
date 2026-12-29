// Pure C Cartridge #2: "抽顺位" — live slot board single-step draw (2-12 players).
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "hub_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ORDER_MIN_PLAYERS     2u
#define ORDER_MAX_PLAYERS     12u
#define ORDER_DEFAULT_PLAYERS 5u

#define ORDER_FLIP_MS         280u
#define ORDER_START_GUARD_MS  350u // Guard right after entering READY from SETUP/DONE
#define ORDER_STEP_GUARD_MS   600u // Anti-double-tap / handover cooldown after reveal & finish

typedef enum {
    ORDER_STATE_SETUP    = 0,
    ORDER_STATE_READY    = 1,
    ORDER_STATE_FLIPPING = 2,
    ORDER_STATE_REVEALED = 3,
    ORDER_STATE_DONE     = 4
} order_state_t;

typedef struct {
    order_state_t state;
    uint8_t player_count;
    uint8_t deck[ORDER_MAX_PLAYERS];
    uint8_t drawn_count; // 0..player_count; deck[0..drawn_count-1] are revealed live
    uint32_t state_enter_ms;
    float flip_progress;
} order_app_ctx_t;

// Unbiased online Fisher-Yates draw step for slot idx in [0, n).
void order_deck_init(uint8_t *deck, uint8_t n);
void order_deck_draw_at(uint8_t *deck, uint8_t n, uint8_t idx, hub_rng_t *rng, uint64_t entropy);

extern const physlab_applet_t g_applet_order;

#ifdef __cplusplus
}
#endif
