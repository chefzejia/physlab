#include "hw_i2c_batt.h"
#include "board_pins.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "hw_i2c";

#define CW_REG_VERSION  0x00
#define CW_REG_VCELL_H  0x02
#define CW_REG_SOC_H    0x04
#define CW_REG_CONFIG   0x08
#define CW_CFG_ACTIVE   0x00
#define CW_CFG_RESTART  0x30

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

    uint8_t cfg = 0;
    if (cw_read(CW_REG_CONFIG, &cfg, 1) == ESP_OK && cfg != CW_CFG_ACTIVE) {
        (void)cw_write(CW_REG_CONFIG, CW_CFG_RESTART);
        vTaskDelay(pdMS_TO_TICKS(20));
        (void)cw_write(CW_REG_CONFIG, CW_CFG_ACTIVE);
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    ESP_LOGI(TAG, "CW2017 ready (ver=0x%02X)", ver);
    return ESP_OK;
}

int hw_battery_read_mv(void) {
    if (!s_cw_dev) return -1;
    uint8_t vbuf[2] = {0};
    if (cw_read(CW_REG_VCELL_H, vbuf, 2) != ESP_OK) return -1;
    uint32_t raw = (((uint32_t)vbuf[0] << 8) | vbuf[1]) & 0x3FFFu;
    int mv = (int)((raw * 3125u) / 10000u);
    return (mv >= 2500) ? mv : -1;
}

int hw_battery_read_soc(void) {
    if (!s_cw_dev) return -1;
    if (hw_battery_read_mv() < 2500) return -1;
    uint8_t soc[2] = {0};
    if (cw_read(CW_REG_SOC_H, soc, 2) != ESP_OK) return -1;
    return (soc[0] <= 100u) ? (int)soc[0] : -1;
}
