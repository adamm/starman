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

#include <math.h>
#include <stdbool.h>
#include <string.h>

#include "anim.h"
#include "display.h"

#include "modem_lights.h"

// What the star shows during a modem call: a keypad that dials, then rings, then the bits that the
// modems send to each other.  If a person answers instead, it shimmers as they speak.  Like the sound, this has no hardware, so it can run on a computer.

#define PI 3.14159265f

// The star's eyes, which have no LEDs, fall between the columns of keys.  There isn't room for 0.
#define KEY_SIZE    2
#define KEY_SPACING 3 // Including the gap
#define KEYS_X      4
#define KEYS_Y      5
#define KEYS_ACROSS 3
#define KEYS_DOWN   3

#define PRESS_GLOW_MS   110 // At full brightness, before it fades
#define PRESS_RIPPLE_MS 700
#define MAX_PRESSES     4   // More than can ripple at once

typedef struct {
    uint32_t ms;
    uint8_t key; // 1 to 9
} press_t;

static press_t presses[MAX_PRESSES]; // Most recent first
static uint8_t total_presses;
static uint32_t rung_ms; // How long the latest ring or busy signal has lasted
static float voice_glow;  // Follows the loudness of the person
static uint32_t last_ms;  // When the last frame was drawn


void modem_lights_begin(void) {
    total_presses = 0;
    rung_ms = 0;
    voice_glow = 0;
    last_ms = 0;
}


static void add_press(const modem_moment_t* moment, uint32_t ms) {
    if (moment->digit < '1' || moment->digit > '9')
        return;

    uint32_t began = ms - moment->step_ms;
    if (total_presses > 0 && presses[0].ms == began)
        return;

    memmove(&presses[1], &presses[0], sizeof(press_t) * (MAX_PRESSES - 1));
    presses[0] = (press_t) { .ms = began, .key = moment->digit - '0' };
    if (total_presses < MAX_PRESSES)
        total_presses++;
}


// Which key is at this position (1 to 9), or 0 if none
static uint8_t key_at(uint8_t x, uint8_t y) {
    if (x < KEYS_X || y < KEYS_Y)
        return 0;

    uint8_t column = (x - KEYS_X) / KEY_SPACING;
    uint8_t row = (y - KEYS_Y) / KEY_SPACING;
    if (column >= KEYS_ACROSS || row >= KEYS_DOWN)
        return 0;
    if ((x - KEYS_X) % KEY_SPACING >= KEY_SIZE || (y - KEYS_Y) % KEY_SPACING >= KEY_SIZE)
        return 0;
    return row * KEYS_ACROSS + column + 1;
}


// KEYPAD: Each key lights as it's dialed, with a ripple that spreads out to the arms.  The top point
// of the star pulses during the dial tone.
static float keypad_level(const modem_moment_t* moment, uint32_t ms, uint8_t x, uint8_t y) {
    const uint8_t key = key_at(x, y);
    const bool on_keypad = x >= KEYS_X - 1 && x < KEYS_X + KEYS_ACROSS * KEY_SPACING
                        && y >= KEYS_Y && y < KEYS_Y + KEYS_DOWN * KEY_SPACING;

    // Leave the gaps dark so that the keys are distinct.
    float level = key ? 0.36f : (on_keypad ? 0 : 0.06f);
    if (y < KEYS_Y) {
        level = 0.1f;
        if (moment->scene == MODEM_DIAL_TONE)
            level = 0.5f + 0.15f * sinf(ms / 1000.0f * 3.0f * PI);
    }

    for (uint8_t i = 0; i < total_presses; i++) {
        const press_t* press = &presses[i];
        uint32_t age = ms - press->ms;
        if (age > PRESS_RIPPLE_MS)
            continue;

        if (key == press->key) {
            float glow = age < PRESS_GLOW_MS ? 1.0f : expf(-(float)(age - PRESS_GLOW_MS) / 90.0f);
            level = fmaxf(level, glow);
        }
        else if (!on_keypad) {
            float dx = x - (KEYS_X + 0.5f + (press->key - 1) % KEYS_ACROSS * KEY_SPACING);
            float dy = y - (KEYS_Y + 0.5f + (press->key - 1) / KEYS_ACROSS * KEY_SPACING);
            float ripple = anim_gauss((sqrtf(dx * dx + dy * dy) - age / 42.0f) / 1.1f);
            level = fmaxf(level, 0.55f * (1.0f - age / (float)PRESS_RIPPLE_MS) * ripple);
        }
    }

    // Fade in as we pick up the phone, and out once we've dialed.
    level *= anim_fade(0, 250, ms);
    if (moment->scene == MODEM_WAITING)
        level *= 1.0f - anim_fade(250, 850, moment->scene_ms);
    return level;
}


// RINGING: Star-shaped rings that tremble like a bell, then fade once it stops.  A busy signal is the
// same, but shorter.
static float ringing_level(const modem_moment_t* moment, uint8_t x, uint8_t y) {
    const bool ringing = moment->scene == MODEM_RINGING || moment->scene == MODEM_BUSY;
    float time = (ringing ? moment->scene_ms : rung_ms + moment->scene_ms) / 1000.0f;
    float fade = ringing ? 1.0f : expf(-(float)moment->scene_ms / 220.0f);
    float outline = anim_star_outline(x - ANIM_STAR_CENTRE_X, y - ANIM_STAR_CENTRE_Y);

    if (fade < 0.01f)
        return 0;

    float ring = 0.5f + 0.5f * cosf(2.0f * PI * (outline * 1.5f - time * 1.6f));
    float tremble = 0.75f + 0.25f * sinf(time * 20.0f * PI + x * 1.7f);
    return (0.12f + 0.8f * ring * ring * ring * tremble) * fade;
}


static float random_at(int32_t x, int32_t y, int32_t z) {
    return anim_hash(x, y, z) / 4294967296.0f;
}


// BITS: Ones and zeros that fall while the other modem sends and rise while ours does, or both at
// once in alternate columns.  They're faster as the modems get faster.
static float bits_level(const modem_moment_t* moment, uint32_t ms, uint8_t x, uint8_t y, float rate) {
    if (!moment->near && !moment->far)
        return 0.04f;

    bool rising = moment->near;
    if (moment->near && moment->far)
        rising = x % 2 == 0;

    // Each column has its own speed.
    float position = (rising ? 15 - y : y) - ms / 1000.0f * rate * (0.8f + 0.4f * random_at(x, 7, 1));
    int32_t bit = floorf(position);

    if (random_at(x, bit, 5) <= 0.5f)
        return 0.07f;
    return 0.55f + 0.45f * random_at(x, bit, 9);
}


// VOICE: The idle shimmer, lit only by the voice of the person who answered, so it's dark between
// words.
static float voice_level(uint32_t ms, uint8_t x, uint8_t y) {
    if (voice_glow < 0.03f)
        return 0;

    float time = ms / 1000.0f;
    float shimmer = anim_noise(x * 0.28f + time * 0.8f + 9.0f, y * 0.28f + 40.0f - time * 0.5f, time * 1.1f);
    float outline = anim_star_outline(x - ANIM_STAR_CENTRE_X, y - ANIM_STAR_CENTRE_Y);
    return voice_glow * (0.22f + 1.05f * shimmer) * (1.1f - 0.35f * outline);
}


// Brighten at once with the voice, and fade over about 1/8 second
static void voice_advance(const modem_moment_t* moment, uint32_t ms) {
    float level = anim_clamp(sqrtf(moment->voice / 0.3f) - 0.12f);
    voice_glow = fmaxf(level, voice_glow * expf(-(float)(ms - last_ms) / 130.0f));
}


static float handshake_level(const modem_moment_t* moment, uint32_t ms, uint8_t x, uint8_t y) {
    switch (moment->scene) {
        case MODEM_ANSWER_TONE: {
            // Pulse steadily, with a flash each time that the tone flips phase
            float outline = anim_star_outline(x - ANIM_STAR_CENTRE_X, y - ANIM_STAR_CENTRE_Y);
            float flash = expf(-(float)(moment->scene_ms % MODEM_ANSWER_FLIP_MS) / 80.0f);
            return 0.28f + 0.12f * sinf(ms / 1000.0f * 4.0f * PI - outline * 4.0f) + 0.3f * flash;
        }
        case MODEM_PROBING: {
            // A burst that spreads outward, again and again
            float outline = anim_star_outline(x - ANIM_STAR_CENTRE_X, y - ANIM_STAR_CENTRE_Y);
            float ring = fmodf(moment->step_ms / 1000.0f * 3.2f, 1.5f);
            return 0.2f + 0.75f * anim_gauss((ring - outline) / 0.2f) + 0.35f * expf(-(float)moment->step_ms / 120.0f);
        }
        case MODEM_NEGOTIATING: return bits_level(moment, ms, x, y, 8);
        case MODEM_RANGING:     return bits_level(moment, ms, x, y, 14);
        case MODEM_TRAINING:    return bits_level(moment, ms, x, y, 17);
        case MODEM_DATA:        return bits_level(moment, ms, x, y, 24);
        case MODEM_PERSON:      return voice_level(ms, x, y);
        default:                return 0;
    }
}


// Draw one frame, as 16-bit PWM.  Call this in order, as it remembers which keys were pressed.
void modem_lights_draw(modem_moment_t moment, uint32_t ms, uint16_t frame[][DISPLAY_LIGHTS_WIDTH]) {
    add_press(&moment, ms);
    const bool ringing = moment.scene == MODEM_RINGING || moment.scene == MODEM_BUSY;
    voice_advance(&moment, ms);
    last_ms = ms;
    if (ringing)
        rung_ms = moment.scene_ms;

    for (uint8_t y = 0; y < DISPLAY_LIGHTS_HEIGHT; y++) {
        for (uint8_t x = 0; x < DISPLAY_LIGHTS_WIDTH; x++) {
            if (LED_LUT[y][x] == 0)
                continue;

            float level;
            if (ringing || (moment.scene == MODEM_WAITING && rung_ms > 0))
                level = ringing_level(&moment, x, y);
            else if (moment.scene <= MODEM_WAITING)
                level = keypad_level(&moment, ms, x, y);
            else
                level = handshake_level(&moment, ms, x, y);
            frame[y][x] = anim_gamma(level);
        }
    }
}
