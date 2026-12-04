/*
   Copyright 2022 Adam McDaniel

   Licensed under the Apache License, Version 2.0 (the "License");
   you may not use this file except in compliance with the License.
   You may obtain a copy of the License at

       http://www.apache.org/licenses/LICENSE-2.0

   Unless required by applicable law or agreed to in writing, software
   distributed under the License is distributed on an "AS IS" BASIS,
   WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
   See the License for the specific language governing permissions and
   limitations under the License.
*/

#include <esp_adc/adc_oneshot.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_log.h>

#include "adc.h"
#include "config.h"

static const char *TAG = "starman-adc";
static adc_oneshot_unit_handle_t adc1_handle = NULL;
static adc_cali_handle_t adc1_cali_handle = NULL;


uint16_t adc_get_ambient_light_level() {
    int adc_raw = 0;
    esp_err_t err = adc_oneshot_read(adc1_handle, ADC_LIGHT_CHANNEL, &adc_raw);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "adc_oneshot_read: %s", esp_err_to_name(err));
        return 0;
    }
    ESP_LOGD(TAG, "adc_raw  = %d", adc_raw);

    if (adc1_cali_handle) {
        int voltage = 0;
        if (adc_cali_raw_to_voltage(adc1_cali_handle, adc_raw, &voltage) == ESP_OK) {
            ESP_LOGD(TAG, "adc_volt = %d mV", voltage);
        }
    }

    // The lower the ADC raw value is, the brighter the reading.
    // Thus, subtract the MAX from it to inverse the results:
    // -> higher should equal brighter
    return (uint16_t) ADC_MAX_AMBIENT_LIGHT_LEVEL - adc_raw;
}


void adc_init() {
    adc_oneshot_unit_init_cfg_t unit_config = {
        .unit_id = ADC_UNIT_1,
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unit_config, &adc1_handle));

    adc_oneshot_chan_cfg_t channel_config = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc1_handle, ADC_LIGHT_CHANNEL, &channel_config));

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_config = {
        .unit_id = ADC_UNIT_1,
        .chan = ADC_LIGHT_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    esp_err_t err = adc_cali_create_scheme_curve_fitting(&cali_config, &adc1_cali_handle);
#elif ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    adc_cali_line_fitting_config_t cali_config = {
        .unit_id = ADC_UNIT_1,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    esp_err_t err = adc_cali_create_scheme_line_fitting(&cali_config, &adc1_cali_handle);
#else
    esp_err_t err = ESP_ERR_NOT_SUPPORTED;
#endif
    if (err == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Calibration scheme not supported, skip software calibration");
    } else if (err == ESP_ERR_INVALID_VERSION) {
        ESP_LOGW(TAG, "eFuse not burnt, skip software calibration");
    } else if (err != ESP_OK) {
        ESP_LOGE(TAG, "Calibration failed: %s", esp_err_to_name(err));
    }
    if (err != ESP_OK) {
        adc1_cali_handle = NULL;
    }

    ESP_LOGI(TAG, "Init sucessful");
}
