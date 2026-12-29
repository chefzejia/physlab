#include "hw_i2c_batt.h"
#include "board_pins.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "hw_i2c";

#define CW_REG_VERSION      0x00
#define CW_REG_VCELL_H      0x02
#define CW_REG_SOC_H        0x04
#define CW_REG_CONFIG       0x08
#define CW_REG_SOC_ALERT    0x0B
#define CW_REG_PROFILE      0x10

#define CW_CFG_ACTIVE       0x00
#define CW_CFG_RESTART      0x30
#define CW_CFG_SLEEP        0xF0
#define CW_UPDATE_FLAG      0x80
#define CW_PROFILE_SIZE     80u
#define CW_MV_MIN_PLAUSIBLE 2500
#define CW_MV_MAX_PLAUSIBLE 4500

// Wanli New Energy 500 mAh, profile2 / XIL40X / 2026-10-20.
// Source: FoloToy/ai-passport components/bsp/src/bsp_battery.c (MIT).
static const uint8_t s_battery_profile[] = {
    0x5A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0xAF, 0xCA, 0xCA, 0xC0, 0xB4, 0xA8, 0xCB, 0xAA,
    0x9F, 0xCF, 0xB5, 0x8A, 0x70, 0x56, 0x4B, 0x40,
    0x34, 0x2B, 0x22, 0x55, 0x41, 0xD2, 0x30, 0xD7,
    0xC9, 0xBE, 0xAE, 0xC8, 0xAE, 0x97, 0x9D, 0x98,
    0x94, 0x9F, 0xB6, 0x89, 0x73, 0x65, 0x57, 0x49,
    0x3D, 0x50, 0x74, 0x87, 0xA3, 0x9B, 0x5E, 0x38,
    0x00, 0x00, 0xAB, 0x02, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xB7,
};

_Static_assert(sizeof(s_battery_profile) == CW_PROFILE_SIZE,
               "CW2017 battery profile must contain exactly 80 bytes");

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_cw_dev;

esp_err_t hw_i2c_init(void) {
    if (s_bus) return ESP_OK;
    i2c_master_bus_config_t cfg = {
        .i2c_port = BOARD_I2C_PORT,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&cfg, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
        s_bus = NULL;
        return err;
    }
    ESP_LOGI(TAG, "I2C0 ready SDA=GPIO%d SCL=GPIO%d", BOARD_I2C_SDA, BOARD_I2C_SCL);
    return ESP_OK;
}

i2c_master_bus_handle_t hw_i2c_bus(void) {
    return s_bus;
}

static esp_err_t cw_read(uint8_t reg, uint8_t *buf, size_t n) {
    if (!s_cw_dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(s_cw_dev, &reg, 1, buf, n, 50);
}

static esp_err_t cw_write(uint8_t reg, uint8_t val) {
    if (!s_cw_dev) return ESP_ERR_INVALID_STATE;
    uint8_t pkt[2] = { reg, val };
    return i2c_master_transmit(s_cw_dev, pkt, 2, 50);
}

static int cw_enter_sleep(void) {
    if (cw_write(CW_REG_CONFIG, CW_CFG_RESTART) != ESP_OK) return -1;
    vTaskDelay(pdMS_TO_TICKS(20));
    if (cw_write(CW_REG_CONFIG, CW_CFG_SLEEP) != ESP_OK) return -1;
    vTaskDelay(pdMS_TO_TICKS(10));
    return 0;
}

static int cw_enter_active(void) {
    if (cw_write(CW_REG_CONFIG, CW_CFG_RESTART) != ESP_OK) return -1;
    vTaskDelay(pdMS_TO_TICKS(20));
    if (cw_write(CW_REG_CONFIG, CW_CFG_ACTIVE) != ESP_OK) return -1;
    vTaskDelay(pdMS_TO_TICKS(10));
    return 0;
}

static int cw_profile_matches(bool *matches) {
    uint8_t val = 0;
    *matches = false;

    if (cw_read(CW_REG_SOC_ALERT, &val, 1) != ESP_OK) return -1;
    if ((val & CW_UPDATE_FLAG) == 0u) return 0;

    for (size_t i = 0; i < CW_PROFILE_SIZE; ++i) {
        if (cw_read((uint8_t)(CW_REG_PROFILE + i), &val, 1) != ESP_OK) return -1;
        if (val != s_battery_profile[i]) return 0;
    }

    *matches = true;
    return 0;
}

static int cw_update_profile(void) {
    uint8_t val = 0;
    if (cw_enter_sleep() != 0) return -1;

    for (size_t i = 0; i < CW_PROFILE_SIZE; ++i) {
        if (cw_write((uint8_t)(CW_REG_PROFILE + i), s_battery_profile[i]) != ESP_OK) {
            ESP_LOGE(TAG, "CW2017 profile write failed at index=%u", (unsigned)i);
            return -1;
        }
    }

    for (size_t i = 0; i < CW_PROFILE_SIZE; ++i) {
        if (cw_read((uint8_t)(CW_REG_PROFILE + i), &val, 1) != ESP_OK) return -1;
        if (val != s_battery_profile[i]) {
            ESP_LOGE(TAG, "CW2017 profile mismatch at index=%u exp=0x%02X act=0x%02X",
                     (unsigned)i, s_battery_profile[i], val);
            return -1;
        }
    }

    if (cw_read(CW_REG_SOC_ALERT, &val, 1) != ESP_OK) return -1;
    if (cw_write(CW_REG_SOC_ALERT, (uint8_t)(val | CW_UPDATE_FLAG)) != ESP_OK) return -1;
    return cw_enter_active();
}

static int cw_read_mv(void);

static int cw_wait_soc_ready(void) {
    for (int retry = 0; retry < 30; ++retry) {
        uint8_t soc = 0;
        vTaskDelay(pdMS_TO_TICKS(100));
        int mv = cw_read_mv();
        if (cw_read(CW_REG_SOC_H, &soc, 1) == ESP_OK && soc <= 100u &&
            mv >= CW_MV_MIN_PLAUSIBLE && (soc > 0u || mv < 3400)) {
            return 0;
        }
    }
    return -1;
}

esp_err_t hw_battery_init(void) {
    if (s_cw_dev) return ESP_OK;
    esp_err_t err = hw_i2c_init();
    if (err != ESP_OK) return err;

    if (i2c_master_probe(s_bus, BOARD_I2C_CW2017_ADDR, 50) != ESP_OK) {
        ESP_LOGW(TAG, "CW2017 not detected at 0x%02X", BOARD_I2C_CW2017_ADDR);
        return ESP_ERR_NOT_FOUND;
    }

    i2c_device_config_t dc = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = BOARD_I2C_CW2017_ADDR,
        .scl_speed_hz    = 100000,
    };
    err = i2c_master_bus_add_device(s_bus, &dc, &s_cw_dev);
    if (err != ESP_OK) return err;

    uint8_t ver = 0;
    if (cw_read(CW_REG_VERSION, &ver, 1) != ESP_OK) {
        i2c_master_bus_rm_device(s_cw_dev);
        s_cw_dev = NULL;
        return ESP_FAIL;
    }

    bool matches = false;
    if (cw_profile_matches(&matches) != 0) {
        ESP_LOGE(TAG, "CW2017 profile read failed");
        i2c_master_bus_rm_device(s_cw_dev);
        s_cw_dev = NULL;
        return ESP_FAIL;
    }

    if (!matches) {
        if (cw_update_profile() != 0) {
            ESP_LOGE(TAG, "CW2017 profile update failed");
            i2c_master_bus_rm_device(s_cw_dev);
            s_cw_dev = NULL;
            return ESP_FAIL;
        }
        if (cw_wait_soc_ready() != 0) {
            ESP_LOGW(TAG, "CW2017 SOC stabilization timed out (soft-degraded)");
        }
        ESP_LOGI(TAG, "CW2017 profile updated (Wanli 500mAh)");
    } else {
        uint8_t cfg = 0;
        if (cw_read(CW_REG_CONFIG, &cfg, 1) != ESP_OK) {
            i2c_master_bus_rm_device(s_cw_dev);
            s_cw_dev = NULL;
            return ESP_FAIL;
        }
        if (cfg != CW_CFG_ACTIVE) {
            if (cw_enter_active() != 0) {
                i2c_master_bus_rm_device(s_cw_dev);
                s_cw_dev = NULL;
                return ESP_FAIL;
            }
            if (cw_wait_soc_ready() != 0) {
                ESP_LOGW(TAG, "CW2017 SOC stabilization timed out (soft-degraded)");
            }
        }
        ESP_LOGI(TAG, "CW2017 ready (ver=0x%02X, profile=OK)", ver);
    }

    return ESP_OK;
}

static int cw_read_mv(void) {
    if (!s_cw_dev) return -1;
    uint8_t vbuf[2] = {0};
    if (cw_read(CW_REG_VCELL_H, vbuf, 2) != ESP_OK) return -1;
    uint32_t raw = (((uint32_t)vbuf[0] << 8) | vbuf[1]) & 0x3FFFu;
    int mv = (int)((raw * 3125u) / 10000u);
    return (mv >= CW_MV_MIN_PLAUSIBLE && mv <= CW_MV_MAX_PLAUSIBLE) ? mv : -1;
}

esp_err_t hw_battery_read(int *out_mv, int *out_soc) {
    if (out_mv) *out_mv = -1;
    if (out_soc) *out_soc = -1;
    if (!s_cw_dev) return ESP_ERR_INVALID_STATE;
    int mv = cw_read_mv();
    if (mv < 0) return ESP_ERR_INVALID_RESPONSE;
    uint8_t soc[2] = {0};
    if (cw_read(CW_REG_SOC_H, soc, 2) != ESP_OK) return ESP_FAIL;
    if (soc[0] > 100u) return ESP_ERR_INVALID_RESPONSE;
    uint32_t rounded = ((((uint32_t)soc[0] << 8) | soc[1]) + 128u) >> 8;
    int pct = (rounded > 100u) ? 100 : (int)rounded;
    if (out_mv) *out_mv = mv;
    if (out_soc) *out_soc = pct;
    return ESP_OK;
}
