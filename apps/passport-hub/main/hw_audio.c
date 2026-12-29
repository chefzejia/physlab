#include "hw_audio.h"
#include "board_pins.h"
#include "hub_types.h"
#include "hw_i2c_batt.h"

#include <string.h>
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "es8311_codec.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "hw_audio";

#define AUDIO_CHUNK_FRAMES  MIC_FRAME_SAMPLES
#define AUDIO_CMD_QUEUE_LEN 16u

typedef struct {
    bool is_volume;
    uint8_t volume_pct;
    sfx_id_t sfx;
    float speed;
} audio_cmd_t;

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static const audio_codec_ctrl_if_t *s_ctrl;
static const audio_codec_data_if_t *s_data;
static const audio_codec_gpio_if_t *s_gpio;
static const audio_codec_if_t *s_codec;
static esp_codec_dev_handle_t s_dev;
static QueueHandle_t s_cmd_q;
static QueueHandle_t s_btn_q;
static synth_t s_synth;
static int16_t s_pcm_tx[AUDIO_CHUNK_FRAMES];
static int16_t s_pcm_rx[AUDIO_CHUNK_FRAMES];

static mic_trigger_t s_mic_det;
static mic_status_t s_mic_status;
static portMUX_TYPE s_mic_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_speaker_active;
static volatile bool s_rx_ready;
static volatile bool s_audio_ready;
static volatile int s_mic_target_mode = MIC_TRIG_OFF;
static volatile uint32_t s_cmd_q_drops;
static volatile uint32_t s_i2s_write_errs;

// Wrapper fixing esp_codec_dev 1.6.2 full-duplex enable/set_fmt ordering
// (matches upstream FoloToy/ai-passport bsp_audio.c).
static bool duplex_data_is_open(const audio_codec_data_if_t *data) {
    (void)data;
    return s_data && s_data->is_open(s_data);
}

static int duplex_data_enable(const audio_codec_data_if_t *data,
                              esp_codec_dev_type_t type, bool enable) {
    (void)data;
    esp_codec_dev_type_t first = enable ? ESP_CODEC_DEV_TYPE_OUT : ESP_CODEC_DEV_TYPE_IN;
    esp_codec_dev_type_t last  = enable ? ESP_CODEC_DEV_TYPE_IN  : ESP_CODEC_DEV_TYPE_OUT;
    int res = ESP_CODEC_DEV_OK;
    if (type & first) res = s_data->enable(s_data, first, enable);
    if (type & last) {
        int next = s_data->enable(s_data, last, enable);
        if (res == ESP_CODEC_DEV_OK) res = next;
    }
    return res;
}

static int duplex_data_set_fmt(const audio_codec_data_if_t *data,
                               esp_codec_dev_type_t type,
                               esp_codec_dev_sample_info_t *fs) {
    (void)data;
    if (type != ESP_CODEC_DEV_TYPE_IN_OUT) {
        return s_data->set_fmt(s_data, type, fs);
    }
    int res = s_data->set_fmt(s_data, ESP_CODEC_DEV_TYPE_OUT, fs);
    if (res != ESP_CODEC_DEV_OK) return res;
    res = s_data->enable(s_data, ESP_CODEC_DEV_TYPE_OUT, true);
    if (res == ESP_CODEC_DEV_OK) {
        res = s_data->set_fmt(s_data, ESP_CODEC_DEV_TYPE_IN, fs);
    }
    int stop_res = s_data->enable(s_data, ESP_CODEC_DEV_TYPE_OUT, false);
    return (res == ESP_CODEC_DEV_OK) ? stop_res : res;
}

static int duplex_data_read(const audio_codec_data_if_t *data, uint8_t *pcm, int size) {
    (void)data;
    return s_data->read(s_data, pcm, size);
}

static int duplex_data_write(const audio_codec_data_if_t *data, uint8_t *pcm, int size) {
    (void)data;
    return s_data->write(s_data, pcm, size);
}

static const audio_codec_data_if_t s_duplex_data = {
    .is_open = duplex_data_is_open,
    .enable  = duplex_data_enable,
    .set_fmt = duplex_data_set_fmt,
    .read    = duplex_data_read,
    .write   = duplex_data_write,
};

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
        synth_render(&s_synth, s_pcm_tx, AUDIO_CHUNK_FRAMES);
        int32_t tx_peak = 0;
        for (uint32_t i = 0; i < AUDIO_CHUNK_FRAMES; ++i) {
            int32_t a = (s_pcm_tx[i] < 0) ? -s_pcm_tx[i] : s_pcm_tx[i];
            if (a > tx_peak) tx_peak = a;
        }
        s_speaker_active = (tx_peak > 400);
        if (esp_codec_dev_write(s_dev, s_pcm_tx, sizeof(s_pcm_tx)) != ESP_CODEC_DEV_OK) {
            uint32_t errs = s_i2s_write_errs + 1u;
            s_i2s_write_errs = errs;
            if (errs == 1u || errs == 10u || (errs % 100u) == 0u) {
                ESP_LOGW(TAG, "esp_codec_dev_write err (total=%lu)", (unsigned long)errs);
            }
            // Back off so priority-5 audio_task cannot starve single-core ESP32-C3 / TWDT.
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

static void mic_task(void *arg) {
    (void)arg;
    mic_trig_mode_t cur_mode = MIC_TRIG_OFF;
    uint8_t flush_reads = 0u;

    while (1) {
        mic_trig_mode_t target = (mic_trig_mode_t)s_mic_target_mode;
        if (target == MIC_TRIG_OFF) {
            if (cur_mode != MIC_TRIG_OFF) {
                cur_mode = MIC_TRIG_OFF;
                mic_trigger_set_mode(&s_mic_det, MIC_TRIG_OFF);
                portENTER_CRITICAL(&s_mic_mux);
                s_mic_status = s_mic_det.status;
                s_mic_status.level_pct = 0u;
                s_mic_status.pending_second = false;
                portEXIT_CRITICAL(&s_mic_mux);
            }
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        if (cur_mode == MIC_TRIG_OFF) {
            cur_mode = target;
            mic_trigger_init(&s_mic_det, cur_mode);
            flush_reads = 6u; // Discard full 6-descriptor stale DMA ring after sleep/off.
        } else if (cur_mode != target) {
            cur_mode = target;
            mic_trigger_set_mode(&s_mic_det, cur_mode);
        }

        if (esp_codec_dev_read(s_dev, s_pcm_rx, sizeof(s_pcm_rx)) != ESP_CODEC_DEV_OK) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (flush_reads > 0u) {
            flush_reads--;
            continue;
        }

        mic_event_t mev = mic_trigger_process(&s_mic_det, s_pcm_rx,
                                              AUDIO_CHUNK_FRAMES, s_speaker_active);
        portENTER_CRITICAL(&s_mic_mux);
        s_mic_status = s_mic_det.status;
        portEXIT_CRITICAL(&s_mic_mux);

        if (mev == MIC_EV_FIRST_KNOCK) {
            ESP_LOGI(TAG, "Mic first_knock: floor=%d mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%%",
                     (int)s_mic_det.status.floor_mav,
                     (int)s_mic_det.status.last_mav,
                     (int)s_mic_det.status.last_peak,
                     (unsigned)(s_mic_det.status.last_crest_x10 / 10u),
                     (unsigned)(s_mic_det.status.last_crest_x10 % 10u),
                     (unsigned)s_mic_det.status.last_zcr,
                     (unsigned)s_mic_det.status.last_tail_pct);
        } else if (mev == MIC_EV_TRIGGER) {
            ESP_LOGI(TAG, "Mic trigger (%s): floor=%d mav=%d peak=%d crest=%u.%u zcr=%u tail=%u%%",
                     (cur_mode == MIC_TRIG_DOUBLE) ? "double" : "single",
                     (int)s_mic_det.status.floor_mav,
                     (int)s_mic_det.status.last_mav,
                     (int)s_mic_det.status.last_peak,
                     (unsigned)(s_mic_det.status.last_crest_x10 / 10u),
                     (unsigned)(s_mic_det.status.last_crest_x10 % 10u),
                     (unsigned)s_mic_det.status.last_zcr,
                     (unsigned)s_mic_det.status.last_tail_pct);
            if (s_btn_q) {
                btn_event_t ev = {
                    .id = BTN_ID_MIC,
                    .type = BTN_EV_MIC_TRIGGER,
                    .timestamp_us = esp_timer_get_time(),
                };
                (void)xQueueSend(s_btn_q, &ev, 0);
            }
        }
    }
}

esp_err_t hw_audio_init(uint8_t initial_volume_pct, QueueHandle_t btn_event_q) {
    s_btn_q = btn_event_q;
    s_rx_ready = false;
    s_audio_ready = false;

    esp_err_t err = hw_i2c_init();
    if (err != ESP_OK) return err;

    s_cmd_q = xQueueCreate(AUDIO_CMD_QUEUE_LEN, sizeof(audio_cmd_t));
    if (!s_cmd_q) return ESP_ERR_NO_MEM;

    synth_init(&s_synth, initial_volume_pct);
    mic_trigger_init(&s_mic_det, MIC_TRIG_OFF);

    s_ctrl = audio_codec_new_i2c_ctrl(&(audio_codec_i2c_cfg_t){
        .port       = BOARD_I2C_PORT,
        .addr       = BOARD_I2C_ES8311_ADDR << 1, // 8-bit address (0x30)
        .bus_handle = hw_i2c_bus(),
    });
    if (!s_ctrl) {
        ESP_LOGE(TAG, "ES8311 I2C ctrl init failed");
        err = ESP_FAIL;
        goto fail;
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
    err = i2s_new_channel(&chan, &s_tx, &s_rx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel failed: %s", esp_err_to_name(err));
        goto fail;
    }

    i2s_std_config_t std = {
        .clk_cfg = {
            .sample_rate_hz  = SYNTH_SAMPLE_RATE_HZ,
            .clk_src         = I2S_CLK_SRC_DEFAULT,
            .ext_clk_freq_hz = 0,
            .mclk_multiple   = I2S_MCLK_MULTIPLE_256,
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
            .din  = BOARD_I2S_DIN,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    err = i2s_channel_init_std_mode(s_tx, &std);
    if (err != ESP_OK) goto fail;
    err = i2s_channel_init_std_mode(s_rx, &std);
    if (err != ESP_OK) goto fail;

    // Pre-enable TX then RX so esp_codec_dev_open()'s internal disable succeeds cleanly.
    err = i2s_channel_enable(s_tx);
    if (err != ESP_OK) goto fail;
    err = i2s_channel_enable(s_rx);
    if (err != ESP_OK) goto fail;

    s_data = audio_codec_new_i2s_data(&(audio_codec_i2s_cfg_t){
        .port      = BOARD_I2S_PORT,
        .tx_handle = s_tx,
        .rx_handle = s_rx,
    });
    if (!s_data) { err = ESP_ERR_NO_MEM; goto fail; }

    s_gpio = audio_codec_new_gpio();
    if (!s_gpio) { err = ESP_ERR_NO_MEM; goto fail; }

    s_codec = es8311_codec_new(&(es8311_codec_cfg_t){
        .ctrl_if     = s_ctrl,
        .gpio_if     = s_gpio,
        .codec_mode  = ESP_CODEC_DEV_WORK_MODE_BOTH,
        .pa_pin      = BOARD_I2S_PA_CTRL,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk    = true,
        .digital_mic = false,
        .hw_gain     = { .pa_voltage = 5.0f, .codec_dac_voltage = 3.3f },
        .no_dac_ref  = true, // Mandatory: mono capture uses ADC, not DAC loopback.
    });
    if (!s_codec) {
        ESP_LOGE(TAG, "es8311_codec_new failed");
        err = ESP_FAIL;
        goto fail;
    }

    s_dev = esp_codec_dev_new(&(esp_codec_dev_cfg_t){
        .dev_type = ESP_CODEC_DEV_TYPE_IN_OUT,
        .codec_if = s_codec,
        .data_if  = &s_duplex_data,
    });
    if (!s_dev) { err = ESP_ERR_NO_MEM; goto fail; }

    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel         = 1,
        .channel_mask    = ESP_CODEC_DEV_MAKE_CHANNEL_MASK(0),
        .sample_rate     = SYNTH_SAMPLE_RATE_HZ,
        .mclk_multiple   = 0, // Driver uses default 256x fs
    };
    if (esp_codec_dev_open(s_dev, &fs) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "esp_codec_dev_open failed");
        err = ESP_FAIL;
        goto fail;
    }

    // Calibrated -12 dB from upstream +30 dB voice gain to prevent tabletop knock clipping
    // and reject far-field speech (discrete 6 dB steps in ES8311).
    if (esp_codec_dev_set_in_gain(s_dev, 18.0f) != ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "ES8311 set_in_gain failed; mic capture degraded");
    } else {
        s_rx_ready = true;
    }

    // Pop suppression: mute DAC, flush ~53 ms of pure digital silence, then raise DAC gain.
    (void)esp_codec_dev_set_out_vol(s_dev, 0);
    memset(s_pcm_tx, 0, sizeof(s_pcm_tx));
    for (int i = 0; i < 5; ++i) {
        (void)esp_codec_dev_write(s_dev, s_pcm_tx, sizeof(s_pcm_tx));
    }
    (void)esp_codec_dev_set_out_vol(s_dev, 88);

    BaseType_t ok = xTaskCreate(audio_task, "audio_synth", 4096, NULL, 5, NULL);
    if (ok != pdPASS) { err = ESP_ERR_NO_MEM; goto fail; }
    s_audio_ready = true;

    if (s_rx_ready) {
        ok = xTaskCreate(mic_task, "mic_knock", 3072, NULL, 4, NULL);
        if (ok != pdPASS) {
            ESP_LOGW(TAG, "mic_task create failed; running speaker-only");
            s_rx_ready = false;
        }
    }

    ESP_LOGI(TAG, "ES8311 ready @ %u Hz mono full-duplex (mic=%s, DSP vol=%u%%)",
             SYNTH_SAMPLE_RATE_HZ, s_rx_ready ? "ON" : "OFF", (unsigned)initial_volume_pct);
    return ESP_OK;

fail:
    s_audio_ready = false;
    s_rx_ready = false;
    if (s_cmd_q) {
        vQueueDelete(s_cmd_q);
        s_cmd_q = NULL;
    }
    return err;
}

void hw_audio_trigger(sfx_id_t id, float speed_0_to_1) {
    if (!s_audio_ready || !s_cmd_q || id == SFX_NONE) return;
    audio_cmd_t cmd = {
        .is_volume = false,
        .volume_pct = 0,
        .sfx = id,
        .speed = speed_0_to_1,
    };
    if (xQueueSend(s_cmd_q, &cmd, 0) != pdTRUE) {
        s_cmd_q_drops++;
        ESP_LOGW(TAG, "audio cmd queue full; dropped sfx=%d (total=%lu)",
                 (int)id, (unsigned long)s_cmd_q_drops);
    }
}

void hw_audio_set_volume(uint8_t volume_pct) {
    if (!s_audio_ready || !s_cmd_q) return;
    audio_cmd_t cmd = {
        .is_volume = true,
        .volume_pct = volume_pct,
        .sfx = SFX_NONE,
        .speed = 0.0f,
    };
    if (xQueueSend(s_cmd_q, &cmd, 0) != pdTRUE) {
        s_cmd_q_drops++;
        ESP_LOGW(TAG, "audio cmd queue full; dropped vol=%u (total=%lu)",
                 (unsigned)volume_pct, (unsigned long)s_cmd_q_drops);
    }
}

void hw_audio_set_mic_mode(mic_trig_mode_t mode) {
    if (mode >= MIC_TRIG_COUNT) mode = MIC_TRIG_OFF;
    s_mic_target_mode = (int)mode;
}

bool hw_audio_get_mic_status(mic_status_t *out) {
    if (!out || !s_rx_ready) return false;
    portENTER_CRITICAL(&s_mic_mux);
    *out = s_mic_status;
    portEXIT_CRITICAL(&s_mic_mux);
    return true;
}
