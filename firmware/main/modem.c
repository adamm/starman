/*
   Copyright 2026 Adam McDaniel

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

#include <driver/i2s_pdm.h>
#include <esp_check.h>
#include <esp_log.h>
#include <esp_rom_gpio.h>
#include <freertos/FreeRTOS.h>
#include <soc/gpio_sig_map.h>
#include <string.h>

#include "config.h"
#include "display.h"
#include "modem_audio.h"
#include "modem_lights.h"
#include "music.h"
#include "random.h"
#include "sparkle.h"

#include "modem.h"

// An easter egg: the star dials up to the Internet.
//
// Music is square waves from the PWM peripheral, which can't sound like a modem.  Instead, this
// borrows the music pins for the I2S peripheral, which can output any sound as a fast stream of
// bits (PDM).  It's too fast for the amplifier and speaker to follow, so only the sound is heard.

static const char *TAG = "starman-modem";

#define MODEM_STANDARD     MODEM_V34

// How likely it is that each of these happens instead of connecting
#define MODEM_BUSY_PERCENT         25
#define MODEM_WRONG_NUMBER_PERCENT 25

#define MODEM_BLOCK        256  // Samples to calculate at a time
#define MODEM_BUFFERS      6
#define MODEM_BUFFER_SIZE  240  // Samples in each.  Together, they hold 90 ms of sound.
#define MODEM_TIMEOUT_MS   1000
#define MODEM_LATENCY      (MODEM_BUFFERS * MODEM_BUFFER_SIZE) // Samples waiting to be heard
#define MODEM_DRAW_BLOCKS  2    // Blocks of sound for each frame (32 ms)

// What a modem would report
static const char* messages[] = {
    [MODEM_CONNECTS]     = "    CONNECT 28800",
    [MODEM_LINE_BUSY]    = "    BUSY",
    [MODEM_WRONG_NUMBER] = "    NO CARRIER",
};

// Someone who wasn't expecting a modem.  See make-voice.sh.
extern const uint8_t hello_raw_start[] asm("_binary_hello_raw_start");
extern const uint8_t hello_raw_end[] asm("_binary_hello_raw_end");

static display_t display;
static uint16_t frame[DISPLAY_LIGHTS_HEIGHT][DISPLAY_LIGHTS_WIDTH];


static esp_err_t speaker_open(i2s_chan_handle_t* speaker) {
    // Only the first I2S peripheral supports PDM.
    i2s_chan_config_t channel_config = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    channel_config.dma_desc_num = MODEM_BUFFERS;
    channel_config.dma_frame_num = MODEM_BUFFER_SIZE;
    channel_config.auto_clear_after_cb = true; // If we're ever late, be silent instead of repeating

    i2s_pdm_tx_config_t config = {
        .clk_cfg = I2S_PDM_TX_CLK_DAC_DEFAULT_CONFIG(MODEM_AUDIO_RATE),
        .slot_cfg = I2S_PDM_TX_SLOT_DAC_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO),
        .gpio_cfg = {
            .clk = I2S_GPIO_UNUSED,
            .dout = MUSIC_CHANNEL_1_GPIO,
            .dout2 = I2S_GPIO_UNUSED,
        },
    };

    ESP_RETURN_ON_ERROR(i2s_new_channel(&channel_config, speaker, NULL), TAG, "No I2S channel");
    ESP_RETURN_ON_ERROR(i2s_channel_init_pdm_tx_mode(*speaker, &config), TAG, "PDM setup failed");

    // The music pins are joined by resistors, so one alone would be a quarter as loud.  Send the
    // same signal to all of them.
    esp_rom_gpio_connect_out_signal(MUSIC_CHANNEL_2_GPIO, I2S0O_SD_OUT_IDX, false, false);
    esp_rom_gpio_connect_out_signal(MUSIC_CHANNEL_3_GPIO, I2S0O_SD_OUT_IDX, false, false);
    esp_rom_gpio_connect_out_signal(MUSIC_CHANNEL_4_GPIO, I2S0O_SD_OUT_IDX, false, false);

    return i2s_channel_enable(*speaker);
}


// Waits until there's room in the buffers
static esp_err_t speaker_write(i2s_chan_handle_t speaker, const int16_t* samples, size_t total) {
    size_t written;
    return i2s_channel_write(speaker, samples, total * sizeof(int16_t), &written, MODEM_TIMEOUT_MS);
}


// Fill the buffers with silence
static esp_err_t speaker_flush(i2s_chan_handle_t speaker) {
    static const int16_t silence[MODEM_BUFFER_SIZE] = {0};

    for (uint8_t i = 0; i < MODEM_BUFFERS; i++) {
        ESP_RETURN_ON_ERROR(speaker_write(speaker, silence, MODEM_BUFFER_SIZE), TAG, "Write failed");
    }
    return ESP_OK;
}


static void speaker_close(i2s_chan_handle_t speaker) {
    if (speaker != NULL) {
        i2s_channel_disable(speaker); // Harmless if it was never enabled
        i2s_del_channel(speaker);
    }
    music_attach_pins();
}


static esp_err_t play_call(i2s_chan_handle_t speaker) {
    const uint32_t length_ms = modem_audio_length_ms();
    int16_t samples[MODEM_BLOCK];

    // The output jumps to its midpoint once it's enabled.  Let it settle before it can be heard.
    ESP_RETURN_ON_ERROR(speaker_flush(speaker), TAG, "Can't start");
    ESP_RETURN_ON_ERROR(speaker_flush(speaker), TAG, "Can't start");
    music_amp_unmute();

    // Drawing here, instead of in another task, keeps the lights in time with the sound.  It's quick
    // enough that the buffers never run out.
    for (uint32_t block = 0;; block++) {
        // What's being heard now was written a moment ago.
        int32_t heard = (int32_t)(block * MODEM_BLOCK) - MODEM_LATENCY;
        uint32_t heard_ms = heard > 0 ? heard / (MODEM_AUDIO_RATE / 1000) : 0;
        if (heard_ms >= length_ms)
            return ESP_OK;

        if (block % MODEM_DRAW_BLOCKS == 0) {
            modem_lights_draw(modem_audio_moment(heard_ms), heard_ms, frame);
            display_update_leds(&display);
        }

        // Once the call is over, write silence until the end of it has been heard.
        size_t total = modem_audio_render(samples, MODEM_BLOCK);
        memset(&samples[total], 0, (MODEM_BLOCK - total) * sizeof(int16_t));
        ESP_RETURN_ON_ERROR(speaker_write(speaker, samples, MODEM_BLOCK), TAG, "Write failed");
    }
}


static modem_plan_t choose_plan(void) {
    modem_plan_t plan = {
        .standard = MODEM_STANDARD,
        .outcome = MODEM_CONNECTS,
        .rings = random_bool_under_percent(50) ? 3 : 2,
        .voice = hello_raw_start,
        .voice_size = hello_raw_end - hello_raw_start,
    };

    uint32_t chance = random_value_within_int(100);
    if (chance < MODEM_BUSY_PERCENT)
        plan.outcome = MODEM_LINE_BUSY;
    else if (chance < MODEM_BUSY_PERCENT + MODEM_WRONG_NUMBER_PERCENT)
        plan.outcome = MODEM_WRONG_NUMBER;
    return plan;
}


// Returns once the call is over
void modem_start(void) {
    i2s_chan_handle_t speaker = NULL;
    bool finished = false;

    // If the display is already in use, then ignore this, as a game is already playing, etc.
    if (!sparkle_stop())
        return;

    modem_plan_t plan = choose_plan();
    ESP_LOGI(TAG, "Dialing; the result will be:%s", messages[plan.outcome]);
    modem_lights_begin();
    memset(frame, 0, sizeof(frame));
    display_reset(&display);
    display.background16 = frame;
    display_update_leds(&display);

    if (!modem_audio_begin(&plan))
        ESP_LOGE(TAG, "Not enough memory");
    else if (speaker_open(&speaker) == ESP_OK)
        finished = play_call(speaker) == ESP_OK;

    music_amp_mute();
    speaker_close(speaker);
    modem_audio_end();

    if (finished)
        sparkle_scroll_string(messages[plan.outcome], false);
    sparkle_start();
}
