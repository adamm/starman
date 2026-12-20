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

#ifndef MODEM_AUDIO_H
#define MODEM_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The sound of a dial-up modem placing a call.  This only calculates samples and uses
// nothing from ESP-IDF, so it can also be compiled and listened to on a computer.

#define MODEM_AUDIO_RATE 16000 // Samples per second

// The answer tone flips phase this often, to turn off echo cancelers in the phone network
#define MODEM_ANSWER_FLIP_MS 450

typedef enum {
    MODEM_V32BIS, // 14,400 bits per second
    MODEM_V34,    // 28,800 bits per second
} modem_standard_t;

typedef enum {
    MODEM_CONNECTS,
    MODEM_LINE_BUSY,
    MODEM_WRONG_NUMBER, // A person answers
} modem_outcome_t;

typedef struct {
    modem_standard_t standard;
    modem_outcome_t outcome;
    uint8_t rings;        // Before it's answered
    const uint8_t* voice; // What the person says, as 16-bit little-endian samples
    size_t voice_size;    // In bytes
} modem_plan_t;

typedef enum {
    MODEM_OFF_HOOK,
    MODEM_DIAL_TONE,
    MODEM_DIALING,
    MODEM_WAITING,     // For the call to go through, or for the modem that answered to speak
    MODEM_RINGING,
    MODEM_BUSY,        // Instead of ringing
    MODEM_PERSON,      // Instead of a modem
    MODEM_ANSWER_TONE,
    MODEM_NEGOTIATING, // Warbling, as each lists what it supports (V.34 only)
    MODEM_RANGING,     // Tones that flip phase, to measure the delay of the line
    MODEM_PROBING,     // A buzz of many tones, to measure the line's response (V.34 only)
    MODEM_TRAINING,    // Bursts of noise, one modem at a time
    MODEM_DATA,        // Both at once
    MODEM_DONE,
} modem_scene_t;

// What's happening at one moment of the call
typedef struct {
    modem_scene_t scene;
    uint32_t scene_ms; // Since the scene began
    uint32_t step_ms;  // Since anything last changed, such as a digit or which modem is talking
    char digit;        // The one being dialed, or 0 between digits
    bool near;         // Whether our modem is making a sound
    bool far;          // Whether anything at the other end of the line is
    float voice;       // How loud the person is, over the last 32 ms (RMS, 0 to 1)
} modem_moment_t;

bool modem_audio_begin(const modem_plan_t* plan);
size_t modem_audio_render(int16_t* samples, size_t total);
void modem_audio_end(void);

uint32_t modem_audio_length_ms(void);
modem_moment_t modem_audio_moment(uint32_t ms);

#endif
