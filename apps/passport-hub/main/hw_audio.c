#include "hw_audio.h"
#include "board_pins.h"
#include "hw_i2c_batt.h"

#include <string.h>
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "hw_audio";

#define AUDIO_CHUNK_FRAMES  256u
#define AUDIO_CMD_QUEUE_LEN 16u

typedef struct {
    bool is_volume;
    uint8_t volume_pct;
    sfx_id_t sfx;
    float speed;
} audio_cmd_t;

static i2s_chan_handle_t s_tx;
static const audio_codec_ctrl_if_t *s_ctrl;
static const audio_codec_data_if_t *s_data;
static const audio_codec_gpio_if_t *s_gpio;
static const audio_codec_if_t *s_codec;
static esp_codec_dev_handle_t s_dev;
static QueueHandle_t s_cmd_q;
static synth_t s_synth;
static int16_t s_pcm[AUDIO_CHUNK_FRAMES];

static void audio_task(void *arg) {
    (void)arg;
    audio_cmd_t cmd;

    // Stream continuous silence during idle so always-on PA never pops or buzzes.
    while (1) {
        while (xQueueReceive(s_cmd_q, &cmd, 0) == pdTRUE) {
            if (cmd.is_volume) {
                synth_set_volume(&s_synth, cmd.volume_pct);
            } else {
                synth_trigger(&s_synth, cmd.sfx, cmd.speed);
            }
        }
        synth_render(&s_synth, s_pcm, AUDIO_CHUNK_FRAMES);
        (void)esp_codec_dev_write(s_dev, s_pcm, sizeof(s_pcm));
    }
}

esp_err_t hw_audio_init(uint8_t initial_volume_pct) {
    esp_err_t err = hw_i2c_init();
    if (err != ESP_OK) return err;

    s_cmd_q = xQueueCreate(AUDIO_CMD_QUEUE_LEN, sizeof(audio_cmd_t));
    if (!s_cmd_q) return ESP_ERR_NO_MEM;

    synth_init(&s_synth, initial_volume_pct);

    s_ctrl = audio_codec_new_i2c_ctrl(&(audio_codec_i2c_cfg_t){
        .port       = BOARD_I2C_PORT,
        .addr       = BOARD_I2C_ES8311_ADDR << 1, // 8-bit address (0x30)
        .bus_handle = hw_i2c_bus(),
    });
    if (!s_ctrl) {
        ESP_LOGE(TAG, "ES8311 I2C ctrl init failed");
        return ESP_FAIL;
    }

    i2s_chan_config_t chan = {
        .id                   = BOARD_I2S_PORT,
        .role                 = I2S_ROLE_MASTER,
        .dma_desc_num         = 6,
        .dma_frame_num        = AUDIO_CHUNK_FRAMES,
        .auto_clear_after_cb  = true,
        .auto_clear_before_cb = false,
        .intr_priority        = 0,
    };
    err = i2s_new_channel(&chan, &s_tx, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(err));
        return err;
    }

    i2s_std_config_t std = {
        .clk_cfg = {
            .sample_rate_hz = SYNTH_SAMPLE_RATE_HZ,
            .clk_src        = I2S_CLK_SRC_DEFAULT,
            .ext_clk_freq_hz = 0,
            .mclk_multiple  = I2S_MCLK_MULTIPLE_256,
        },
        .slot_cfg = {
            .data_bit_width = I2S_DATA_BIT_WIDTH_16BIT,
            .slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO,
            .slot_mode      = I2S_SLOT_MODE_STEREO,
            .slot_mask      = I2S_STD_SLOT_BOTH,
            .ws_width       = I2S_DATA_BIT_WIDTH_16BIT,
            .ws_pol         = false,
            .bit_shift      = true,
            .left_align     = true,
            .big_endian     = false,
            .bit_order_lsb  = false,
        },
        .gpio_cfg = {
            .mclk = BOARD_I2S_MCLK,
            .bclk = BOARD_I2S_BCLK,
            .ws   = BOARD_I2S_WS,
            .dout = BOARD_I2S_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    err = i2s_channel_init_std_mode(s_tx, &std);
    if (err != ESP_OK) return err;

    // Pre-enable so esp_codec_dev_open()'s internal disable succeeds cleanly.
    err = i2s_channel_enable(s_tx);
    if (err != ESP_OK) return err;

    s_data = audio_codec_new_i2s_data(&(audio_codec_i2s_cfg_t){
        .port      = BOARD_I2S_PORT,
        .tx_handle = s_tx,
        .rx_handle = NULL,
    });
    if (!s_data) return ESP_ERR_NO_MEM;

    s_gpio = audio_codec_new_gpio();
    if (!s_gpio) return ESP_ERR_NO_MEM;

    s_codec = es8311_codec_new(&(es8311_codec_cfg_t){
        .ctrl_if    = s_ctrl,
        .gpio_if    = s_gpio,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin     = BOARD_I2S_PA_CTRL,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk   = true,
        .hw_gain    = { .pa_voltage = 5.0f, .codec_dac_voltage = 3.3f },
    });
    if (!s_codec) {
        ESP_LOGE(TAG, "es8311_codec_new failed");
        return ESP_FAIL;
    }

    s_dev = esp_codec_dev_new(&(esp_codec_dev_cfg_t){
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = s_codec,
        .data_if  = s_data,
    });
    if (!s_dev) return ESP_ERR_NO_MEM;

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel         = 1,
        .channel_mask    = ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0),
        .sample_rate     = SYNTH_SAMPLE_RATE_HZ,
        .mclk_multiple   = 0, // Driver uses default 256x fs
    };
    if (esp_codec_dev_open(s_dev, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed");
        return ESP_FAIL;
    }

    // Pop suppression: mute DAC, flush ~53ms of pure digital silence, then raise DAC gain.
    // Smooth user volume ramping happens strictly inside DSP (synth_audio.c).
    (void)esp_codec_dev_set_out_vol(s_dev, 0);
    memset(s_pcm, 0, sizeof(s_pcm));
    for (int i = 0; i < 5; ++i) {
        (void)esp_codec_dev_write(s_dev, s_pcm, sizeof(s_pcm));
    }
    (void)esp_codec_dev_set_out_vol(s_dev, 88);

    BaseType_t ok = xTaskCreate(audio_task, "audio_synth", 4096, NULL, 5, NULL);
    if (ok != pdPASS) return ESP_ERR_NO_MEM;

    ESP_LOGI(TAG, "ES8311 ready @ %u Hz mono (continuous silence stream, DSP vol=%u%%)",
             SYNTH_SAMPLE_RATE_HZ, (unsigned)initial_volume_pct);
    return ESP_OK;
}

void hw_audio_trigger(sfx_id_t id, float speed_0_to_1) {
    if (!s_cmd_q || id == SFX_NONE) return;
    audio_cmd_t cmd = {
        .is_volume = false,
        .volume_pct = 0,
        .sfx = id,
        .speed = speed_0_to_1,
    };
    (void)xQueueSend(s_cmd_q, &cmd, 0);
}

void hw_audio_set_volume(uint8_t volume_pct) {
    if (!s_cmd_q) return;
    audio_cmd_t cmd = {
        .is_volume = true,
        .volume_pct = volume_pct,
        .sfx = SFX_NONE,
        .speed = 0.0f,
    };
    (void)xQueueSend(s_cmd_q, &cmd, 0);
}
