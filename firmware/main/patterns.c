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
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "config.h"
#include "display.h"
#include "gol.h"
#include "music.h"
#include "patterns_gol.h"
#include "random.h"
#include "tetris.h"
#include "text.h"

#include "patterns.h"

static const char *TAG = "starman-patterns";

// How this works:
//
// The task playing the music sends an event for each group of notes (see music.h).  A separate
// task draws the current pattern at a steady rate, so that motion is always smooth regardless
// of how the score is written.  Notes influence the motion; they don't step through it.
//
// A pattern is a function that returns how bright an LED should look.  Anything that's the same
// for every LED should be calculated once per frame instead, in the pattern's frame function.

#define PATTERNS_RATE_MS      30
#define PATTERNS_MAX_FRAME_MS 100 // Don't jump ahead further than this after a late frame
#define PATTERNS_PRIORITY     4   // Must be lower than the tasks that play music
#define PATTERNS_MAX_EVENTS   16
#define PATTERNS_MAX_NOTES    24

#define PI 3.14159265f

// Where an LED is.  Calculated once, as there are many and it's slow.
typedef struct {
    uint8_t x;
    uint8_t y;
    float dx;       // Distance from the centre of the star
    float dy;
    float radius;
    float angle;    // Clockwise from the right
    float outline;  // 0 at the centre of the star and 1 along its outline, so it's star-shaped
    float unit_x;   // Direction from the centre of the star
    float unit_y;
    float cos5;     // For five-fold symmetry, beginning from the top point of the star
    float sin5;
    int8_t border;  // Position along the PCB perimeter, or -1 when it's not on the perimeter
} led_t;

// A note that was played recently
typedef struct {
    int64_t time_us;
    float age;      // Seconds since it was played
    float pitch;    // 0 (lowest in the song) to 1 (highest)
    uint32_t id;
    bool melody;
    bool bass;
    float a, b, c, d; // For patterns to keep what they calculate each frame
} note_t;

// What the music is doing right now
typedef struct {
    music_song_t song;
    int64_t song_time_us;
    note_t notes[PATTERNS_MAX_NOTES]; // Most recent first
    uint8_t total_notes;
    uint32_t note_count;
    uint32_t chord_count;
    float hit;          // Jumps when notes are played and fades quickly; 0 to 1
    float bass;         // The same for bass notes
    float melody;       // Pitch of the melody; 0 to 1
    float melody_smooth;
    float drive;        // Always advances, but surges with each note.  Use this for motion.
    float progress;     // Through the song; 0 to 1
    float seconds;      // Since the pattern began
    int64_t now_us;     // Per esp_timer_get_time()
} state_t;

typedef struct {
    const char* name;
    void (*begin)(void);
    void (*frame)(void);
    float (*level)(const led_t* led);
} pattern_t;

static const uint8_t star_border[][2] = {
    { 1, 7 }, { 1, 8 }, { 2, 9 }, { 3, 9 }, { 4, 10 }, { 5, 11 }, { 5, 12 }, { 5, 13 }, { 5, 14 }, { 5, 15 },
    { 6, 15 }, { 7, 14 }, { 8, 13 }, { 9, 12 }, { 10, 13 }, { 11, 13 }, { 12, 14 }, { 13, 14 }, { 14, 15 }, { 15, 15 },
    { 15, 14 }, { 15, 13 }, { 14, 12 }, { 14, 11 }, { 13, 10 }, { 13, 9 }, { 12, 8 }, { 12, 7 }, { 13, 6 }, { 13, 5 },
    { 14, 4 }, { 14, 3 }, { 15, 2 }, { 15, 1 }, { 15, 0 }, { 14, 0 }, { 13, 1 }, { 12, 1 }, { 11, 2 }, { 10, 2 },
    { 9, 3 }, { 8, 2 }, { 7, 1 }, { 6, 0 }, { 5, 0 }, { 5, 1 }, { 5, 2 }, { 5, 3 }, { 5, 4 }, { 4, 5 },
    { 3, 6 }, { 2, 6 },
};

// The points and inner corners of the star, clockwise from the top
#define STAR_CENTRE_X 7.5f
#define STAR_CENTRE_Y 8.0f
#define STAR_CORNERS 10
static const float star_corners[STAR_CORNERS][2] = {
    { 7.5f, 0.6f },   { 10.1f, 5.0f },  { 15.4f, 5.2f }, { 12.2f, 9.0f }, { 15.2f, 15.4f },
    { 7.5f, 12.3f },  { -0.2f, 15.4f }, { 2.8f, 9.0f },  { -0.4f, 5.2f }, { 4.9f, 5.0f },
};

static const uint8_t question[DISPLAY_LIGHTS_HEIGHT][DISPLAY_LIGHTS_WIDTH] = {
    { 0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0 },
    { 0, 255,  10, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,  10, 255,   0 },
    { 0, 255, 255, 255, 255, 128, 128, 128, 128, 128, 255, 255, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 128, 128,  10,  10,  10, 128, 128, 255, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 128, 128,  10, 255, 255, 128, 128,  10, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 128, 128,  10, 255, 255, 128, 128,  10, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 255,  10,  10, 255, 128, 128, 128,  10, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 128, 128,  10,  10,  10, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 128, 128,  10, 255, 255, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 255,  10,  10, 255, 255, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 128, 128, 255, 255, 255, 255, 255, 255,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 128, 128,  10, 255, 255, 255, 255, 255,   0 },
    { 0, 255,  10, 255, 255, 255, 255, 255,  10,  10, 255, 255, 255, 255,  10,   0 },
    { 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,   0 },
    { 0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0 },
};

static led_t leds[DISPLAY_LIGHTS_TOTAL];
static uint16_t frame[DISPLAY_LIGHTS_HEIGHT][DISPLAY_LIGHTS_WIDTH];
static display_t display;
static state_t state;

// Guards everything above, and the current pattern
static SemaphoreHandle_t patterns_lock = NULL;
static const pattern_t* pattern = NULL;
static QueueHandle_t event_queue = NULL;
static TaskHandle_t patterns_task = NULL;


static float star_outline(float dx, float dy) {
    // Find which wedge of the star that the LED is in, and how far out it is from the centre.
    for (uint8_t i = 0; i < STAR_CORNERS; i++) {
        const float* a = star_corners[i];
        const float* b = star_corners[(i + 1) % STAR_CORNERS];
        float ax = a[0] - STAR_CENTRE_X, ay = a[1] - STAR_CENTRE_Y;
        float bx = b[0] - STAR_CENTRE_X, by = b[1] - STAR_CENTRE_Y;
        float area = ax * by - ay * bx;
        float u = (dx * by - dy * bx) / area;
        float v = (ax * dy - ay * dx) / area;

        if (u >= -0.00001f && v >= -0.00001f)
            return u + v;
    }
    return 0;
}


static void leds_init(void) {
    uint8_t total = 0;

    for (uint8_t y = 0; y < DISPLAY_LIGHTS_HEIGHT; y++) {
        for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
            if (LED_LUT[y][x] == 0 || total >= DISPLAY_LIGHTS_TOTAL)
                continue;

            led_t* led = &leds[total++];
            led->x = x;
            led->y = y;
            led->dx = x - STAR_CENTRE_X;
            led->dy = y - STAR_CENTRE_Y;
            led->radius = hypotf(led->dx, led->dy);
            led->angle = atan2f(led->dy, led->dx);
            led->outline = star_outline(led->dx, led->dy);
            led->unit_x = led->dx / (led->radius + 0.01f);
            led->unit_y = led->dy / (led->radius + 0.01f);
            led->cos5 = cosf(5.0f * (led->angle + PI / 2.0f));
            led->sin5 = sinf(5.0f * (led->angle + PI / 2.0f));

            led->border = -1;
            for (uint8_t i = 0; i < sizeof(star_border) / sizeof(star_border[0]); i++) {
                if (star_border[i][0] == y && star_border[i][1] == x)
                    led->border = i;
            }
        }
    }
}


// Runs in the task that's playing music, so never wait
static void queue_event(const music_event_t* event) {
    xQueueSend(event_queue, event, 0);
}


static float pitch_within(uint8_t note, uint8_t lowest, uint8_t highest) {
    if (highest <= lowest)
        return 0.5f;
    return anim_clamp((note - lowest) / (float)(highest - lowest));
}


static void add_chord(const music_event_t* event) {
    const music_song_t* song = &state.song;
    const music_chord_t* chord = &event->chord;
    uint8_t top = 0, bottom = UINT8_MAX;

    for (uint8_t i = 0; i < chord->total; i++) {
        if (chord->notes[i] > top)
            top = chord->notes[i];
        if (chord->notes[i] < bottom)
            bottom = chord->notes[i];
    }

    state.chord_count++;
    state.hit = fminf(1.0f, state.hit * 0.4f + 0.55f + 0.15f * chord->total);
    if (bottom < song->median && (chord->total > 1 || bottom + 3 < song->median))
        state.bass = 1.0f;
    if (top >= song->median || chord->total == 1)
        state.melody = pitch_within(top, song->melody_lowest, song->melody_highest);

    for (uint8_t i = 0; i < chord->total; i++) {
        uint8_t value = chord->notes[i];
        bool duplicate = false;
        for (uint8_t j = 0; j < i; j++) {
            if (chord->notes[j] == value)
                duplicate = true;
        }
        if (duplicate)
            continue;

        memmove(&state.notes[1], &state.notes[0], sizeof(note_t) * (PATTERNS_MAX_NOTES - 1));
        state.notes[0] = (note_t) {
            .time_us = event->time_us,
            .pitch = pitch_within(value, song->lowest, song->highest),
            .id = state.note_count++,
            .melody = (value == top),
            .bass = (value == bottom && value < song->median),
        };
        if (state.total_notes < PATTERNS_MAX_NOTES)
            state.total_notes++;
    }
}


// Bring the state up to date with the music
static void state_advance(float seconds, int64_t now_us) {
    music_event_t event;

    state.hit *= expf(-seconds / 0.16f);
    state.bass *= expf(-seconds / 0.26f);
    state.melody_smooth += (state.melody - state.melody_smooth) * (1.0f - expf(-seconds / 0.06f));

    while (xQueueReceive(event_queue, &event, 0) == pdTRUE) {
        if (event.type == MUSIC_EVENT_START) {
            state.song = event.song;
            state.song_time_us = event.time_us;
        }
        else if (event.type == MUSIC_EVENT_CHORD) {
            add_chord(&event);
        }
    }

    state.seconds += seconds;
    state.now_us = now_us;
    state.drive += seconds * (0.55f + 1.5f * state.hit);

    if (state.song.duration_ms > 0) {
        float ms = (now_us - state.song_time_us) / 1000.0f + state.song.start_ms;
        state.progress = anim_clamp(ms / state.song.duration_ms);
    }

    for (uint8_t i = 0; i < state.total_notes; i++) {
        state.notes[i].age = (now_us - state.notes[i].time_us) / 1000000.0f;
    }
}


static void draw_frame(void) {
    if (pattern->frame != NULL)
        pattern->frame();

    for (uint8_t i = 0; i < DISPLAY_LIGHTS_TOTAL; i++) {
        frame[leds[i].y][leds[i].x] = anim_gamma(pattern->level(&leds[i]));
    }
}


static void patterns_step(void* arg) {
    int64_t last_time = 0;
    TickType_t last_wake = xTaskGetTickCount();

    while (1) {
        bool drawn = false;

        xSemaphoreTake(patterns_lock, portMAX_DELAY);
        if (pattern != NULL) {
            // Use the actual elapsed time so that the speed is independent of the frame rate.
            int64_t now = esp_timer_get_time();
            float ms = fminf((now - last_time) / 1000.0f, PATTERNS_MAX_FRAME_MS);
            last_time = now;

            state_advance(ms / 1000.0f, now);
            draw_frame();
            ESP_LOGD(TAG, "Frame took %lld us", esp_timer_get_time() - now);

            display_update_leds(&display);
            drawn = true;
        }
        xSemaphoreGive(patterns_lock);

        if (!drawn) {
            // Sleep until a pattern begins
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            last_time = esp_timer_get_time();
            last_wake = xTaskGetTickCount();
        }
        else if (xTaskDelayUntil(&last_wake, PATTERNS_RATE_MS / portTICK_PERIOD_MS) == pdFALSE) {
            // We're running late, but always let the other tasks run.
            vTaskDelay(1);
            last_wake = xTaskGetTickCount();
        }
    }
}


static void patterns_begin(const pattern_t* next) {
    ESP_LOGI(TAG, "Begin %s pattern", next->name);

    xSemaphoreTake(patterns_lock, portMAX_DELAY);

    display_reset(&display);
    display.background16 = frame;
    memset(&state, 0, sizeof(state));
    state.melody = state.melody_smooth = 0.5f;
    xQueueReset(event_queue);

    pattern = next;
    if (pattern->begin != NULL)
        pattern->begin();

    xSemaphoreGive(patterns_lock);

    music_event_callback(queue_event);
    xTaskNotifyGive(patterns_task);
}


// Once this returns, nothing more will be drawn until the next pattern begins.
void patterns_stop(void) {
    music_event_callback(NULL);

    xSemaphoreTake(patterns_lock, portMAX_DELAY);
    pattern = NULL;
    xSemaphoreGive(patterns_lock);
}


void patterns_init(void) {
    leds_init();

    patterns_lock = xSemaphoreCreateMutex();
    event_queue = xQueueCreate(PATTERNS_MAX_EVENTS, sizeof(music_event_t));
    xTaskCreate(patterns_step, "patterns", 8192, NULL, PATTERNS_PRIORITY, &patterns_task);

    ESP_LOGI(TAG, "Init success");
}


// BARS: A spectrum with low notes in the middle and high notes out toward the arms.  The bars
// jump with each note and then fall.

static float bars_top[DISPLAY_LIGHTS_WIDTH];
static float bars_height[DISPLAY_LIGHTS_WIDTH];

static void bars_frame(void) {
    for (uint8_t i = 0; i < state.total_notes; i++) {
        note_t* note = &state.notes[i];
        note->a = note->age > 1.4f ? 0 : 1.02f * expf(-note->age / 0.42f);
    }

    for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
        float position = fabsf(x - 7.5f) / 7.5f;
        float height = 0.14f + 0.05f * sinf(x + state.seconds * 2.0f);

        for (uint8_t i = 0; i < state.total_notes; i++) {
            const note_t* note = &state.notes[i];
            if (note->a > height)
                height = fmaxf(height, note->a * anim_gauss((position - note->pitch) / 0.26f));
        }
        bars_height[x] = height;
        bars_top[x] = 13.6f - height * 12.2f;
    }
}

static float bars_level(const led_t* led) {
    float below = led->y - bars_top[led->x];

    return 0.06f
        + anim_fade(-0.7f, 0.7f, below) * (0.22f + 0.30f * anim_clamp((15 - led->y) / 14.0f))
        + 0.8f * anim_gauss(below / 0.75f) * anim_clamp(bars_height[led->x] * 1.5f);
}

static const pattern_t bars = { "BARS", NULL, bars_frame, bars_level };

void patterns_bars(void) {
    patterns_begin(&bars);
}


// BEACON: A two-armed beam that sweeps around, faster with each note.

static float beacon_level(const led_t* led) {
    float beam = 0.5f + 0.5f * cosf(2.0f * (led->angle - state.drive * 3.4f));
    beam = beam * beam * beam * beam;

    return 0.05f
        + beam * (0.42f + 0.5f * state.hit) * anim_fade(0, 1.2f, led->radius)
        + 0.65f * state.hit * anim_gauss(led->radius / 1.8f)
        + 0.5f * state.hit * anim_gauss((led->outline - 1.0f) / 0.14f) * beam;
}

static const pattern_t beacon = { "BEACON", NULL, NULL, beacon_level };

void patterns_beacon(void) {
    patterns_begin(&beacon);
}


// BUMP: A question block that jumps with each note, and sends a ring out to the points.

static float bump_offset;

static void bump_frame(void) {
    bump_offset = 0;
    if (state.total_notes > 0 && state.notes[0].age < 0.26f)
        bump_offset = fmaxf(0, 3.0f * sinf(PI * state.notes[0].age / 0.26f));

    for (uint8_t i = 0; i < state.total_notes; i++) {
        note_t* note = &state.notes[i];
        note->a = note->age < 0.7f ? expf(-note->age * 1.8f) : 0; // Brightness
        note->b = note->age * 2.1f; // Size
    }
}

static float bump_question(uint8_t x, int8_t y) {
    if (y < 1 || y >= DISPLAY_LIGHTS_HEIGHT)
        return 0;
    return question[y][x] / 255.0f;
}

static float bump_level(const led_t* led) {
    float y = led->y + bump_offset;
    int8_t row = y;
    float block = anim_lerp(bump_question(led->x, row), bump_question(led->x, row + 1), y - row);
    float level = block > 0 ? 0.05f + (0.50f + 0.22f * state.hit) * powf(block, 0.9f) : 0.05f;

    for (uint8_t i = 0; i < state.total_notes; i++) {
        const note_t* note = &state.notes[i];
        if (note->a > level)
            level = fmaxf(level, note->a * anim_gauss((led->outline - note->b) / 0.13f));
    }
    return level;
}

static const pattern_t bump = { "BUMP", NULL, bump_frame, bump_level };

void patterns_bump(void) {
    patterns_begin(&bump);
}


// CHECKERS: A checkerboard that turns and zooms.  Each note kicks it around.

static float checkers_cos, checkers_sin;

static void checkers_frame(void) {
    float angle = state.drive * 0.55f;
    float zoom = 0.62f * (1.0f - 0.22f * state.hit) * 1.35f;

    checkers_cos = cosf(angle) * zoom;
    checkers_sin = sinf(angle) * zoom;
}

static float checkers_level(const led_t* led) {
    float u = led->dx * checkers_cos - led->dy * checkers_sin;
    float v = led->dx * checkers_sin + led->dy * checkers_cos;

    return 0.07f
        + (0.42f + 0.4f * state.hit) * anim_fade(-0.12f, 0.42f, sinf(u) * sinf(v))
            * (1.0f - 0.25f * led->outline)
        + 0.2f * state.hit * anim_gauss((led->outline - 1.0f) / 0.2f);
}

static const pattern_t checkers = { "CHECKERS", NULL, checkers_frame, checkers_level };

void patterns_checkers(void) {
    patterns_begin(&checkers);
}


// Squares in a turning checkerboard, from 0 (dark) to 1 (lit), with soft edges
static float checker(float u, float v) {
    return anim_fade(-0.15f, 0.15f, sinf(u) * sinf(v));
}


// ROTOZOOM: The classic demoscene rotozoomer.  The checkerboard turns about a point that drifts,
// scrolls, and slowly zooms between big squares and small.  Notes kick the spin and beats pop the zoom.

static float rotozoom_cos, rotozoom_sin, rotozoom_x, rotozoom_y, rotozoom_u, rotozoom_v;

static void rotozoom_frame(void) {
    float t = state.seconds;
    float angle = state.drive * 0.4f + 0.8f * sinf(t * 0.21f);
    float zoom = 0.58f * expf(0.5f * sinf(t * 0.37f)) * (1.0f - 0.18f * state.hit) * 1.35f;

    rotozoom_cos = cosf(angle) * zoom;
    rotozoom_sin = sinf(angle) * zoom;
    rotozoom_x = 2.5f * sinf(t * 0.29f);
    rotozoom_y = 2.0f * sinf(t * 0.43f + 1.0f);
    rotozoom_u = t * 0.9f;
    rotozoom_v = 1.5f * sinf(t * 0.13f);
}

static float rotozoom_level(const led_t* led) {
    float dx = led->dx - rotozoom_x, dy = led->dy - rotozoom_y;
    float u = dx * rotozoom_cos - dy * rotozoom_sin + rotozoom_u;
    float v = dx * rotozoom_sin + dy * rotozoom_cos + rotozoom_v;

    return 0.06f + (0.45f + 0.4f * state.hit) * checker(u, v);
}

static const pattern_t rotozoom = { "ROTOZOOM", NULL, rotozoom_frame, rotozoom_level };

void patterns_rotozoom(void) {
    patterns_begin(&rotozoom);
}


// CHECKER TUNNEL: The checkerboard wrapped into a tunnel shaped like the star, flying inward.
// Depth is 1 / distance from the centre, measured along the star's outline, and the far end
// fades into the dark centre where the squares would be too small to see.  Notes speed it up.

#define CHECKER_TUNNEL_SIDES 10 // Squares around the tunnel; must be even for the seam to match

static float checker_tunnel_turn, checker_tunnel_twist;

static void checker_tunnel_frame(void) {
    checker_tunnel_turn = state.drive * 0.25f + 0.6f * sinf(state.seconds * 0.3f);
    checker_tunnel_twist = 0.35f * sinf(state.seconds * 0.23f);
}

static float checker_tunnel_level(const led_t* led) {
    float depth = 1.5f / (led->outline + 0.1f);
    float u = (depth + state.drive * 1.2f) * PI;
    float v = ((led->angle + checker_tunnel_turn) / (2.0f * PI) * CHECKER_TUNNEL_SIDES
        + depth * checker_tunnel_twist) * PI;

    return 0.04f + ((0.5f + 0.4f * state.hit) * checker(u, v) + 0.15f * state.hit)
        * anim_fade(0.15f, 0.75f, led->outline);
}

static const pattern_t checker_tunnel = { "CHECKER_TUNNEL", NULL, checker_tunnel_frame, checker_tunnel_level };

void patterns_checker_tunnel(void) {
    patterns_begin(&checker_tunnel);
}


// CHEST: A treasure chest, seen from the side, with a rounded lid.  The lid is hinged at the left of
// the box, and opens slowly as the song plays.  Light pours out of the chest as it opens.

#define CHEST_LEFT        4.5f   // The box.  Its edges are between LEDs.
#define CHEST_RIGHT       12.5f
#define CHEST_TOP         9.5f   // Where the lid meets the box
#define CHEST_BOTTOM      13.5f
#define CHEST_HINGE_X     (CHEST_LEFT + 0.5f) // The lid turns about the LED at its bottom left
#define CHEST_HINGE_Y     (CHEST_TOP - 0.5f)
#define CHEST_LID_HEIGHT  3.0f
#define CHEST_OPEN_FROM   0.06f  // How far through the song that the lid begins to open,
#define CHEST_OPEN_BY     0.80f  // and when it's fully open
#define CHEST_OPEN_ANGLE  (PI * 0.47f)
#define CHEST_FILL        0.30f
#define CHEST_EDGE        0.75f

static float chest_cos, chest_sin, chest_glow;

static void chest_frame(void) {
    float open = anim_fade(CHEST_OPEN_FROM, CHEST_OPEN_BY, state.progress);
    chest_cos = cosf(CHEST_OPEN_ANGLE * open);
    chest_sin = sinf(CHEST_OPEN_ANGLE * open);
    chest_glow = (0.42f + 0.2f * state.hit) * anim_fade(0.05f, 0.5f, open);
}

// How a part of the chest is lit, from how far an LED is outside of it (negative is inside): its
// edges are bright, and it's dimmer inside.
static float chest_shade(float distance) {
    return anim_clamp(0.5f - distance) * anim_lerp(CHEST_FILL, CHEST_EDGE, anim_clamp(distance + 1.5f));
}

static float chest_level(const led_t* led) {
    float box = fmaxf(fmaxf(CHEST_LEFT - led->x, led->x - CHEST_RIGHT), fmaxf(CHEST_TOP - led->y, led->y - CHEST_BOTTOM));
    if (box < 0.5f)
        return chest_shade(box);

    // Turn the LED back about the hinge, to find where it is on the closed lid: half of an ellipse.
    // The distance is approximate, but close enough near its edge.
    float dx = led->x - CHEST_HINGE_X, dy = led->y - CHEST_HINGE_Y;
    float half = (CHEST_RIGHT - CHEST_LEFT) / 2.0f;
    float x = (dx * chest_cos - dy * chest_sin + CHEST_HINGE_X - CHEST_LEFT - half) / half;
    float y = (dx * chest_sin + dy * chest_cos + CHEST_HINGE_Y - CHEST_TOP) / CHEST_LID_HEIGHT;
    float k0 = sqrtf(x * x + y * y);
    float k1 = sqrtf(x * x / (half * half) + y * y / (CHEST_LID_HEIGHT * CHEST_LID_HEIGHT)) + 0.0001f;
    float lid = fmaxf(k0 * (k0 - 1.0f) / k1, y * CHEST_LID_HEIGHT);

    // The light from inside rises from the open box, and spreads as it rises.
    float glow = 0;
    float above = CHEST_TOP - led->y;
    if (above > 0 && chest_glow > 0) {
        glow = chest_glow * anim_gauss((led->x - (CHEST_LEFT + half)) / (2.0f + 0.3f * above)) * expf(-above / 5.0f)
            * (0.8f + 0.2f * anim_noise(led->x * 0.6f, led->y * 0.5f + state.seconds * 2.0f, state.seconds));
    }

    return anim_lerp(glow, chest_shade(lid), anim_clamp(0.5f - lid));
}

static const pattern_t chest = { "CHEST", NULL, chest_frame, chest_level };

void patterns_chest(void) {
    patterns_begin(&chest);
}


// COMETS: Shooting stars over moving ground.  Each melody note is a star; higher notes fly higher.
// They're kept in separate lanes, as otherwise they blur together.  The ground streams past below,
// and bass notes shape it as it arrives.

#define COMETS_MAX          8
#define COMETS_LANES        4
#define COMETS_LANE_FIRST   -5.8f // Position of the highest lane, relative to the centre of the star
#define COMETS_LANE_GAP     3.1f
#define COMETS_SPEED        25.0f // LEDs per second
#define COMETS_SECONDS      0.95f // Time for a star to cross and its tail to clear
#define COMETS_MIN_US       130000 // Time between stars
#define COMETS_LANE_WAIT_US 420000 // Time between stars in the same lane
#define COMETS_ALONG        0.92199f // Direction of travel: 0.42 down for each 1 left
#define COMETS_DOWN         0.38724f

#define GROUND_ROW          11.0f
#define GROUND_SPEED        10.0f
#define GROUND_POST_GAP     6.5f
#define GROUND_MAX_FEATURES 4
#define GROUND_EDGE         21.0f // Where hills and divots are added, which must be out of view
#define GROUND_FEATURE_GAP  14.0f
#define GROUND_HEIGHT       1.45f
#define GROUND_WIDTH        3.0f

typedef struct {
    int64_t time_us;
    float travelled;
    uint8_t lane;
} comet_t;

// A hill (or if it's negative, a divot) in the ground
typedef struct {
    float position;
    float height;
} ground_feature_t;

static comet_t comets_stars[COMETS_MAX];
static uint8_t comets_total;
static uint32_t comets_next_note;
static int64_t comets_last_us;
static int64_t comets_lane_us[COMETS_LANES];

static ground_feature_t ground_features[GROUND_MAX_FEATURES];
static uint8_t ground_total;
static float ground_last_position;
static float ground_last_pitch;
static bool ground_last_hill;
static float ground_top[DISPLAY_LIGHTS_WIDTH];
static float ground_line[DISPLAY_LIGHTS_WIDTH];
static float ground_post[DISPLAY_LIGHTS_WIDTH];

static void comets_begin(void) {
    comets_total = 0;
    comets_next_note = 0;
    comets_last_us = 0;
    memset(comets_lane_us, 0, sizeof(comets_lane_us));

    ground_total = 0;
    ground_last_position = -GROUND_FEATURE_GAP;
    ground_last_pitch = -1.0f;
    ground_last_hill = false;
}

// Begin a star in the free lane that's closest to the pitch of the melody
static void comets_add_star(const note_t* note) {
    if (comets_total >= COMETS_MAX || (comets_last_us != 0 && note->time_us - comets_last_us < COMETS_MIN_US))
        return;

    float pitch = anim_clamp((state.melody - 0.5f) * 1.15f + 0.5f);
    int8_t wanted = floorf((1.0f - pitch) * (COMETS_LANES - 1) + 0.5f);
    int8_t best = -1;
    for (int8_t lane = 0; lane < COMETS_LANES; lane++) {
        if (comets_lane_us[lane] != 0 && note->time_us - comets_lane_us[lane] < COMETS_LANE_WAIT_US)
            continue;
        if (best < 0 || abs(lane - wanted) < abs(best - wanted))
            best = lane;
    }
    if (best < 0)
        return;

    comets_last_us = note->time_us;
    comets_lane_us[best] = note->time_us;
    comets_stars[comets_total++] = (comet_t) { .time_us = note->time_us, .lane = best };
}

// Add a hill if the bass is rising, or a divot if it's falling
static void ground_add_feature(float pitch, float position) {
    if (position - ground_last_position < GROUND_FEATURE_GAP || ground_total >= GROUND_MAX_FEATURES)
        return;

    bool hill = pitch > ground_last_pitch;
    if (ground_last_pitch < 0 || pitch == ground_last_pitch)
        hill = !ground_last_hill;

    ground_last_position = position;
    ground_last_pitch = pitch;
    ground_last_hill = hill;
    ground_features[ground_total++] = (ground_feature_t) {
        .position = position,
        .height = hill ? GROUND_HEIGHT : -GROUND_HEIGHT,
    };
}

static void comets_frame(void) {
    float scroll = state.drive * GROUND_SPEED;
    int64_t now_us = state.now_us;
    uint8_t kept = 0;

    // Forget what has gone past.
    for (uint8_t i = 0; i < comets_total; i++) {
        if (now_us - comets_stars[i].time_us < (int64_t)(COMETS_SECONDS * 1000000))
            comets_stars[kept++] = comets_stars[i];
    }
    comets_total = kept;

    kept = 0;
    for (uint8_t i = 0; i < ground_total; i++) {
        if (ground_features[i].position > scroll - GROUND_WIDTH * 3.0f)
            ground_features[kept++] = ground_features[i];
    }
    ground_total = kept;

    for (int8_t i = state.total_notes - 1; i >= 0; i--) {
        const note_t* note = &state.notes[i];
        if (note->id < comets_next_note)
            continue;
        comets_next_note = note->id + 1;

        if (note->melody)
            comets_add_star(note);
        if (note->bass)
            ground_add_feature(note->pitch, scroll + GROUND_EDGE);
    }

    for (uint8_t i = 0; i < comets_total; i++) {
        comets_stars[i].travelled = (now_us - comets_stars[i].time_us) / 1000000.0f * COMETS_SPEED;
    }

    for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
        float position = x + scroll;
        float turns = position / GROUND_POST_GAP;
        float dash = 0.5f + 0.5f * cosf(2.0f * PI * turns);

        ground_top[x] = GROUND_ROW;
        for (uint8_t i = 0; i < ground_total; i++) {
            const ground_feature_t* feature = &ground_features[i];
            ground_top[x] -= feature->height * anim_gauss((position - feature->position) / GROUND_WIDTH);
        }
        ground_line[x] = 0.46f + 0.26f * dash * dash;
        ground_post[x] = 0.5f * anim_gauss((turns - floorf(turns) - 0.5f) * GROUND_POST_GAP / 0.8f);
    }
}

static float comets_sky(const led_t* led) {
    float along = led->dx * COMETS_ALONG - led->dy * COMETS_DOWN;
    float across = led->dx * COMETS_DOWN + led->dy * COMETS_ALONG;
    float level = 0.06f;

    for (uint8_t i = 0; i < comets_total; i++) {
        const comet_t* star = &comets_stars[i];
        float offset = across - (COMETS_LANE_FIRST + star->lane * COMETS_LANE_GAP);
        float behind = along - 9.5f + star->travelled; // Distance behind the head
        if (fabsf(offset) > 2.0f || behind < -1.4f)
            continue;

        float width = behind > 0 ? fmaxf(0.5f, 0.82f - 0.06f * behind) : 0.82f;
        float spread = anim_gauss(offset / width);
        if (spread <= level)
            continue;

        float shape = anim_gauss(behind);
        if (behind > 0)
            shape = fmaxf(shape, 0.8f * expf(-behind / 2.8f));
        level = fmaxf(level, shape * spread);
    }
    return level;
}

static float comets_level(const led_t* led) {
    float depth = led->y - ground_top[led->x];
    float ground = anim_fade(-0.5f, 0.3f, depth);
    float level = ground < 1.0f ? anim_lerp(comets_sky(led), 0.05f, ground) : 0.05f;

    level = fmaxf(level, anim_gauss(depth / 0.6f) * ground_line[led->x]);
    if (depth > 0) {
        level = fmaxf(level, 0.16f * anim_fade(0, 1.0f, depth));
        level = fmaxf(level, ground_post[led->x] * anim_fade(0, 0.6f, depth));
    }
    return level;
}

static const pattern_t comets = { "COMETS", comets_begin, comets_frame, comets_level };

void patterns_comets(void) {
    patterns_begin(&comets);
}


// DRAIN: Spiral arms that wind inward as the song plays, until only an ember is left.

static float drain_size, drain_turn;

static void drain_frame(void) {
    float amount = state.progress * state.progress;

    drain_size = 1.15f - 0.95f * amount;
    drain_turn = state.drive * 4.0f + amount * 9.0f;
}

static float drain_level(const led_t* led) {
    float edge = led->outline - drain_size;
    float inside = anim_fade(0.18f, -0.12f, edge);
    float arms = 0;

    if (inside > 0)
        arms = powf(0.5f + 0.5f * cosf(3.0f * led->angle + led->radius * 0.75f + drain_turn), 1.8f);

    return 0.03f
        + inside * (0.08f + (0.55f + 0.35f * state.hit) * arms)
        + 0.5f * state.hit * anim_gauss(edge / 0.12f)
        + 0.55f * state.progress * anim_gauss(led->radius / 1.6f);
}

static const pattern_t drain = { "DRAIN", NULL, drain_frame, drain_level };

void patterns_drain(void) {
    patterns_begin(&drain);
}


// EMBERS: Coals that breathe with each note, and slowly go dark behind the game over text.

#define EMBERS_TEXT_SCROLL_SECONDS 0.1f

static float embers_text_next;

static void embers_begin(void) {
    text_write_string(&display, "  GAME OVER");
    display.text_transparent = true;
    display.text_brightness = UINT16_MAX;
    embers_text_next = EMBERS_TEXT_SCROLL_SECONDS;
}

static void embers_frame(void) {
    if (state.seconds >= embers_text_next) {
        text_scroll(&display);
        embers_text_next += EMBERS_TEXT_SCROLL_SECONDS;
    }
}

static float embers_level(const led_t* led) {
    float coal = anim_noise(led->x * 0.45f, led->y * 0.4f + state.seconds * 0.5f, state.seconds * 0.35f);
    float spark = anim_noise(led->x * 0.9f, led->y * 0.9f + state.seconds * 1.4f, state.seconds * 0.8f);

    return 0.03f + (1.0f - 0.6f * state.progress)
        * ((0.62f + 0.5f * state.hit) * powf(coal, 1.3f) + 0.75f * anim_fade(0.55f, 0.85f, spark))
        * (0.4f + 0.6f * led->y / 15.0f);
}

static const pattern_t embers = { "EMBERS", embers_begin, embers_frame, embers_level };

void patterns_embers(void) {
    patterns_begin(&embers);
}


// FALLING STARS: Only the shooting stars from COMETS, without the ground, behind the game over text.

static void falling_stars_begin(void) {
    comets_begin();
    embers_begin();
}

static void falling_stars_frame(void) {
    comets_frame();
    embers_frame();
}

static const pattern_t falling_stars = { "FALLING STARS", falling_stars_begin, falling_stars_frame, comets_sky };

void patterns_falling_stars(void) {
    patterns_begin(&falling_stars);
}


// FIRE: Flames that leap with each note.

static float fire_time, fire_heat;

static void fire_frame(void) {
    fire_time = state.drive * 0.75f + state.seconds * 0.45f;
    fire_heat = 0.80f + 0.38f * state.hit + 0.16f * state.bass;
}

static float fire_level(const led_t* led) {
    float x = led->x, y = led->y;
    float flames = anim_noise(x * 0.38f, y * 0.30f + fire_time * 2.6f, fire_time * 0.7f) * 0.70f
                 + anim_noise(x * 0.80f, y * 0.60f + fire_time * 4.2f, fire_time) * 0.35f;

    return 0.10f
        + flames * (0.40f + y / 15.0f * 0.75f) * fire_heat
        - (15.0f - y) * (0.030f - 0.016f * state.hit);
}

static const pattern_t fire = { "FIRE", NULL, fire_frame, fire_level };

void patterns_fire(void) {
    patterns_begin(&fire);
}


// FIREWORKS: Each note is a burst, with sparks that slow, droop, and fade.

static void fireworks_frame(void) {
    for (uint8_t i = 0; i < state.total_notes; i++) {
        note_t* note = &state.notes[i];
        float size = (1.0f - expf(-note->age * 3.4f)) * (note->melody ? 1.0f : 0.65f);
        float random_x = anim_hash(note->id, 20, 16) / 4294967296.0f;
        float random_y = anim_hash(note->id, 37, 21) / 4294967296.0f;

        note->a = 3.0f + random_x * 9.0f; // Position
        note->b = 10.5f - note->pitch * 6.5f + random_y * 1.5f + note->age * note->age * 1.8f;
        note->c = 0.4f + 5.2f * size; // Radius
        note->d = note->age > 1.3f ? 0 : expf(-note->age * 1.9f); // Brightness
    }
}

static float fireworks_level(const led_t* led) {
    float level = 0.05f;

    for (uint8_t i = 0; i < state.total_notes; i++) {
        const note_t* note = &state.notes[i];
        if (note->d == 0)
            continue;

        float dx = led->x - note->a;
        float dy = led->y - note->b;
        float reach = note->c + 2.85f; // Beyond this there's nothing to see
        if (reach < 4.8f && note->age < 0.4f)
            reach = 4.8f; // ...except for the initial flash
        float squared = dx * dx + dy * dy;
        if (squared > reach * reach)
            continue;

        float distance = sqrtf(squared);
        float ring = note->d * 1.45f * anim_gauss((distance - note->c) / 0.95f);
        if (ring > level) {
            float arms = 0.55f + 0.45f * cosf(atan2f(dy, dx) * 7.0f + note->id);
            level = fmaxf(level, ring * arms);
        }
        if (note->age < 0.4f)
            level = fmaxf(level, 0.9f * expf(-note->age * 9.0f) * anim_gauss(distance / 1.6f));
        if (distance < note->c)
            level = fmaxf(level, note->d * 0.22f * anim_fade(note->c, 0, distance));
    }
    return level;
}

static const pattern_t fireworks = { "FIREWORKS", NULL, fireworks_frame, fireworks_level };

void patterns_fireworks(void) {
    patterns_begin(&fireworks);
}


// FLARE: Rays that surge out from the centre with each note, as lights chase around the outline.

static float flare_time;

static void flare_frame(void) {
    flare_time = state.drive * 0.9f + state.seconds * 0.35f;
}

static float flare_level(const led_t* led) {
    float rays = anim_noise(led->unit_x * 2.2f + 9.0f, led->unit_y * 2.2f + 9.0f, led->radius * 0.42f - flare_time * 1.9f + 50.0f);
    float level = 0.80f - 0.15f * (1.0f - state.hit) - led->radius * 0.082f
        + (rays - 0.5f) * (0.38f + led->radius * 0.1f);

    if (led->border >= 0) {
        float chase = led->border * 4 / (float)(sizeof(star_border) / sizeof(star_border[0])) - state.drive * 0.9f;
        chase -= floorf(chase);
        level = fmaxf(level * 0.55f, chase * chase * chase * (0.7f + 0.3f * state.hit));
    }
    return level;
}

static const pattern_t flare = { "FLARE", NULL, flare_frame, flare_level };

void patterns_flare(void) {
    patterns_begin(&flare);
}


// GAME OF LIFE: Each group of notes is a generation, and cells fade as they die.

static float gol_levels[DISPLAY_LIGHTS_HEIGHT][DISPLAY_LIGHTS_WIDTH];
static uint8_t gol_alive[DISPLAY_LIGHTS_HEIGHT][DISPLAY_LIGHTS_WIDTH];
static uint32_t gol_generation;
static float gol_seconds;

static void gol_begin(const uint8_t grid[GOL_GRID_HEIGHT][GOL_GRID_WIDTH]) {
    memcpy(display.grid, grid, GOL_GRID_TOTAL_AREA);
    memset(gol_levels, 0, sizeof(gol_levels));
    memset(gol_alive, 0, sizeof(gol_alive));
    gol_generation = 0;
    gol_seconds = 0;
}

static void gol_frame(void) {
    float fade = expf(-(state.seconds - gol_seconds) / 0.12f);
    gol_seconds = state.seconds;

    if (gol_generation != state.chord_count) {
        gol_generation = state.chord_count;
        gol_next_generation(&display);

        // The generation is drawn to the overlay, which would hide the fading.
        memcpy(gol_alive, display.overlay, sizeof(gol_alive));
        memset(display.overlay, 0, sizeof(display.overlay));
    }

    for (uint8_t y = 0; y < DISPLAY_LIGHTS_HEIGHT; y++) {
        for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
            gol_levels[y][x] = gol_alive[y][x] ? 0.9f : gol_levels[y][x] * fade;
        }
    }
}

static float gol_level(const led_t* led) {
    return gol_levels[led->y][led->x];
}

#define GOL_PATTERN(name, title) \
    static void name##_begin(void) { gol_begin(name); } \
    static const pattern_t name##_pattern = { title, name##_begin, gol_frame, gol_level }; \
    void patterns_##name(void) { patterns_begin(&name##_pattern); }

GOL_PATTERN(gol_cross_2, "GOL_CROSS_2")
GOL_PATTERN(gol_four_blinkers_four_blocks, "GOL_FOUR_BLINKERS_FOUR_BLOCKS")
GOL_PATTERN(gol_galaxy, "GOL_GALAXY")
GOL_PATTERN(gol_pentadecathlon, "GOL_PENTADECATHLON")
GOL_PATTERN(gol_sprinkles, "GOL_SPRINKLES") // Like sparkles, but 1x3 and 3x1 beacons


// GROW: A star that swells with each note.  Higher notes make it larger.

static float grow_size;

static void grow_frame(void) {
    grow_size = 0.28f + 0.72f * state.melody_smooth + 0.14f * state.hit;
}

static float grow_level(const led_t* led) {
    float edge = led->outline - grow_size;

    return 0.05f
        + 0.45f * anim_fade(0.1f, -0.1f, edge) * (0.65f + 0.35f * state.hit)
        + 0.95f * anim_gauss(edge / 0.11f) * (0.5f + 0.5f * state.hit)
        + 0.16f * state.hit * anim_fade(-0.1f, 0.4f, edge);
}

static const pattern_t grow = { "GROW", NULL, grow_frame, grow_level };

void patterns_grow(void) {
    patterns_begin(&grow);
}


// ITEM: An item rises from the bottom of the dark star, and glints: a rupee, a heart, or a bomb.
// Each is about half as tall as the star.

#define ITEM_KINDS     3
#define ITEM_ROWS      11
#define ITEM_TOP       2      // Display row of the top of the item, once it's risen
#define ITEM_RISEN_BY  0.36f  // How far through the song that it's risen
#define ITEM_GLINT     0.15f  // Seconds after it's risen that the glint begins
#define ITEM_FUSE_X    9      // Where the bomb's fuse sparks
#define ITEM_FUSE_ROW  1

// In tenths of full brightness, or # for full
static const char* const item_shapes[ITEM_KINDS][ITEM_ROWS] = {
    {   // Rupee
        ".......77.......",
        "......7557......",
        ".....735537.....",
        "....73####37....",
        "....73####37....",
        "....73####37....",
        "....73####37....",
        "....73####37....",
        ".....735537.....",
        "......7557......",
        ".......77.......",
    },
    {   // Heart
        "................",
        "................",
        "................",
        "....888..888....",
        "...8#88888888...",
        "...8#88888888...",
        "...8888888888...",
        "....88888888....",
        ".....888888.....",
        "......8888......",
        ".......88.......",
    },
    {   // Bomb, with its fuse
        "................",
        "................",
        ".........5......",
        ".......66.......",
        "......5555......",
        ".....#65555.....",
        "....8#555554....",
        "....65555544....",
        "....55555444....",
        ".....554444.....",
        "......4444......",
    },
};

static uint8_t item_kind;
static float item_offset;  // Rows below where it rests
static float item_glint;   // Where the glint is, along the diagonal
static float item_spark;

static void item_begin(void) {
    item_kind = random_value_within_int(ITEM_KINDS) % ITEM_KINDS;
}

static void item_frame(void) {
    float risen = anim_clamp(state.progress / ITEM_RISEN_BY);
    risen = 1.0f - (1.0f - risen) * (1.0f - risen) * (1.0f - risen);
    item_offset = (1.0f - risen) * (DISPLAY_LIGHTS_HEIGHT - ITEM_TOP);

    // Seconds since it rose, from how far through the song it is
    float since = (state.progress - ITEM_RISEN_BY) * state.song.duration_ms / 1000.0f - ITEM_GLINT;
    item_glint = since < 0 ? -100.0f : since * 36.0f - 3.0f;

    item_spark = 0.75f + 0.25f * sinf(state.seconds * 41.0f) * sinf(state.seconds * 17.0f);
}

static float item_cell(int8_t row, uint8_t x) {
    if (row < 0 || row >= ITEM_ROWS)
        return 0;
    char cell = item_shapes[item_kind][row][x];
    return cell == '#' ? 1.0f : cell == '.' ? 0 : (cell - '0') / 10.0f;
}

static float item_level(const led_t* led) {
    float y = led->y - ITEM_TOP - item_offset;
    int8_t row = floorf(y);
    float level = anim_lerp(item_cell(row, led->x), item_cell(row + 1, led->x), y - row);

    if (level > 0)
        level = anim_clamp(level + 0.12f * state.hit + 0.6f * anim_gauss((led->x + y - item_glint) / 1.3f));

    if (item_kind == 2) {
        float dx = led->x - ITEM_FUSE_X, dy = y - ITEM_FUSE_ROW;
        level = fmaxf(level, item_spark * anim_gauss(sqrtf(dx * dx + dy * dy) / 0.75f));
    }
    return level;
}

static const pattern_t item = { "ITEM", item_begin, item_frame, item_level };

void patterns_item(void) {
    patterns_begin(&item);
}


// KALEIDOSCOPE: Five-fold petals, one for each point of the star, that bloom with each chord.

static float kaleidoscope_cos, kaleidoscope_sin;

static void kaleidoscope_frame(void) {
    float turn = 5.0f * state.drive * 0.35f;

    kaleidoscope_cos = cosf(turn);
    kaleidoscope_sin = sinf(turn);
}

static float kaleidoscope_level(const led_t* led) {
    float turned = led->cos5 * kaleidoscope_cos - led->sin5 * kaleidoscope_sin;
    float petals = 0.5f + 0.5f * sinf(led->radius * (0.95f - 0.18f * state.hit) - state.drive * 2.1f + 1.5f * turned);
    float points = 0.5f + 0.5f * sinf(led->radius * 0.5f + state.drive * 0.8f + 2.2f * led->cos5);

    return 0.04f
        + (0.62f + 0.38f * state.hit) * powf(petals, 1.8f) * (0.55f + 0.45f * points)
        + 0.18f * points * points;
}

static const pattern_t kaleidoscope = { "KALEIDOSCOPE", NULL, kaleidoscope_frame, kaleidoscope_level };

void patterns_kaleidoscope(void) {
    patterns_begin(&kaleidoscope);
}


// RIBBON: The melody as a glowing line that scrolls past; its height is the pitch.  Bass notes
// lift the hills below.

#define RIBBON_HISTORY 64
#define RIBBON_SECONDS_PER_LED 0.085f

static struct {
    float seconds;
    float melody;
    float level;
} ribbon_history[RIBBON_HISTORY];
static uint8_t ribbon_total, ribbon_next;

static float ribbon_hill[DISPLAY_LIGHTS_WIDTH];
static float ribbon_y[DISPLAY_LIGHTS_WIDTH];
static float ribbon_brightness[DISPLAY_LIGHTS_WIDTH];

static void ribbon_begin(void) {
    ribbon_total = 0;
    ribbon_next = 0;
}

static void ribbon_frame(void) {
    ribbon_history[ribbon_next].seconds = state.seconds;
    ribbon_history[ribbon_next].melody = state.melody_smooth;
    ribbon_history[ribbon_next].level = fminf(1.0f, 0.35f + state.hit);
    ribbon_next = (ribbon_next + 1) % RIBBON_HISTORY;
    if (ribbon_total < RIBBON_HISTORY)
        ribbon_total++;

    for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
        float age = (15 - x) * RIBBON_SECONDS_PER_LED;

        ribbon_hill[x] = 12.6f - 1.2f * state.bass
            + 1.5f * sinf(x * 0.55f + state.drive * 2.2f)
            + 0.8f * sinf(x * 0.27f + state.drive * 1.1f + 2.0f);

        // Find the melody at the time which has now scrolled to this column.
        ribbon_brightness[x] = 0;
        for (uint8_t i = 1; i <= ribbon_total; i++) {
            uint8_t index = (ribbon_next + RIBBON_HISTORY - i) % RIBBON_HISTORY;
            if (state.seconds - ribbon_history[index].seconds >= age) {
                ribbon_y[x] = 10.6f - ribbon_history[index].melody * 8.4f;
                ribbon_brightness[x] = 0.35f + 0.65f * ribbon_history[index].level;
                break;
            }
        }
    }
}

static float ribbon_level(const led_t* led) {
    float level = 0.08f + 0.24f * anim_fade(-0.8f, 1.2f, led->y - ribbon_hill[led->x]);

    if (ribbon_brightness[led->x] > 0) {
        float distance = fabsf(led->y - ribbon_y[led->x]);

        level = fmaxf(level, ribbon_brightness[led->x] * anim_gauss(distance / 1.15f));
        level = fmaxf(level, 0.28f * anim_gauss(distance / 2.6f));
        if (led->x >= 14)
            level += 0.25f * state.hit * anim_gauss(distance / 2.0f);
    }
    return level;
}

static const pattern_t ribbon = { "RIBBON", ribbon_begin, ribbon_frame, ribbon_level };

void patterns_ribbon(void) {
    patterns_begin(&ribbon);
}


// SWORD: The sword is drawn from the ground, hilt first, a little further with each note.  The legs
// of the star are the ground.  It's then raised: it's turned about its hilt, which is held at the
// centre of the star, so that its long blade sweeps down, to the left, and up.  Once it's raised, a
// flash runs along the blade to sparkle at the top.

#define SWORD_HILT_ROWS   7
#define SWORD_BLADE_ROW   5      // The blade is from this row down, and is long enough to reach
#define SWORD_BLADE_ROWS  24     // past the edge of the star in any direction
#define SWORD_ROWS        (SWORD_HILT_ROWS + SWORD_BLADE_ROWS + 1)
#define SWORD_PIVOT       3      // The row of the hilt that it's turned about
#define SWORD_TOP         2      // Display row of the pommel once it's fully drawn
#define SWORD_SPARKLE_Y   1      // Display row of the sparkle at the top of the star
#define SWORD_HELD_Y      9.0f   // Display row of the pivot once it's raised
#define SWORD_GROUND      12     // The lowest display row that's above the ground
#define SWORD_CENTRE_X    7.5f
#define SWORD_TURN_AT     3.5f   // Seconds into the song that it begins to turn; it's drawn until then
#define SWORD_DRAWN_BY    0.65f  // How far through drawing that it's fully drawn
#define SWORD_RAISED_BY   0.8f   // How far through raising that it's fully raised; then the flash
#define SWORD_FLASH_SPEED 35.0f  // Rows per second

// Pommel up, in tenths of full brightness.  The blade is kept dim enough for the glints and the
// flash to stand out.
static const uint8_t sword_hilt[SWORD_HILT_ROWS][DISPLAY_LIGHTS_WIDTH] = {
    { 0, 0, 0, 0, 0, 0, 0, 7, 7, 0, 0, 0, 0, 0, 0, 0 }, // Pommel
    { 0, 0, 0, 0, 0, 0, 0, 4, 4, 0, 0, 0, 0, 0, 0, 0 }, // Grip
    { 0, 0, 0, 0, 0, 0, 0, 4, 4, 0, 0, 0, 0, 0, 0, 0 },
    { 0, 0, 0, 0, 5, 0, 0, 4, 4, 0, 0, 5, 0, 0, 0, 0 },
    { 0, 0, 9, 9, 9, 8, 8, 8, 8, 8, 8, 9, 9, 9, 0, 0 }, // Guard, with wings that sweep
    { 0, 9, 9, 8, 8, 0, 5, 6, 6, 5, 0, 8, 8, 9, 9, 0 }, // toward the blade
    { 0, 9, 7, 0, 0, 0, 5, 6, 6, 5, 0, 0, 0, 7, 9, 0 },
};
static const uint8_t sword_blade[DISPLAY_LIGHTS_WIDTH] = { 0, 0, 0, 0, 0, 0, 5, 6, 6, 5, 0, 0, 0, 0, 0, 0 };
static const uint8_t sword_tip[DISPLAY_LIGHTS_WIDTH]   = { 0, 0, 0, 0, 0, 0, 0, 5, 5, 0, 0, 0, 0, 0, 0, 0 };

static float sword_cells[SWORD_ROWS][DISPLAY_LIGHTS_WIDTH]; // The sword as it's lit in this frame
static uint32_t sword_chords;
static float sword_seconds;
static float sword_target, sword_drawn; // How far it's drawn; 0 to 1
static float sword_drawing;             // How far through drawing it is; 0 to 1
static float sword_raised;              // How far it's turned; 0 to 1
static float sword_top;                 // Display row of the pommel while it's drawn
static float sword_pivot_y;             // Display row of the pivot
static float sword_cos, sword_sin;
static float sword_ground;              // How much of the ground's light is left; it fades as it's raised
static float sword_flash_began;         // Negative until then
static float sword_flash;               // Seconds since the flash began, or negative
static float sword_sparkle, sword_ring, sword_glow;

static void sword_begin(void) {
    sword_chords = 0;
    sword_seconds = 0;
    sword_target = sword_drawn = 0;
    sword_flash_began = sword_flash = -1.0f;
}

// Light the blade: a glint runs from the guard toward the tip with each note, and the flash
// leaves the whole blade shimmering.
static void sword_cells_update(void) {
    for (uint8_t row = 0; row < SWORD_ROWS; row++) {
        const uint8_t* shape = row < SWORD_HILT_ROWS ? sword_hilt[row]
            : row < SWORD_ROWS - 1 ? sword_blade : sword_tip;
        float along = row - SWORD_BLADE_ROW; // Rows from the guard
        float extra = 0;

        if (row >= SWORD_BLADE_ROW) {
            for (uint8_t i = 0; i < state.total_notes; i++) {
                const note_t* note = &state.notes[i];
                if (note->melody && note->age < 0.5f)
                    extra += 0.42f * anim_gauss((along - note->age * 30.0f) / 1.6f) * (1.0f - note->age / 0.5f);
            }
            if (sword_flash >= 0) {
                extra += 0.9f * anim_gauss((along - sword_flash * SWORD_FLASH_SPEED) / 2.1f)
                    + anim_fade(0, 0.25f, sword_flash - along / SWORD_FLASH_SPEED)
                    * (0.34f + 0.06f * sinf(sword_flash * 40.0f + along * 1.3f))
                    * expf(-fmaxf(0, sword_flash - 0.3f) / 1.6f);
            }
        }

        for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
            float level = shape[x] / 10.0f;
            if (level > 0 && row >= SWORD_BLADE_ROW && x >= 6 && x <= 9)
                level = anim_clamp(level + extra);
            sword_cells[row][x] = level;
        }
    }
}

static void sword_frame(void) {
    float elapsed = state.seconds - sword_seconds;
    sword_seconds = state.seconds;
    float song = fmaxf(state.song.duration_ms / 1000.0f, 1.0f); // Before the song begins, it's 0
    float now = state.progress * song;
    float turn_at = fminf(SWORD_TURN_AT, 0.5f * song);
    sword_drawing = anim_clamp(now / turn_at);

    // Each note draws the sword a little further, and it's always fully drawn before it's raised.
    if (state.chord_count != sword_chords) {
        sword_chords = state.chord_count;
        sword_target = fmaxf(sword_target, anim_clamp((sword_drawing + 0.02f) / SWORD_DRAWN_BY));
    }
    if (sword_drawing > 0.9f)
        sword_target = 1.0f;
    sword_drawn += (sword_target - sword_drawn) * (1.0f - expf(-elapsed / 0.07f));
    sword_top = SWORD_GROUND + 1 - (SWORD_GROUND + 1 - SWORD_TOP) * sword_drawn;

    // Raising is slow at first, faster in the middle, and slow again as it finishes.
    float raising = anim_clamp((now - turn_at) / ((song - turn_at) * SWORD_RAISED_BY));
    sword_raised = 0.5f - 0.5f * cosf(PI * raising);
    if (raising >= 1.0f && sword_flash_began < 0)
        sword_flash_began = state.seconds;
    sword_flash = sword_flash_began < 0 ? -1.0f : state.seconds - sword_flash_began;

    // The hilt drops from the top of the star to its centre as the sword begins to turn.
    sword_pivot_y = anim_lerp(sword_top + SWORD_PIVOT, SWORD_HELD_Y, anim_fade(0, 0.4f, sword_raised));
    sword_cos = cosf(PI * sword_raised);
    sword_sin = sinf(PI * sword_raised);
    sword_ground = 1.0f - anim_fade(0, 0.3f, sword_raised);

    sword_cells_update();

    if (sword_flash < 0) {
        sword_sparkle = sword_ring = sword_glow = 0;
        return;
    }

    // The sparkle begins as the flash reaches the top of the star.  A ring of light also bursts out from the
    // blade, and the star is left glowing.
    float flash = sword_flash;
    sword_sparkle = anim_fade(0.10f, 0.22f, flash) * expf(-fmaxf(0, flash - 0.22f) / 0.7f)
        * (0.72f + 0.28f * cosf((flash - 0.22f) * 21.0f));
    sword_ring = 0.62f * expf(-flash / 0.38f);
    sword_glow = 0.16f * anim_fade(0.2f, 0.6f, flash) * expf(-fmaxf(0, flash - 0.6f) / 1.2f);
}

static float sword_cell(int8_t row, int8_t x) {
    if (row < 0 || row >= SWORD_ROWS || x < 0 || x >= DISPLAY_LIGHTS_WIDTH)
        return 0;
    return sword_cells[row][x];
}

// Find where the LED is on the sword, turned about the pivot, then blend the cells around it so
// that it moves smoothly.  Turning moves the blade from down, to the left, to up.
static float sword_at(const led_t* led) {
    float dx = led->x - SWORD_CENTRE_X;
    float dy = led->y - sword_pivot_y;
    float x = SWORD_CENTRE_X + dx * sword_cos + dy * sword_sin;
    float y = SWORD_PIVOT - dx * sword_sin + dy * sword_cos;
    if (y < -1.0f || y > SWORD_ROWS || x < -1.0f || x > DISPLAY_LIGHTS_WIDTH)
        return 0;

    int8_t cell_x = floorf(x + 0.0001f);
    int8_t row = floorf(y + 0.0001f);
    float blend_x = fmaxf(0, x - cell_x);
    float blend_y = fmaxf(0, y - row);

    return anim_lerp(anim_lerp(sword_cell(row, cell_x), sword_cell(row, cell_x + 1), blend_x),
                     anim_lerp(sword_cell(row + 1, cell_x), sword_cell(row + 1, cell_x + 1), blend_x),
                     blend_y);
}

static float sword_level(const led_t* led) {
    float x = fabsf(led->x - SWORD_CENTRE_X);
    float light = 0.4f + 0.6f * sword_drawing;
    float sword = sword_at(led);
    float level;

    if (led->y > SWORD_GROUND) {
        // While it's drawn, nothing of the sword shows below the ground, which is lit where it's broken.
        // Then the ground fades, and the sword can be seen as it turns.
        float ground = 0.07f + 0.09f * anim_noise(led->x * 0.6f, led->y * 0.6f, state.seconds * 0.5f)
            + (0.10f + 0.30f * state.hit) * anim_gauss(x / 3.2f) * anim_gauss((led->y - 12.6f) / 1.4f) * light;
        level = fmaxf(anim_lerp(0.05f, ground, sword_ground), sword * (1.0f - sword_ground));
    }
    else if (sword >= 0.02f) {
        level = sword;
    }
    else {
        // Light from the ground, and a halo around the sword that grows as it's drawn
        level = (0.10f + 0.22f * state.hit) * anim_gauss((x - 2.5f) / 2.2f) * anim_gauss((12.6f - led->y) / 1.5f) * light;
        if (led->y >= sword_top - 1.0f)
            level = fmaxf(level, 0.14f * sword_drawing * anim_gauss((x - 1.5f) / 1.3f));
        level *= sword_ground;
    }

    if (sword_flash < 0)
        return level;

    float dx = led->x - SWORD_CENTRE_X;
    float dy = led->y - SWORD_SPARKLE_Y;
    level = fmaxf(level, sword_sparkle * anim_gauss(sqrtf(dx * dx + dy * dy) / 1.9f));

    if (sword < 0.02f) {
        dy -= 3.0f;
        float radius = sqrtf(dx * dx + dy * dy);
        level = fmaxf(level, sword_ring * anim_gauss((radius - sword_flash * 24.0f) / 1.5f)
            + sword_glow * (0.7f + 0.3f * anim_noise(led->x * 0.5f, led->y * 0.5f, sword_flash * 3.0f)));
    }
    return level;
}

static const pattern_t sword = { "SWORD", sword_begin, sword_frame, sword_level };

void patterns_sword(void) {
    patterns_begin(&sword);
}


// TETRIS: The star plays Tetris by itself, moving with each note, until it tops out.  The game
// itself is in tetris.c.  The first two games are on a classic board in the body of the star, with
// a still gradient around it, then fire; the third is on the whole star.

enum tetris_background { TETRIS_GRADIENT, TETRIS_FIRE, TETRIS_NONE };

static enum tetris_background tetris_pattern_background;
static uint32_t tetris_pattern_chords;
static float tetris_pattern_seconds;

static void tetris_pattern_begin(void) {
    tetris_reset(tetris_pattern_background == TETRIS_NONE ? TETRIS_STAR : TETRIS_CLASSIC);
    tetris_pattern_chords = 0;
    tetris_pattern_seconds = 0;
}

static void tetris_pattern_frame(void) {
    while (tetris_pattern_chords != state.chord_count) {
        tetris_pattern_chords++;
        tetris_chord();
    }
    tetris_update(state.seconds - tetris_pattern_seconds, state.seconds);
    tetris_pattern_seconds = state.seconds;
    if (tetris_pattern_background == TETRIS_FIRE)
        fire_frame();
}

static float tetris_pattern_level(const led_t* led) {
    float background = 0;
    if (!tetris_on_board(led->x, led->y)) {
        if (tetris_pattern_background == TETRIS_FIRE)
            background = fire_level(led);
        else if (tetris_pattern_background == TETRIS_GRADIENT)
            background = 0.7f * (1.0f - 0.75f * anim_clamp((led->y - 5) / 10.0f));
    }
    return tetris_level(led->x, led->y, background);
}

static const pattern_t tetris = { "TETRIS", tetris_pattern_begin, tetris_pattern_frame, tetris_pattern_level };

void patterns_tetris_gradient(void) {
    tetris_pattern_background = TETRIS_GRADIENT;
    patterns_begin(&tetris);
}

void patterns_tetris_fire(void) {
    tetris_pattern_background = TETRIS_FIRE;
    patterns_begin(&tetris);
}

void patterns_tetris_star(void) {
    tetris_pattern_background = TETRIS_NONE;
    patterns_begin(&tetris);
}


// TUNNEL: Star-shaped rings.  Bass notes launch them inward, and the melody outward.

static void tunnel_frame(void) {
    for (uint8_t i = 0; i < state.total_notes; i++) {
        note_t* note = &state.notes[i];

        note->a = 0; // Brightness
        if (note->age > 1.1f || !(note->bass || note->melody))
            continue;
        note->a = (note->bass ? 1.0f : 0.55f) * expf(-note->age * 1.5f);
        note->b = note->bass ? 1.05f - note->age : note->age * 1.25f; // Size
        note->c = note->bass ? 1.0f / 0.13f : 1.0f / 0.1f; // Sharpness
    }
}

static float tunnel_level(const led_t* led) {
    float ring = 0.5f + 0.5f * cosf(2.0f * PI * (led->outline * 1.7f + state.drive * 0.55f));
    float level = 0.05f + 0.17f * ring * ring * ring;

    for (uint8_t i = 0; i < state.total_notes; i++) {
        const note_t* note = &state.notes[i];
        if (note->a > level)
            level = fmaxf(level, note->a * anim_gauss((led->outline - note->b) * note->c));
    }
    return level;
}

static const pattern_t tunnel = { "TUNNEL", NULL, tunnel_frame, tunnel_level };

void patterns_tunnel(void) {
    patterns_begin(&tunnel);
}


// WATER: Rippling light below a moving surface.  The melody releases bubbles, at their pitch.

static float water_surface[DISPLAY_LIGHTS_WIDTH];
static float water_column[DISPLAY_LIGHTS_WIDTH];
static float water_row[DISPLAY_LIGHTS_HEIGHT];

static void water_frame(void) {
    float time = state.drive;

    for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
        water_surface[x] = 4.0f + 1.1f * sinf(x * 0.5f + time * 1.5f) + 0.7f * sinf(x * 0.9f - time * 1.1f);
        water_column[x] = 1.3f * sinf(x * 0.3f - time * 0.7f);
    }
    for (uint8_t y = 0; y < DISPLAY_LIGHTS_HEIGHT; y++) {
        water_row[y] = 1.6f * sinf(y * 0.35f + time * 0.9f);
    }

    for (uint8_t i = 0; i < state.total_notes; i++) {
        note_t* note = &state.notes[i];

        note->a = !note->melody || note->age > 2.2f ? 0 : 1.0f - note->age / 2.4f; // Brightness
        note->b = 1.5f + note->pitch * 13.0f + 0.6f * sinf(note->age * 5.0f + note->id); // Position
        note->c = 14.5f - note->age * 6.2f;
    }
}

static float water_level(const led_t* led) {
    float depth = led->y - water_surface[led->x];
    float ripple = sinf(led->x * 0.62f + water_row[led->y] + state.drive)
        + sinf(led->y * 0.7f - led->x * 0.28f + water_column[led->x] - state.drive * 1.2f);
    float light = anim_clamp(1.0f - fabsf(ripple) * 0.62f);
    float level = (0.16f + 0.30f * light * light) * anim_fade(-1.0f, 1.0f, depth)
        + 0.5f * anim_gauss(depth / 0.8f) * (0.6f + 0.4f * state.bass);

    for (uint8_t i = 0; i < state.total_notes; i++) {
        const note_t* note = &state.notes[i];
        float dx = led->x - note->b;
        float dy = led->y - note->c;
        if (note->a <= level || fabsf(dx) > 3.2f || fabsf(dy) > 3.2f)
            continue;
        level = fmaxf(level, note->a * anim_gauss(sqrtf(dx * dx + dy * dy) / 1.05f));
    }
    return level;
}

static const pattern_t water = { "WATER", NULL, water_frame, water_level };

void patterns_water(void) {
    patterns_begin(&water);
}
