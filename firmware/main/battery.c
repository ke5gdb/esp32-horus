#include "battery.h"

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

#define CHANNEL ADC_CHANNEL_0  // IO1
#define TOP_KOHM 300
#define BOTTOM_KOHM 100
#define SAMPLES 32

static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t calibration;

void battery_start(void)
{
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    const adc_oneshot_chan_cfg_t channel = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    const adc_cali_curve_fitting_config_t curve = {
        .unit_id = ADC_UNIT_1, .chan = CHANNEL, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    esp_err_t err = adc_oneshot_new_unit(&unit, &adc);
    if (err == ESP_OK) {
        err = adc_oneshot_config_channel(adc, CHANNEL, &channel);
    }
    if (err == ESP_OK) {
        err = adc_cali_create_scheme_curve_fitting(&curve, &calibration);
    }
    if (err != ESP_OK) {  // keep transmitting without it
        calibration = NULL;
        ESP_LOGE("battery", "ADC setup failed: %s", esp_err_to_name(err));
    }
}

uint16_t battery_read_mv(void)
{
    if (calibration == NULL) {
        return 0;
    }
    int sum = 0;
    for (int i = 0; i < SAMPLES; i++) {
        int raw;
        if (adc_oneshot_read(adc, CHANNEL, &raw) != ESP_OK) {
            return 0;
        }
        sum += raw;
    }
    int pin_mv;
    if (adc_cali_raw_to_voltage(calibration, (sum + SAMPLES / 2) / SAMPLES, &pin_mv) != ESP_OK) {
        return 0;
    }
    return pin_mv * (TOP_KOHM + BOTTOM_KOHM) / BOTTOM_KOHM;
}
