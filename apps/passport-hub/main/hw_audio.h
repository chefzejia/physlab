#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "mic_trigger.h"
#include "synth_audio.h"

esp_err_t hw_audio_init(uint8_t initial_volume_pct, QueueHandle_t btn_event_q);
// Non-blocking: safe to call from main UI loop.
void hw_audio_trigger(sfx_id_t id, float speed_0_to_1);
void hw_audio_set_volume(uint8_t volume_pct);
void hw_audio_set_mic_mode(mic_trig_mode_t mode);
void hw_audio_set_voice_paused(bool paused);
// Returns false if microphone capture is unavailable.
bool hw_audio_get_mic_status(mic_status_t *out);
