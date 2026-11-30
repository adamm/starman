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
#include <freertos/event_groups.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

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
static TaskHandle_t sparkle_task;
static TaskHandle_t scroller_task;
static display_t display;

#define TASK_SHUTDOWN_SIGNAL 1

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

// LED brightness is linear, but our eyes are not.
#define GAMMA 2.2f

// Number of noise grid points in each direction before the noise repeats (power of two)
#define NOISE_PERIOD 256


// Return a random value between 0 and 1
static float random_unit(void) {
    return random_value_within_int(10000) / 10000.0f;
}


static float clamp(float value) {
    return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
}


// Wrap a value that has moved at most one period out of range
static float wrap(float value, float period) {
    if (value >= period)
        return value - period;
    if (value < 0.0f)
        return value + period;
    return value;
}


static float lerp(float a, float b, float amount) {
    return a + (b - a) * amount;
}


static float smoothstep(float value) {
    return value * value * (3.0f - 2.0f * value);
}


// A repeatable pseudo-random value between 0 and 1 for each point on the noise grid
static float noise_point(int32_t x, int32_t y, int32_t z) {
    uint32_t n = (uint32_t)(x & (NOISE_PERIOD - 1)) * 374761393u
               + (uint32_t)(y & (NOISE_PERIOD - 1)) * 668265263u
               + (uint32_t)(z & (NOISE_PERIOD - 1)) * 2146249080u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return (n ^ (n >> 16)) / (float)UINT32_MAX;
}


// 3D value noise: smoothly blend between random values at the surrounding 8 grid points
static float noise(float x, float y, float z) {
    int32_t ix = floorf(x);
    int32_t iy = floorf(y);
    int32_t iz = floorf(z);
    float fx = smoothstep(x - ix);
    float fy = smoothstep(y - iy);
    float fz = smoothstep(z - iz);
    float layer[2];

    for (uint8_t i = 0; i < 2; i++) {
        layer[i] = lerp(
            lerp(noise_point(ix, iy,     iz + i), noise_point(ix + 1, iy,     iz + i), fx),
            lerp(noise_point(ix, iy + 1, iz + i), noise_point(ix + 1, iy + 1, iz + i), fx),
            fy);
    }
    return lerp(layer[0], layer[1], fz);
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
    float glow = 0.12f + 0.62f * noise(x * 0.2f + shimmer.x, y * 0.2f + shimmer.y, shimmer.z);

    // ...and a bright diagonal band that regularly sweeps from the top left to bottom right.
    float distance = (x + y * 0.6f - (shimmer.sweep * 9.0f - 8.0f)) / 2.0f;
    float sweep = 0.4f * expf(-distance * distance);

    return clamp(SHIMMER_LEVEL * glow + sweep);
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


// Return the linear brightness (0 to 1) that a sparkle contributes to an LED, which is
// relative to the distance from the centre of the sparkle.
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
            float background = powf(shimmer_level(x, y), GAMMA);
            frame[y][x] = (1.0f - (1.0f - background) * (1.0f - sparkle)) * UINT16_MAX;
        }
    }
}


void sparkle_step() {
    uint32_t task_signal = 0;
    int64_t last_time = esp_timer_get_time();

    while(1) {
        // Only stop sparkling when we get a signal to stop -- see "IMPORTANT" note below
        xTaskNotifyWait(0, ULONG_MAX, &task_signal, 0);
        if (task_signal & TASK_SHUTDOWN_SIGNAL) {
            vTaskDelete(NULL);
            return; // ...probably redundant but looks proper
        }

        // Use the actual elapsed time so that the speed is independent of the frame rate.
        int64_t now = esp_timer_get_time();
        float ms = fminf((now - last_time) / 1000.0f, SPARKLE_MAX_FRAME_MS);
        last_time = now;

        shimmer_advance(ms / 1000.0f);
        for (uint8_t i = 0; i < SPARKLE_MAX_LEDS; i++) {
            sparkle_advance(&sparkles[i], ms);
        }

        sparkle_draw_frame();
        display_update_leds(&display);

        vTaskDelay(SPARKLE_RATE_MS / portTICK_RATE_MS);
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


display_t* sparkle_get_display(void) {
    return &display;
}


void sparkle_start(void) {
    ESP_LOGI(TAG, "Start sparkle thread");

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

    // DEBUG: swap commented lines to debug light orientation.
    xTaskCreate(sparkle_step, "sparkle", 8192*3, NULL, 0, &sparkle_task);
    // buttons_play_callback(debug_step);
}


void sparkle_stop(void) {
    ESP_LOGI(TAG, "Stop sparkle thread");

    // IMPORTANT: We cannot kill the sparkle_task if it's in the process of
    // running display_update_leds(&display).  This results in a deadlock
    // becuase the thread could be stopped before it has a chance to free the
    // semaphore led1642gw_lock in display.c.
    if (sparkle_task != NULL) {
        xTaskNotify(sparkle_task, TASK_SHUTDOWN_SIGNAL, eSetValueWithOverwrite);
        sparkle_task = NULL;
    }

    if (scroller_task != NULL) {
        vTaskDelete(scroller_task);
        scroller_task = NULL;
    }
}


void sparkle_scroll_step() {
    TickType_t delay = 75;
    uint32_t total_steps = display.text_width + 100;
    uint32_t steps = 0;

    while(steps++ < total_steps) {
        text_scroll(&display);
        vTaskDelay(delay / portTICK_RATE_MS);
    }

    // Keep the display object intact; only clear the text portion.
    text_clear_string(&display);
    scroller_task = NULL;
    vTaskDelete(NULL);
}



void sparkle_scroll_string(char* string) {
    text_write_string(&display, string); // Inform the user what the IP address is.
    xTaskCreate(sparkle_scroll_step, "text", 8192, NULL, 0, &scroller_task);
}