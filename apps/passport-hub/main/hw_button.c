#include "hw_button.h"
#include "board_pins.h"

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

static const char *TAG = "hw_btn";

#define BTN_POLL_PERIOD_MS  10u
#define BTN_SAMPLE_AVG      4

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali;
static QueueHandle_t s_event_q;
static btn_decoder_t s_decoder;
static volatile int s_live_mv = -1;
static volatile uint32_t s_live_glitches;

static int read_averaged_mv(void) {
    int sum = 0;
    for (int i = 0; i < BTN_SAMPLE_AVG; ++i) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, BOARD_BTN_ADC_CHANNEL, &raw) != ESP_OK) {
            return -1; // Fail-closed: never fake 0 mV (UP)
        }
        sum += raw;
    }
    int mv = -1;
    if (adc_cali_raw_to_voltage(s_cali, sum / BTN_SAMPLE_AVG, &mv) != ESP_OK) {
        return -1;
    }
    return mv;
}

static void button_poll_task(void *arg) {
    (void)arg;
    btn_event_t events[4];
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        int mv = read_averaged_mv();
        int64_t now_us = esp_timer_get_time();
        int n = btn_decoder_step(&s_decoder, mv, now_us, events, 4);
        s_live_mv = mv;
        s_live_glitches = s_decoder.glitch_count;
        for (int i = 0; i < n; ++i) {
            (void)xQueueSend(s_event_q, &events[i], 0);
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(BTN_POLL_PERIOD_MS));
    }
}

int hw_button_get_live_mv(void) {
    return s_live_mv;
}

uint32_t hw_button_get_glitch_count(void) {
    return s_live_glitches;
}

esp_err_t hw_button_init(QueueHandle_t event_queue) {
    if (!event_queue) return ESP_ERR_INVALID_ARG;
    s_event_q = event_queue;
    btn_decoder_init(&s_decoder);

    const adc_oneshot_unit_init_cfg_t ucfg = {
        .unit_id = BOARD_BTN_ADC_UNIT,
    };
    esp_err_t err = adc_oneshot_new_unit(&ucfg, &s_adc);
    if (err != ESP_OK) return err;

    const adc_oneshot_chan_cfg_t ccfg = {
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_oneshot_config_channel(s_adc, BOARD_BTN_ADC_CHANNEL, &ccfg);
    if (err != ESP_OK) return err;

    const adc_cali_curve_fitting_config_t cal_cfg = {
        .unit_id  = BOARD_BTN_ADC_UNIT,
        .chan     = BOARD_BTN_ADC_CHANNEL,
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    err = adc_cali_create_scheme_curve_fitting(&cal_cfg, &s_cali);
    if (err != ESP_OK) return err;

    BaseType_t ok = xTaskCreate(button_poll_task, "btn_poll", 3072, NULL, 4, NULL);
    if (ok != pdPASS) return ESP_ERR_NO_MEM;

    ESP_LOGI(TAG, "ADC1_CH%d 3-key ladder ready (external 10k pull-up only)", BOARD_BTN_ADC_CHANNEL);
    return ESP_OK;
}
