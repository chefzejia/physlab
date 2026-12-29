#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "phys_core.h"

esp_err_t hw_button_init(QueueHandle_t event_queue);
int hw_button_get_live_mv(void);
uint32_t hw_button_get_glitch_count(void);
