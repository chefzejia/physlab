// Exact hardware pinout and timing constants for FoloToy AI Passport v1.
// Authoritative source: boards/folotoy-ai-passport-v1/README.md and upstream
// FoloToy/ai-passport components/bsp/include/bsp_pins.h (MIT).
#pragma once

// --- Display: ST7789P3 240x320 RGB565, 4-line SPI ---
#define BOARD_LCD_W             240
#define BOARD_LCD_H             320
#define BOARD_LCD_RADIUS        30
#define BOARD_LCD_SPI_HOST      SPI2_HOST
#define BOARD_LCD_MOSI          9
#define BOARD_LCD_SCLK          8
#define BOARD_LCD_CS            1
#define BOARD_LCD_DC            20
#define BOARD_LCD_RST           (-1)  // Tied to 3.3V; uses SWRESET
#define BOARD_LCD_BL            21    // Also UART0 TX! Keep console on USB-Serial-JTAG.
#define BOARD_LCD_PCLK_HZ       (80 * 1000 * 1000)
#define BOARD_LCD_SPI_MODE      0
#define BOARD_LCD_INVERT_COLOR  1

// Backlight LEDC PWM parameters
#define BOARD_BL_LEDC_TIMER     LEDC_TIMER_0
#define BOARD_BL_LEDC_MODE      LEDC_LOW_SPEED_MODE
#define BOARD_BL_LEDC_CHANNEL   LEDC_CHANNEL_0
#define BOARD_BL_LEDC_RES       LEDC_TIMER_10_BIT
#define BOARD_BL_LEDC_FREQ_HZ   5000

// --- Buttons: 3 keys on shared ADC1_CH0 (GPIO0) with external 10k pull-up ---
// NEVER enable internal pull-up on GPIO0!
#define BOARD_BTN_GPIO          0
#define BOARD_BTN_ADC_UNIT      ADC_UNIT_1
#define BOARD_BTN_ADC_CHANNEL   ADC_CHANNEL_0
#define BOARD_BTN_COUNT         3

#define BOARD_BTN_CONFIRM_MS    40
#define BOARD_BTN_HOLD_MS       120
#define BOARD_BTN_LONG_PRESS_MS 500

// Half-open voltage windows [min_mv, max_mv) for UP, DOWN, OK.
#define BOARD_BTN_UP_MIN_MV     0
#define BOARD_BTN_UP_MAX_MV     150
#define BOARD_BTN_DOWN_MIN_MV   150
#define BOARD_BTN_DOWN_MAX_MV   447
#define BOARD_BTN_OK_MIN_MV     447
#define BOARD_BTN_OK_MAX_MV     1900
#define BOARD_BTN_RELEASE_MIN_MV 1900

// --- Shared I2C bus (I2C_NUM_0) ---
#define BOARD_I2C_PORT          I2C_NUM_0
#define BOARD_I2C_SDA           10
#define BOARD_I2C_SCL           7
#define BOARD_I2C_ES8311_ADDR   0x18  // 7-bit; esp_codec_dev takes 8-bit 0x30
#define BOARD_I2C_CW2017_ADDR   0x63  // 7-bit battery fuel gauge

// --- Audio: ES8311 over I2S_NUM_0 ---
#define BOARD_I2S_PORT          I2S_NUM_0
#define BOARD_I2S_MCLK          6
#define BOARD_I2S_BCLK          5
#define BOARD_I2S_WS            3
#define BOARD_I2S_DOUT          2     // Playback: MCU -> codec
#define BOARD_I2S_DIN           4     // Capture: codec -> MCU (unused)
#define BOARD_I2S_PA_CTRL       (-1)  // Amplifier always on
