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

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "buttons.h"
#include "config.h"
#include "display.h"
#include "random.h"
#include "sparkle.h"
#include "text.h"

static const char *TAG = "starman-sparkle";

// A single sparkle, which fades in and then out, centred on a random LED.
typedef struct {
    uint8_t x;
    uint8_t y;
    float level;    // 0 (off) to 1 (brightest)
    bool rising;
    float delay_ms; // Time to wait before starting to fade in
} sparkle_t;

// Progress through the shimmer.  These are wrapped so that they always remain small;
// otherwise the animation becomes jerky as floats lose precision over days of idling.
typedef struct {
    float x;
    float y;
    float z;
    float sweep;    // Seconds since the current sweep began
} shimmer_t;

static sparkle_t sparkles[SPARKLE_MAX_LEDS];
static shimmer_t shimmer;
static uint16_t frame[DISPLAY_LIGHTS_HEIGHT][DISPLAY_LIGHTS_WIDTH];
static display_t display;
static char* pending_text = NULL;   // Waiting to be scrolled
static bool pending_repeat;         // Whether to scroll it more than once
static char* scrolling_text = NULL; // Being scrolled now
static bool scrolling_repeat;
static uint32_t text_steps;         // Remaining until the text has gone past
static float text_delay_ms;         // Time until the next step
static bool running = false;

// Guards everything above
static SemaphoreHandle_t sparkle_lock = NULL;
static TaskHandle_t sparkle_task = NULL;

#define SPARKLE_TEXT_RATE_MS     70 // Time between each step of scrolling text
#define SPARKLE_TEXT_EXTRA_STEPS 100 // Repeated text goes past again for at least this long

#define SPARKLE_BALL_SIZE   9
#define SPARKLE_BALL_CENTRE 4

// static const uint8_t sparkle_1[3][3] = {
//     {  25,  92,  25 },
//     {  92, 217,  92 },
//     {  25,  92,  25 },
// };

// static const uint8_t sparkle_2[5][5] = {
//     {   0,  28,  48,  28,   0 },
//     {  28,  98, 152,  98,  28 },
//     {  48, 152, 234, 152,  48 },
//     {  28,  98, 152,  98,  28 },
//     {   0,  28,  48,  28,   0 },
// };

// static const uint8_t sparkle_3[7][7] = {
//     {   0,   4,  16,  32,  16,   4,   0 },
//     {   4,  48,  84, 102,  84,  48,   4 },
//     {  16,  84, 141, 184, 141,  84,  16 },
//     {  32, 102, 184, 241, 184, 102,  32 },
//     {  16,  84, 141, 184, 141,  84,  16 },
//     {   4,  48,  84, 102,  84,  48,   4 },
//     {   0,   4,  16,  32,  16,   4,   0 },
// };

static const uint8_t sparkle_ball[SPARKLE_BALL_SIZE][SPARKLE_BALL_SIZE] = {
    {   0,   0,   0,  22,  22,  22,   0,   0,   0 },
    {   0,   9,  49,  62,  76,  62,  49,   9,   0 },
    {   0,  49,  91, 120, 135, 120,  91,  49,   0 },
    {  22,  62, 120, 168, 202, 168, 120,  62,  22 },
    {  22,  76, 135, 202, 244, 202, 135,  76,  22 },
    {  22,  62, 120, 168, 202, 168, 120,  62,  22 },
    {   0,  49,  91, 120, 135, 120,  91,  49,   0 },
    {   0,   9,  49,  62,  76,  62,  49,   9,   0 },
    {   0,   0,   0,  22,  22,  22,   0,   0,   0 },
};

// Number of noise grid points in each direction before the noise repeats
#define NOISE_PERIOD 256


// Return a random value between 0 and 1
static float random_unit(void) {
    return random_value_within_int(10000) / 10000.0f;
}


// Wrap a value that has moved at most one period out of range
static float wrap(float value, float period) {
    if (value >= period)
        return value - period;
    if (value < 0.0f)
        return value + period;
    return value;
}


static void shimmer_advance(float seconds) {
    shimmer.x = wrap(shimmer.x + seconds * 0.22f, NOISE_PERIOD);
    shimmer.y = wrap(shimmer.y - seconds * 0.12f, NOISE_PERIOD);
    shimmer.z = wrap(shimmer.z + seconds * 0.28f, NOISE_PERIOD);
    shimmer.sweep = wrap(shimmer.sweep + seconds, SHIMMER_SWEEP_SECONDS);
}


// Return the brightness of the shimmer as it's perceived (0 to 1)
static float shimmer_level(uint8_t x, uint8_t y) {
    // A slowly drifting glow...
    float glow = 0.12f + 0.62f * anim_noise(x * 0.2f + shimmer.x, y * 0.2f + shimmer.y, shimmer.z);

    // ...and a bright diagonal band that regularly sweeps from the top left to bottom right.
    float distance = (x + y * 0.6f - (shimmer.sweep * 9.0f - 8.0f)) / 2.0f;
    float sweep = 0.4f * expf(-distance * distance);

    return anim_clamp(SHIMMER_LEVEL * glow + sweep);
}


// Pick a random physical LED for the sparkle, so that none are wasted on
// positions of the 16x16 display that have no LED.
static void sparkle_place(sparkle_t* sparkle) {
    do {
        sparkle->x = random_value_within_int(DISPLAY_LIGHTS_WIDTH) % DISPLAY_LIGHTS_WIDTH;
        sparkle->y = random_value_within_int(DISPLAY_LIGHTS_HEIGHT) % DISPLAY_LIGHTS_HEIGHT;
    } while (LED_LUT[sparkle->y][sparkle->x] == 0);
}


static void sparkle_reset(sparkle_t* sparkle, float max_delay_ms) {
    sparkle_place(sparkle);
    sparkle->level = 0;
    sparkle->rising = true;
    // The random delay prevents all of the sparkles from pulsing in unison.
    sparkle->delay_ms = random_unit() * max_delay_ms;
}


static void sparkle_advance(sparkle_t* sparkle, float ms) {
    if (sparkle->delay_ms > 0) {
        sparkle->delay_ms -= ms;
        return;
    }

    if (sparkle->rising) {
        sparkle->level += ms / SPARKLE_FADE_MS;
        if (sparkle->level >= 1.0f) {
            sparkle->level = 1.0f;
            sparkle->rising = false;
        }
    }
    else {
        sparkle->level -= ms / SPARKLE_FADE_MS;
        if (sparkle->level <= 0)
            sparkle_reset(sparkle, SPARKLE_MAX_DELAY_MS);
    }
}


// Return the brightness of a sparkle at an LED as it's perceived (0 to 1), which is relative
// to the distance from the centre of the sparkle.
static float sparkle_level(const sparkle_t* sparkle, uint8_t x, uint8_t y) {
    int8_t sx = x - sparkle->x + SPARKLE_BALL_CENTRE;
    int8_t sy = y - sparkle->y + SPARKLE_BALL_CENTRE;

    if (sx < 0 || sy < 0 || sx >= SPARKLE_BALL_SIZE || sy >= SPARKLE_BALL_SIZE)
        return 0;

    return sparkle->level * sparkle_ball[sy][sx] / 255.0f;
}


static void sparkle_draw_frame(void) {
    for (uint8_t y = 0; y < DISPLAY_LIGHTS_HEIGHT; y++) {
        for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
            if (LED_LUT[y][x] == 0)
                continue;

            // Where sparkles overlap, only the brightest is drawn.
            float sparkle = 0;
            for (uint8_t i = 0; i < SPARKLE_MAX_LEDS; i++) {
                sparkle = fmaxf(sparkle, sparkle_level(&sparkles[i], x, y));
            }

            // Combine so that the sparkle brightens the shimmer but never exceeds the maximum.
            // Light adds up linearly, so this is done after correcting for how it's perceived.
            sparkle = powf(sparkle, ANIM_GAMMA);
            float background = powf(shimmer_level(x, y), ANIM_GAMMA);
            frame[y][x] = (1.0f - (1.0f - background) * (1.0f - sparkle)) * UINT16_MAX;
        }
    }
}


// Scroll the text along, clearing it once it's gone past.  Beginning new text replaces the old.
static void text_advance(float ms) {
    if (pending_text != NULL) {
        free(scrolling_text);
        scrolling_text = pending_text;
        scrolling_repeat = pending_repeat;
        pending_text = NULL;
        text_write_string(&display, scrolling_text);

        // The text wraps around, so it goes past again if there are more steps than its width.
        // Only stop after a whole number of passes, so that it doesn't vanish partway through.
        uint32_t passes = 1;
        if (scrolling_repeat)
            passes += (SPARKLE_TEXT_EXTRA_STEPS + display.text_width - 1) / display.text_width;
        text_steps = display.text_width * passes;
        text_delay_ms = SPARKLE_TEXT_RATE_MS;
    }

    if (display.text == NULL)
        return;

    text_delay_ms -= ms;
    while (text_delay_ms <= 0) {
        text_delay_ms += SPARKLE_TEXT_RATE_MS;
        if (text_steps-- == 0) {
            text_clear_string(&display);
            free(scrolling_text);
            scrolling_text = NULL;
            return;
        }
        text_scroll(&display);
    }
}


static void sparkle_step(void* arg) {
    int64_t last_time = 0;

    while (1) {
        bool drawn = false;

        xSemaphoreTake(sparkle_lock, portMAX_DELAY);
        if (running) {
            // Use the actual elapsed time so that the speed is independent of the frame rate.
            int64_t now = esp_timer_get_time();
            float ms = fminf((now - last_time) / 1000.0f, SPARKLE_MAX_FRAME_MS);
            last_time = now;

            shimmer_advance(ms / 1000.0f);
            for (uint8_t i = 0; i < SPARKLE_MAX_LEDS; i++) {
                sparkle_advance(&sparkles[i], ms);
            }
            text_advance(ms);

            sparkle_draw_frame();
            display_update_leds(&display);
            drawn = true;
        }
        xSemaphoreGive(sparkle_lock);

        if (drawn) {
            vTaskDelay(SPARKLE_RATE_MS / portTICK_RATE_MS);
        }
        else {
            // Sleep until sparkling starts
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            last_time = esp_timer_get_time();
        }
    }
}


void debug_step() {
    static uint8_t leds[DISPLAY_LIGHTS_TOTAL] = {0};
    static int i = 0;

    leds[i] = 0x4f;
    ESP_LOGI(TAG, "Light up #%d", i+1);
    display_update_leds_raw(leds);

    i++;
}


// Start sparkling, which also lets something else take over the display.
void sparkle_start(void) {
    // DEBUG: uncomment to debug light orientation, instead of sparkling.
    // buttons_play_callback(debug_step); return;

    xSemaphoreTake(sparkle_lock, portMAX_DELAY);
    if (!running) {
        ESP_LOGI(TAG, "Start sparkling");

        // If repeated text was interrupted (by a game, etc.) then begin it again, unless there's
        // something newer.  It's not worth returning to text that's only scrolled once.
        if (scrolling_text != NULL && scrolling_repeat && pending_text == NULL) {
            pending_text = scrolling_text;
            pending_repeat = true;
        }
        else {
            free(scrolling_text);
        }
        scrolling_text = NULL;

        display_reset(&display);
        display.background16 = frame;

        // Start the shimmer somewhere random so that it's different each time.
        shimmer.x = random_unit() * (NOISE_PERIOD - 1);
        shimmer.y = random_unit() * (NOISE_PERIOD - 1);
        shimmer.z = random_unit() * (NOISE_PERIOD - 1);
        shimmer.sweep = 0;

        for (uint8_t i = 0; i < SPARKLE_MAX_LEDS; i++) {
            sparkle_reset(&sparkles[i], SPARKLE_MAX_START_MS);
        }

        running = true;
    }
    xSemaphoreGive(sparkle_lock);

    xTaskNotifyGive(sparkle_task);
}


// Stop sparkling so that the caller can take over the display; nothing more is drawn once this
// returns.  Returns false if something else (game, theme select, OTA) has already taken over, in
// which case the caller must leave the display alone, and not call sparkle_start().
bool sparkle_stop(void) {
    xSemaphoreTake(sparkle_lock, portMAX_DELAY);
    bool stopped = running;
    running = false;
    xSemaphoreGive(sparkle_lock);

    if (stopped)
        ESP_LOGI(TAG, "Stop sparkling");
    else
        ESP_LOGD(TAG, "The display is already in use");
    return stopped;
}


// Scroll a message past, either once or for long enough to read it again.  If we're not sparkling,
// it waits until we are.  A repeated message starts over if it's interrupted.  Begin the message
// with spaces so that it enters from the edge.
void sparkle_scroll_string(const char* string, bool repeat) {
    char* copy = strdup(string);

    xSemaphoreTake(sparkle_lock, portMAX_DELAY);
    free(pending_text);
    pending_text = copy;
    pending_repeat = repeat;
    xSemaphoreGive(sparkle_lock);
}


void sparkle_init(void) {
    sparkle_lock = xSemaphoreCreateMutex();
    xTaskCreate(sparkle_step, "sparkle", 8192*3, NULL, 0, &sparkle_task);

    ESP_LOGI(TAG, "Init success");
}
