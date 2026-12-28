#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "synth_audio.h"

esp_err_t hw_audio_init(uint8_t initial_volume_pct);
// Non-blocking: safe to call from main UI loop.
void hw_audio_trigger(sfx_id_t id, float speed_0_to_1);
void hw_audio_set_volume(uint8_t volume_pct);
