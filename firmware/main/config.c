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

#include <esp_log.h>
#include <string.h>

#define CONFIG_IMPORT

#include "storage.h"
#include "themes.h"

#include "config.h"

static const char *TAG = "starman-config";


void config_set_firmware_track(char* value) {
    strlcpy(config_firmware_track, value, sizeof(config_firmware_track));
    storage_set_str(STORAGE_FIRMWARE_TRACK_KEY, value);
}


void config_set_brightness(int8_t value) {
    config_brightness = value;
    storage_set_int8(STORAGE_BRIGHTNESS_KEY, value);
}


void config_set_theme(uint8_t value) {
    config_theme = value;
    storage_set_uint8(STORAGE_THEME_KEY, value);
}


void config_init() {
    esp_err_t err;
    size_t len;

    // Note: if any config values are undefined in NVS storage, the defaults in config.h are used.

    err = storage_get_str(STORAGE_FIRMWARE_URL_KEY, config_firmware_service_url, &len);
    ESP_LOGW(TAG, "%s: %s (%d bytes) (%d err)", STORAGE_FIRMWARE_URL_KEY, config_firmware_service_url, len, err);

    err = storage_get_str(STORAGE_FIRMWARE_TRACK_KEY, config_firmware_track, &len);
    ESP_LOGW(TAG, "%s: %s (%d bytes) (%d err)", STORAGE_FIRMWARE_TRACK_KEY, config_firmware_track, len, err);

    err = storage_get_int8(STORAGE_BRIGHTNESS_KEY, &config_brightness);
    ESP_LOGW(TAG, "%s: %d (%d err)", STORAGE_BRIGHTNESS_KEY, config_brightness, err);

    // -1 was automatic brightness, which has been removed.
    if (config_brightness < 0 || config_brightness > DISPLAY_LIGHTS_MAX_GAIN) {
        ESP_LOGW(TAG, "Brightness %d is out of range; using the default instead", config_brightness);
        config_brightness = DISPLAY_LIGHTS_DEFAULT_GAIN;
    }

    err = storage_get_uint8(STORAGE_THEME_KEY, &config_theme);
    ESP_LOGW(TAG, "%s: %d (%d err)", STORAGE_THEME_KEY, config_theme, err);

    // The theme may not exist, such as after changing to a firmware track with fewer themes.
    if (config_theme >= TOTAL_THEMES_AVAILABLE) {
        ESP_LOGW(TAG, "Theme %d doesn't exist; using the first theme instead", config_theme);
        config_theme = 0;
    }

    // Select a theme that's new since the last boot, such as after an OTA update. Themes are
    // only appended, so the first new one is at the old count. Without a stored count (first
    // boot, factory reset, or an update from firmware that didn't store it), just record it.
    uint8_t theme_count = 0;
    err = storage_get_uint8(STORAGE_THEME_COUNT_KEY, &theme_count);
    ESP_LOGW(TAG, "%s: %d (%d err)", STORAGE_THEME_COUNT_KEY, theme_count, err);
    if (err == ESP_OK && theme_count < TOTAL_THEMES_AVAILABLE) {
        ESP_LOGW(TAG, "Theme %d is new; selecting it", theme_count);
        config_set_theme(theme_count);
    }
    if (err != ESP_OK || theme_count != TOTAL_THEMES_AVAILABLE) {
        storage_set_uint8(STORAGE_THEME_COUNT_KEY, TOTAL_THEMES_AVAILABLE);
    }
}