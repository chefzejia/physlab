#include "hw_display.h"
#include "board_pins.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "hw_disp";

#define STRIP_LINES  32
#define STRIP_BYTES  (BOARD_LCD_W * STRIP_LINES * sizeof(uint16_t))

typedef struct {
    uint8_t cmd;
    uint8_t data[16];
    uint8_t len;
    uint16_t delay_ms;
} st_init_cmd_t;

// Exact ST7789P3 vendor initialization sequence from upstream FoloToy/ai-passport.
static const st_init_cmd_t s_st7789p3_cmds[] = {
    {0xB2, {0x05, 0x05, 0x00, 0x33, 0x33}, 5, 0},
    {0xB7, {0x35}, 1, 0},
    {0xBB, {0x21}, 1, 0},
    {0xC0, {0x2C}, 1, 0},
    {0xC2, {0x01}, 1, 0},
    {0xC3, {0x0B}, 1, 0},
    {0xC4, {0x20}, 1, 0},
    {0xC6, {0x0F}, 1, 0},
    {0xD0, {0xA7, 0xA1}, 2, 0},
    {0xD0, {0xA4, 0xA1}, 2, 0},
    {0xD6, {0xA1}, 1, 0},
    {0xE0, {0xD0, 0x04, 0x08, 0x0A, 0x09, 0x05, 0x2D, 0x43,
            0x49, 0x09, 0x16, 0x15, 0x26, 0x2B}, 14, 0},
    {0xE1, {0xD0, 0x03, 0x09, 0x0A, 0x0A, 0x06, 0x2E, 0x44,
            0x40, 0x3A, 0x15, 0x15, 0x26, 0x2A}, 14, 10},
};

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static uint16_t *s_strip[2];
static SemaphoreHandle_t s_trans_done;
static bool s_bl_ready;
static uint8_t s_bl_pct;
static int s_buf_idx;

static bool IRAM_ATTR on_color_trans_done(esp_lcd_panel_io_handle_t io,
                                          esp_lcd_panel_io_event_data_t *edata,
                                          void *user_ctx) {
    (void)io;
    (void)edata;
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    if (s_trans_done) xSemaphoreGiveFromISR(s_trans_done, &woken);
    return woken == pdTRUE;
}

static esp_err_t backlight_init(void) {
    ledc_timer_config_t t = {
        .speed_mode      = BOARD_BL_LEDC_MODE,
        .timer_num       = BOARD_BL_LEDC_TIMER,
        .duty_resolution = BOARD_BL_LEDC_RES,
        .freq_hz         = BOARD_BL_LEDC_FREQ_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&t);
    if (err != ESP_OK) return err;

    ledc_channel_config_t ch = {
        .gpio_num   = BOARD_LCD_BL,
        .speed_mode = BOARD_BL_LEDC_MODE,
        .channel    = BOARD_BL_LEDC_CHANNEL,
        .timer_sel  = BOARD_BL_LEDC_TIMER,
        .duty       = 0,
        .hpoint     = 0,
    };
    err = ledc_channel_config(&ch);
    if (err != ESP_OK) return err;

    s_bl_ready = true;
    s_bl_pct = 0;
    return ESP_OK;
}

esp_err_t hw_display_init(void) {
    s_trans_done = xSemaphoreCreateCounting(2, 2);
    if (!s_trans_done) return ESP_ERR_NO_MEM;

    for (int i = 0; i < 2; ++i) {
        s_strip[i] = heap_caps_malloc(STRIP_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!s_strip[i]) return ESP_ERR_NO_MEM;
    }

    spi_bus_config_t bus = {
        .mosi_io_num     = BOARD_LCD_MOSI,
        .sclk_io_num     = BOARD_LCD_SCLK,
        .miso_io_num     = -1,
        .quadwp_io_num   = -1,
        .quadhd_io_num   = -1,
        .max_transfer_sz = STRIP_BYTES,
    };
    esp_err_t err = spi_bus_initialize(BOARD_LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) return err;

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num         = BOARD_LCD_CS,
        .dc_gpio_num         = BOARD_LCD_DC,
        .pclk_hz             = BOARD_LCD_PCLK_HZ,
        .spi_mode            = BOARD_LCD_SPI_MODE,
        .lcd_cmd_bits        = 8,
        .lcd_param_bits      = 8,
        .trans_queue_depth   = 4,
        .on_color_trans_done = on_color_trans_done,
    };
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BOARD_LCD_SPI_HOST, &io_cfg, &s_io);
    if (err != ESP_OK) return err;

    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = BOARD_LCD_RST,
        .rgb_ele_order  = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    err = esp_lcd_new_panel_st7789(s_io, &dev, &s_panel);
    if (err != ESP_OK) return err;

    err = esp_lcd_panel_reset(s_panel);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_init(s_panel);
    if (err != ESP_OK) return err;

    for (size_t i = 0; i < sizeof(s_st7789p3_cmds) / sizeof(s_st7789p3_cmds[0]); ++i) {
        const st_init_cmd_t *c = &s_st7789p3_cmds[i];
        err = esp_lcd_panel_io_tx_param(s_io, c->cmd, c->data, c->len);
        if (err != ESP_OK) return err;
        if (c->delay_ms) vTaskDelay(pdMS_TO_TICKS(c->delay_ms));
    }

    err = esp_lcd_panel_invert_color(s_panel, BOARD_LCD_INVERT_COLOR);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_mirror(s_panel, false, false);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_set_gap(s_panel, 0, 0);
    if (err != ESP_OK) return err;
    err = esp_lcd_panel_disp_on_off(s_panel, true);
    if (err != ESP_OK) return err;

    err = backlight_init();
    if (err != ESP_OK) return err;

    ESP_LOGI(TAG, "ST7789P3 ready %dx%d @ %d MHz (ping-pong %d-line DMA)",
             BOARD_LCD_W, BOARD_LCD_H, BOARD_LCD_PCLK_HZ / 1000000, STRIP_LINES);
    return ESP_OK;
}

void hw_display_backlight(uint8_t percent) {
    if (!s_bl_ready) return;
    if (percent > 100u) percent = 100u;
    s_bl_pct = percent;
    uint32_t max_duty = (1u << BOARD_BL_LEDC_RES) - 1u;
    uint32_t duty = (max_duty * percent) / 100u;
    ledc_set_duty(BOARD_BL_LEDC_MODE, BOARD_BL_LEDC_CHANNEL, duty);
    ledc_update_duty(BOARD_BL_LEDC_MODE, BOARD_BL_LEDC_CHANNEL);
}

void hw_display_backlight_fade(uint8_t target_pct, uint32_t duration_ms) {
    if (!s_bl_ready) return;
    const uint8_t start = s_bl_pct;
    const uint32_t steps = 16u;
    uint32_t step_ms = duration_ms / steps;
    if (step_ms == 0u) step_ms = 1u;
    for (uint32_t i = 1; i <= steps; ++i) {
        int val = (int)start + (((int)target_pct - (int)start) * (int)i) / (int)steps;
        hw_display_backlight((uint8_t)(val < 0 ? 0 : (val > 100 ? 100 : val)));
        vTaskDelay(pdMS_TO_TICKS(step_ms));
    }
}

esp_err_t hw_display_enter_sleep(void) {
    if (!s_panel) return ESP_ERR_INVALID_STATE;
    hw_display_backlight(0u);
    esp_err_t err = esp_lcd_panel_disp_on_off(s_panel, false);
    if (err != ESP_OK) return err;
    // ESP-IDF panel_st7789_sleep sends SLPIN and waits 100 ms.
    return esp_lcd_panel_disp_sleep(s_panel, true);
}

esp_err_t hw_display_wake_prepare(void) {
    if (!s_panel) return ESP_ERR_INVALID_STATE;
    hw_display_backlight(0u);
    // ESP-IDF panel_st7789_sleep sends SLPOUT and waits 100 ms; add 20 ms datasheet margin.
    esp_err_t err = esp_lcd_panel_disp_sleep(s_panel, false);
    if (err != ESP_OK) return err;
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

esp_err_t hw_display_wake_finish(uint8_t target_pct) {
    if (!s_panel) return ESP_ERR_INVALID_STATE;
    esp_err_t err = esp_lcd_panel_disp_on_off(s_panel, true);
    if (err != ESP_OK) return err;
    hw_display_backlight_fade(target_pct, 80u);
    return ESP_OK;
}

esp_err_t hw_display_render_frame(hw_strip_render_fn render_fn, const void *ctx) {
    if (!s_panel || !s_trans_done || !render_fn) return ESP_ERR_INVALID_STATE;
    for (int y0 = 0; y0 < BOARD_LCD_H; y0 += STRIP_LINES) {
        int y1 = y0 + STRIP_LINES;
        if (y1 > BOARD_LCD_H) y1 = BOARD_LCD_H;

        if (xSemaphoreTake(s_trans_done, pdMS_TO_TICKS(200)) != pdTRUE) {
            ESP_LOGW(TAG, "SPI strip semaphore timeout at y=%d", y0);
            return ESP_ERR_TIMEOUT;
        }
        render_fn(ctx, y0, y1, s_strip[s_buf_idx], true);
        esp_err_t err = esp_lcd_panel_draw_bitmap(s_panel, 0, y0, BOARD_LCD_W, y1, s_strip[s_buf_idx]);
        if (err != ESP_OK) {
            xSemaphoreGive(s_trans_done);
            return err;
        }
        s_buf_idx ^= 1;
    }
    return ESP_OK;
}
