#pragma once

#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

esp_err_t hw_i2c_init(void);
i2c_master_bus_handle_t hw_i2c_bus(void);

esp_err_t hw_battery_init(void);
esp_err_t hw_battery_read(int *out_mv, int *out_soc);
