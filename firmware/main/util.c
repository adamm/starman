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

#include <ctype.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

#include "util.h"

static const char *TAG = "starman-util";
static char mac_str[20] = {0};


// Compare versions from "git describe", such as v2.1.3-8-gaae9380.  Like strncmp(), but runs of
// digits are compared as numbers, so that v2.1.3-10 is newer than v2.1.3-9.
int util_compare_versions(const char* a, const char* b, size_t max_len) {
    size_t i = 0, j = 0;

    while (i < max_len && j < max_len && a[i] != 0 && b[j] != 0) {
        if (isdigit((unsigned char)a[i]) && isdigit((unsigned char)b[j])) {
            while (i < max_len && a[i] == '0')
                i++;
            while (j < max_len && b[j] == '0')
                j++;

            size_t a_start = i, b_start = j;
            while (i < max_len && isdigit((unsigned char)a[i]))
                i++;
            while (j < max_len && isdigit((unsigned char)b[j]))
                j++;

            // Without leading zeros, a number with more digits is always larger.
            if (i - a_start != j - b_start)
                return (i - a_start > j - b_start) ? 1 : -1;

            int result = memcmp(a + a_start, b + b_start, i - a_start);
            if (result != 0)
                return result;
        }
        else {
            if (a[i] != b[j])
                return (unsigned char)a[i] - (unsigned char)b[j];
            i++;
            j++;
        }
    }

    // One is the start of the other, so the longer one is newer.
    bool a_remains = (i < max_len && a[i] != 0);
    bool b_remains = (j < max_len && b[j] != 0);
    return a_remains - b_remains;
}


void util_delay(uint32_t ms) {
    vTaskDelay(ms / portTICK_RATE_MS);
}


char* util_get_mac_addr(void) {
    if ((mac_str[0] = 0))
        return mac_str;

    uint8_t mac[6];

    esp_wifi_get_mac(WIFI_IF_STA, mac);
    sprintf(mac_str, "%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    ESP_LOGI(TAG, "Device MAC address: %s", mac_str);

    return mac_str;
}
