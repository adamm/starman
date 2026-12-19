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
#include <stdint.h>

#include "music.h"
#include "sfx.h"

// Each effect is written out one millisecond at a time, then played on the last music channel.
// Pulse width is the only control over loudness, and noise is faked by jumping to a random pitch
// every couple of milliseconds.  Each effect seeds its own generator, so it sounds the same every
// time.

typedef struct {
    music_sfx_tick_t* ticks;
    uint16_t count;
    uint32_t seed;
} sfx_t;

static music_sfx_tick_t buffer[MUSIC_SFX_MAX_MS];


// mulberry32, a small generator with a fixed sequence for each seed
static float sfx_random(sfx_t* s) {
    s->seed += 0x6D2B79F5u;
    uint32_t t = s->seed;
    t = (t ^ (t >> 15)) * (t | 1u);
    t = (t + (t ^ (t >> 7)) * (t | 61u)) ^ t;
    return (float)((t ^ (t >> 14)) / 4294967296.0);
}


static uint16_t sfx_midi_hz(uint8_t note) {
    return (uint16_t)lroundf(440.0f * powf(2.0f, (note - 69) / 12.0f));
}


// Duty as a fraction, where 0.5 is a square wave
static void sfx_tick(sfx_t* s, float hz, float duty) {
    if (s->count >= MUSIC_SFX_MAX_MS)
        return;
    s->ticks[s->count].hz = (uint16_t)lroundf(hz);
    s->ticks[s->count].duty = (uint16_t)lroundf(duty * MUSIC_SFX_DUTY_FULL);
    s->count++;
}


static void sfx_rest(sfx_t* s, uint16_t ms) {
    for (uint16_t i = 0; i < ms; i++)
        sfx_tick(s, 0, 0);
}


// A note that fades from one pulse width to another, faster at first for power > 1
static void sfx_fade(sfx_t* s, uint16_t ms, uint16_t hz, float from, float to, float power) {
    for (uint16_t i = 0; i < ms; i++)
        sfx_tick(s, hz, to + (from - to) * powf(1.0f - (float)i / ms, power));
}


// A new random pitch every `hold` ms, between low and high, which rise by `sweep` times by the
// end.  The pulse width fades as in sfx_fade().
static void sfx_noise(sfx_t* s, uint16_t ms, float low_start, float high_start, float sweep,
                      uint8_t hold, float from, float to, float power) {
    float hz = 0;
    for (uint16_t i = 0; i < ms; i++) {
        float x = (float)i / ms;
        if (i % hold == 0) {
            float rise = powf(sweep, x);
            float low = low_start * rise, high = high_start * rise;
            hz = low * powf(high / low, sfx_random(s));
        }
        sfx_tick(s, hz, to + (from - to) * powf(1.0f - x, power));
    }
}


// A low rumble that fades, as a piece lands.  Then, if it fills rows, a rising burst of noise and
// a ding for each line, up a C-major chord.
uint16_t sfx_land(uint8_t lines, music_sfx_tick_t* ticks) {
    static const uint8_t dings[] = { 96, 100, 103, 108 }; // C7, E7, G7, C8
    sfx_t s = { .ticks = ticks, .seed = 21 };

    sfx_noise(&s, 100, 50, 150, 1, 3, 0.5f, 0.03f, 1.5f);
    if (lines == 0)
        return s.count;
    if (lines > sizeof(dings))
        lines = sizeof(dings);

    s.seed = 7;
    sfx_noise(&s, 180, 350, 650, 8, 2, 0.5f, 0.5f, 1);
    for (uint8_t i = 0; i < lines; i++)
        sfx_fade(&s, 90, sfx_midi_hz(dings[i]), 0.5f, 0.05f, 1.5f);
    return s.count;
}


// Ten bursts of noise, each lower and quieter, as the stack falls apart
uint16_t sfx_crumble(music_sfx_tick_t* ticks) {
    sfx_t s = { .ticks = ticks, .seed = 11 };

    for (uint8_t k = 0; k < 10; k++) {
        float top = 3000.0f * powf(150.0f / 3000.0f, k / 9.0f);
        float duty = 0.5f * (1.0f - k / 12.0f);
        sfx_noise(&s, 70, top * 0.5f, top, 1, 2, duty, duty, 1);
        sfx_rest(&s, 20);
    }
    return s.count;
}


// Only the patterns task lands pieces and only the game task crumbles, but never at once, so they
// can share the buffer; music_sfx_play() copies it.
void sfx_play_land(uint8_t lines) {
    music_sfx_play(buffer, sfx_land(lines, buffer));
}


void sfx_play_crumble(void) {
    music_sfx_play(buffer, sfx_crumble(buffer));
}
