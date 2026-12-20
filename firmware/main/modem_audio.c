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
#include <stdlib.h>
#include <string.h>

#include "modem_audio.h"

// These follow the start-up sequences in ITU-T V.32bis, and V.8 and V.34, as heard through the
// modem's speaker.  Waits and training are shortened.
//
// Both modems send symbols on the same carrier: 2400 per second on 1800 Hz for V.32bis, and 3200
// per second on 1920 Hz for V.34 (which has other options).  What sounds like separate tones and
// noise is mostly the same transmitter sending different symbols:
//
//   - The same symbol repeatedly is a pure tone at the carrier.
//   - Alternating between opposite symbols is a pair of tones, half the symbol rate either side.
//   - Alternating between symbols that are a quarter turn apart is all three.
//   - Scrambled symbols are noise.
//
// Before that, V.34 modems introduce themselves with slower and simpler signals.

#define PI 3.14159265f

// A pulse is only ever sampled at a few positions, as samples and symbols regularly line up
#define PULSE_MAX_PHASES 20
#define PULSE_TAPS       12 // Symbols that overlap at any moment
#define PULSE_ROLLOFF    0.15f

#define MAX_STEPS    100   // In the longest call

#define SINE_STEPS   1024  // Must be a power of 2

#define DTMF_ON_MS   95
#define DTMF_OFF_MS  95

#define ANSWER_AM_HZ   15  // V.34 modems also make it waver, so that others recognize them
#define ANSWER_AM      0.2f

#define FSK_RATE     300   // Bits per second, while negotiating
#define INFO_RATE    600   // Bits per second, while ranging

#define PROBE_STEPS  320   // Samples until the probe repeats (20 ms)
#define PROBE_HZ     150   // Space between its tones

// Loudness of each sound, where 1 is as loud as possible.  The other end sounds further away.
#define LEVEL_DIAL_TONE 0.80f // Of their harmonics
#define LEVEL_RING      0.80f
#define LEVEL_DTMF      0.42f // Each of two tones
#define LEVEL_BUSY      0.45f
#define LEVEL_VOICE     0.95f // Of the recording, which should already be as loud as possible
#define LEVEL_ANSWER    0.50f
#define LEVEL_NEAR      0.42f
#define LEVEL_FAR       0.27f
#define LEVEL_PROBE     1.25f // Relative to the modem's level.  The first part is twice as loud.
#define LEVEL_HISS      0.006f
#define LEVEL_CLICK     0.55f

typedef enum {
    QUIET,
    // These are from the telephone network
    DIAL_TONE,
    DIGIT,
    RING,
    BUSY,
    VOICE,
    // These are from either modem.  A, B, C, and D are symbols, each a quarter turn from the last.
    ANSWER,
    AA,
    CC,
    AC,
    CA,
    AB,
    CD,
    TRAIN_2,  // A or C, scrambled
    TRAIN_4,  // A, B, C, or D, scrambled
    DATA,     // Any symbol
    // These are only from V.34 modems
    ANSWER_AM_TONE,
    MENU,     // A list of what the modem supports (CM and JM in V.8)
    MENU_END, // (CJ)
    INFO,     // What it learned about the line, as a tone that flips phase for each 1 bit
    TONE,     // The same tone, steady
    TONE_FLIP,
    PROBE_LOUD,
    PROBE,
    PP,       // A repeating sequence of 48 symbols that's spread evenly over all frequencies
} sound_t;

typedef struct {
    modem_scene_t scene;
    uint8_t near;
    uint8_t far;
    uint16_t ms;
    char digit;
    bool click; // Begin with a click, as the other modem answers
} step_t;

// Most steps have neither a digit nor a click.
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

#define DIAL(number) \
    { MODEM_DIALING, DIGIT, QUIET, DTMF_ON_MS, number }, \
    { MODEM_DIALING, QUIET, QUIET, DTMF_OFF_MS }

// Each call is assembled from these: dialing, and then either a busy signal, or some rings and an
// answer from a modem or a person.  782-7626 spells STARMAN.
static const step_t dialing_steps[] = {
    { MODEM_OFF_HOOK,    QUIET,   QUIET,      250 },
    { MODEM_DIAL_TONE,   QUIET,   DIAL_TONE, 1500 },
    { MODEM_DIALING,     QUIET,   QUIET,       60 },
    DIAL('7'), DIAL('8'), DIAL('2'), DIAL('7'), DIAL('6'), DIAL('2'), DIAL('6'),
    { MODEM_WAITING,     QUIET,   QUIET,      950 },
};

static const step_t busy_steps[] = {
    { MODEM_BUSY,        QUIET,   BUSY,       500 },
    { MODEM_WAITING,     QUIET,   QUIET,      500 },
    { MODEM_BUSY,        QUIET,   BUSY,       500 },
    { MODEM_WAITING,     QUIET,   QUIET,      500 },
    { MODEM_BUSY,        QUIET,   BUSY,       500 },
    { MODEM_WAITING,     QUIET,   QUIET,      500 },
};

static const step_t ring_steps[] = {
    { MODEM_RINGING,     QUIET,   RING,      2000 },
};

// This is really 4 seconds, but that's a long time to watch a dark star.
static const step_t ring_gap_steps[] = {
    { MODEM_WAITING,     QUIET,   QUIET,     2000 },
};

static const step_t answer_steps[] = {
    { MODEM_WAITING,     QUIET,   QUIET,      700 },
    { MODEM_WAITING,     QUIET,   QUIET,      600, .click = true },
};

static const step_t pick_up_steps[] = {
    { MODEM_WAITING,     QUIET,   QUIET,      700 },
    { MODEM_PERSON,      QUIET,   QUIET,      500, .click = true },
};

static const step_t hang_up_steps[] = {
    { MODEM_PERSON,      QUIET,   QUIET,      400 },
    { MODEM_PERSON,      QUIET,   QUIET,      600, .click = true },
};

static const step_t v32bis_steps[] = {
    // We begin to reply while the other modem is still sending its answer tone.
    { MODEM_ANSWER_TONE, QUIET,   ANSWER,    1900 },
    { MODEM_ANSWER_TONE, AA,      ANSWER,    1000 },

    // Each modem flips, and times how long it takes for the other to flip in reply.
    { MODEM_RANGING,     AA,      QUIET,       75 },
    { MODEM_RANGING,     AA,      AC,         420 },
    { MODEM_RANGING,     AA,      CA,          60 },
    { MODEM_RANGING,     CC,      CA,         160 },
    { MODEM_RANGING,     CC,      AC,          60 },
    { MODEM_RANGING,     QUIET,   AC,         120 },
    { MODEM_RANGING,     QUIET,   QUIET,       20 },

    // They take turns to train on the sound of each other.  256 symbols of AB and 16 of CD are
    // required; the length of the rest varies.
    { MODEM_TRAINING,    QUIET,   AB,         107 },
    { MODEM_TRAINING,    QUIET,   CD,           7 },
    { MODEM_TRAINING,    QUIET,   TRAIN_2,    107 },
    { MODEM_TRAINING,    QUIET,   TRAIN_4,   1000 },
    { MODEM_TRAINING,    AB,      QUIET,      107 },
    { MODEM_TRAINING,    CD,      QUIET,        7 },
    { MODEM_TRAINING,    TRAIN_2, QUIET,      107 },
    { MODEM_TRAINING,    TRAIN_4, QUIET,     1250 },
    { MODEM_TRAINING,    QUIET,   AB,         107 },
    { MODEM_TRAINING,    QUIET,   CD,           7 },
    { MODEM_TRAINING,    QUIET,   TRAIN_2,    107 },
    { MODEM_TRAINING,    QUIET,   TRAIN_4,    750 },

    // Connected!  The speaker stays on just long enough to hear it.
    { MODEM_DATA,        DATA,    DATA,      1700 },
};

static const step_t v34_steps[] = {
    { MODEM_ANSWER_TONE, QUIET,   ANSWER_AM_TONE, 2000 },

    // Each repeats its list until it has heard the other's twice.
    { MODEM_NEGOTIATING, MENU,    ANSWER_AM_TONE,  500 },
    { MODEM_NEGOTIATING, MENU,    MENU,       667 },
    { MODEM_NEGOTIATING, MENU_END, MENU,      100 },
    { MODEM_NEGOTIATING, QUIET,   QUIET,       75 },

    // Each flips, and times how long it takes for the other to flip in reply.  Then the other
    // modem probes the line.
    { MODEM_RANGING,     INFO,    INFO,        82 },
    { MODEM_RANGING,     TONE,    TONE,        90 },
    { MODEM_RANGING,     TONE,    TONE_FLIP,   40 },
    { MODEM_RANGING,     TONE_FLIP, TONE_FLIP, 10 },
    { MODEM_RANGING,     QUIET,   TONE_FLIP,   40 },
    { MODEM_RANGING,     QUIET,   TONE,        10 },
    { MODEM_PROBING,     QUIET,   PROBE_LOUD, 160 },
    { MODEM_PROBING,     QUIET,   PROBE,      440 },
    { MODEM_PROBING,     TONE,    PROBE,       60 },

    // The same again, but we probe the line.
    { MODEM_RANGING,     TONE,    TONE,        70 },
    { MODEM_RANGING,     TONE,    TONE_FLIP,   40 },
    { MODEM_RANGING,     TONE_FLIP, TONE_FLIP, 10 },
    { MODEM_PROBING,     PROBE_LOUD, QUIET,   160 },
    { MODEM_PROBING,     PROBE,   QUIET,      440 },
    { MODEM_PROBING,     PROBE,   TONE,        60 },
    { MODEM_RANGING,     INFO,    TONE,       182 },
    { MODEM_RANGING,     QUIET,   INFO,       117 },
    { MODEM_RANGING,     QUIET,   QUIET,       70 },

    // They take turns to train on the sound of each other, and then train together.  These are
    // 128 symbols of AB, 16 of CD, and 288 of PP.
    { MODEM_TRAINING,    QUIET,   AB,          40 },
    { MODEM_TRAINING,    QUIET,   CD,           5 },
    { MODEM_TRAINING,    QUIET,   PP,          90 },
    { MODEM_TRAINING,    QUIET,   TRAIN_4,   1000 },
    { MODEM_TRAINING,    AB,      QUIET,       40 },
    { MODEM_TRAINING,    CD,      QUIET,        5 },
    { MODEM_TRAINING,    PP,      QUIET,       90 },
    { MODEM_TRAINING,    TRAIN_4, QUIET,     1000 },
    { MODEM_TRAINING,    TRAIN_4, AB,          40 },
    { MODEM_TRAINING,    TRAIN_4, CD,           5 },
    { MODEM_TRAINING,    TRAIN_4, TRAIN_4,    700 },

    { MODEM_DATA,        DATA,    DATA,      1700 },
};

typedef struct {
    const step_t* steps; // Once the other modem answers
    uint8_t total_steps;
    uint16_t carrier_hz;
    uint8_t pulse_phases; // There are this many samples...
    uint8_t pulse_step;   // ...in this many symbols
} standard_t;

static const standard_t standards[] = {
    [MODEM_V32BIS] = { v32bis_steps, sizeof(v32bis_steps) / sizeof(step_t), 1800, 20, 3 },
    [MODEM_V34]    = { v34_steps,    sizeof(v34_steps) / sizeof(step_t),    1920, 5,  1 },
};

typedef struct {
    float real;
    float imaginary;
} symbol_t;

// One end of the call
typedef struct {
    symbol_t history[PULSE_TAPS]; // Most recent first
    uint32_t scrambler;
    uint32_t count;
    uint32_t carrier;             // Phase, where a full turn is 2^32
    uint8_t tap;                  // Where the scrambler feeds back, which differs at each end
    uint8_t sound;
    uint32_t sound_start;         // In samples
    uint32_t tones[2];            // Phase
    float sign;                   // Of the tone, which flips between 1 and -1
    float last_sign;
    uint32_t flip_start;          // In samples
} modem_t;

typedef struct {
    float sine[SINE_STEPS];
    float pulse[PULSE_MAX_PHASES][PULSE_TAPS];
    float probe[PROBE_STEPS];
    const standard_t* standard;
    step_t steps[MAX_STEPS];
    uint8_t total_steps;
    const uint8_t* voice;
    size_t voice_size;
    uint32_t voice_start_ms;
    modem_t near;
    modem_t far;
    uint32_t tones[2];   // Phase
    uint32_t sample;     // Since the beginning
    uint32_t step_start; // In samples
    uint32_t step_end;
    uint32_t noise;
    uint8_t step;
    uint8_t pulse_phase;
    float click;
} call_t;

static call_t* call = NULL;


static uint32_t samples_from_ms(uint32_t ms) {
    return ms * (MODEM_AUDIO_RATE / 1000);
}


static float sine(uint32_t phase) {
    return call->sine[phase / (UINT32_MAX / SINE_STEPS + 1)];
}


static float tone(uint32_t* phase, float hz) {
    *phase += (uint32_t)(hz * (4294967296.0f / MODEM_AUDIO_RATE));
    return sine(*phase);
}


// xorshift32, between -1 and 1
static float hiss(void) {
    call->noise ^= call->noise << 13;
    call->noise ^= call->noise >> 17;
    call->noise ^= call->noise << 5;
    return (int32_t)call->noise / 2147483648.0f;
}


// A root-raised-cosine pulse, which keeps the signal between about 500 and 3100 Hz to fit in a
// phone call (or a little more for V.34).  Time is in symbols.
static float pulse_shape(float time) {
    const float r = PULSE_ROLLOFF;
    float edge = 4.0f * r * time;

    if (fabsf(time) < 0.0001f)
        return 1.0f - r + 4.0f * r / PI;
    if (fabsf(fabsf(edge) - 1.0f) < 0.0001f) {
        return r / sqrtf(2.0f) * ((1.0f + 2.0f / PI) * sinf(PI / (4.0f * r))
                                + (1.0f - 2.0f / PI) * cosf(PI / (4.0f * r)));
    }
    return (sinf(PI * time * (1.0f - r)) + edge * cosf(PI * time * (1.0f + r)))
        / (PI * time * (1.0f - edge * edge));
}


static uint8_t scrambled_bits(modem_t* modem, uint8_t total) {
    uint8_t bits = 0;

    for (uint8_t i = 0; i < total; i++) {
        // The modem sends all ones, which this scrambles.
        uint32_t bit = 1 ^ (modem->scrambler >> (modem->tap - 1)) ^ (modem->scrambler >> 22);
        modem->scrambler = (modem->scrambler << 1) | (bit & 1);
        bits = (bits << 1) | (bit & 1);
    }
    return bits;
}


static symbol_t next_symbol(modem_t* modem, uint8_t sound) {
    static const symbol_t quarters[] = {
        { -0.9487f, -0.3162f }, { 0.3162f, -0.9487f }, { 0.9487f, 0.3162f }, { -0.3162f, 0.9487f },
    };
    uint8_t odd = modem->count++ & 1;

    switch (sound) {
        case AA: return quarters[0];
        case CC: return quarters[2];
        case AC: return quarters[odd ? 2 : 0];
        case CA: return quarters[odd ? 0 : 2];
        case AB: return quarters[odd ? 1 : 0];
        case CD: return quarters[odd ? 3 : 2];
        case TRAIN_2: return quarters[scrambled_bits(modem, 1) ? 2 : 0];
        case TRAIN_4: return quarters[scrambled_bits(modem, 2)];
        case PP: {
            uint8_t i = (modem->count - 1) % 48;
            uint8_t k = i / 4;
            float turn = (k * (i % 4) + (k % 3 == 1 ? 4 : 0)) / 12.0f;
            uint32_t phase = (uint32_t)((turn - floorf(turn)) * 4294967296.0f);
            return (symbol_t) { sine(phase + (1u << 30)), sine(phase) };
        }
        case DATA:
            if (call->standard == &standards[MODEM_V34]) {
                // The symbols are a grid of several hundred, within a circle.
                while (1) {
                    int8_t x = scrambled_bits(modem, 5) * 2 - 31;
                    int8_t y = scrambled_bits(modem, 5) * 2 - 31;
                    if (x * x + y * y <= 1000)
                        return (symbol_t) { x / 22.36f, y / 22.36f };
                }
            }
            // The 128 symbols are a 12x12 grid with 2x2 missing from each corner.
            while (1) {
                uint8_t bits = scrambled_bits(modem, 8);
                int8_t x = (bits & 15) * 2 - 11;
                int8_t y = (bits >> 4) * 2 - 11;
                if (x <= 11 && y <= 11 && (abs(x) < 9 || abs(y) < 9))
                    return (symbol_t) { x / 9.0554f, y / 9.0554f };
            }
        default: return (symbol_t) { 0, 0 };
    }
}


static float modem_sample(modem_t* modem, uint8_t sound, bool new_symbol) {
    if (new_symbol) {
        memmove(&modem->history[1], &modem->history[0], sizeof(symbol_t) * (PULSE_TAPS - 1));
        modem->history[0] = next_symbol(modem, sound);
    }

    const float* pulse = call->pulse[call->pulse_phase];
    float real = 0, imaginary = 0;
    for (uint8_t i = 0; i < PULSE_TAPS; i++) {
        real += modem->history[i].real * pulse[i];
        imaginary += modem->history[i].imaginary * pulse[i];
    }

    modem->carrier += (uint32_t)(((uint64_t)call->standard->carrier_hz << 32) / MODEM_AUDIO_RATE);
    return real * sine(modem->carrier + (1u << 30)) - imaginary * sine(modem->carrier);
}


// Fade the ends of a tone so that it doesn't click
static float envelope(uint32_t ms) {
    const float fade = samples_from_ms(ms);
    float from_start = (call->sample - call->step_start) / fade;
    float from_end = (call->step_end - call->sample) / fade;
    float level = fminf(from_start, from_end);
    return level < 1.0f ? level : 1.0f;
}


// Replace a pair of tones, which are too low for the speaker, with their harmonics.  It fades quickly
// below its resonance at 800 Hz, so it can barely play the dial tone.  The harmonics beat together
// like the original tones do, so we still hear the low pitch even though it's missing.  The input
// and output are between -1 and 1.
static float harmonics(float value) {
    float second = 2.0f * value * value - 0.5f;
    float third = value * (4.0f * value * value - 3.0f);
    return tanhf(second + third); // Overdriven, to be about as loud as dialing
}


// At this many samples into the recording, or 0 outside it
static float voice_at(int32_t sample) {
    size_t i = (size_t)sample * 2;
    if (sample < 0 || i + 1 >= call->voice_size)
        return 0;
    // It may not be aligned to 16 bits.
    int16_t value = (int16_t)(call->voice[i] | call->voice[i + 1] << 8);
    return value / 32768.0f * LEVEL_VOICE;
}


static float voice_sample(void) {
    return voice_at(call->sample - call->step_start);
}


// How loud the voice is over the 32 ms that end at this time in the call
static float voice_loudness(uint32_t ms) {
    const int32_t window = samples_from_ms(32);
    int32_t end = samples_from_ms(ms) - samples_from_ms(call->voice_start_ms);
    float sum = 0;

    if (call->voice == NULL || end <= 0 || end - window >= (int32_t)(call->voice_size / 2))
        return 0;
    for (int32_t i = end - window; i < end; i++) {
        float value = voice_at(i);
        sum += value * value;
    }
    return sqrtf(sum / window);
}


static float network_sample(uint8_t sound, char digit) {
    static const uint16_t rows[] = { 697, 770, 852, 941 };
    static const uint16_t columns[] = { 1209, 1336, 1477 };
    float low, high, level;

    switch (sound) {
        case DIAL_TONE:
            low = 350, high = 440, level = LEVEL_DIAL_TONE;
            break;
        case RING:
            low = 440, high = 480, level = LEVEL_RING;
            break;
        case BUSY:
            low = 480, high = 620, level = LEVEL_BUSY;
            break;
        case VOICE:
            return voice_sample();
        case DIGIT: {
            uint8_t key = digit == '0' ? 10 : digit - '1';
            low = rows[key / 3], high = columns[key % 3], level = LEVEL_DTMF;
            break;
        }
        default:
            return 0;
    }

    float value = tone(&call->tones[0], low) + tone(&call->tones[1], high);
    if (sound == DIGIT)
        return value * level * envelope(4);
    // The speaker can play this one, if only just.  Its harmonics would growl like a klaxon.
    if (sound == BUSY)
        return value * level * envelope(10);
    return harmonics(value / 2.0f) * level * envelope(20);
}


static float answer_sample(uint8_t sound, uint32_t elapsed) {
    float level = LEVEL_ANSWER * fminf(1.0f, elapsed / (float)samples_from_ms(4));

    if (sound == ANSWER_AM_TONE)
        level *= 1.0f + ANSWER_AM * tone(&call->tones[1], ANSWER_AM_HZ);
    if ((elapsed / samples_from_ms(MODEM_ANSWER_FLIP_MS)) & 1)
        level = -level;
    return tone(&call->tones[0], 2100) * level;
}


// One bit of a list of what the modem supports, per V.8
static uint8_t menu_bit(uint32_t index) {
    static const uint8_t octets[] = {
        0xE0, // Begins each list
        0xC1, // This is a data call
        0x45, // V.34
        0x13, // V.32bis and V.22bis
        0x90, // V.21
        0x2A, // V.42 error correction
    };
    index %= 10 + sizeof(octets) * 10;
    if (index < 10)
        return 1;

    uint8_t position = index % 10;
    if (position == 0 || position == 9)
        return position == 9; // Start and stop bits
    return (octets[index / 10 - 1] >> (position - 1)) & 1;
}


static void flip(modem_t* modem) {
    modem->last_sign = modem->sign;
    modem->sign = -modem->sign;
    modem->flip_start = call->sample;
}


// The signals that V.34 modems use before they know enough about the line to send symbols
static float v34_sample(modem_t* modem, uint32_t elapsed) {
    const bool answering = modem == &call->far;

    switch (modem->sound) {
        case MENU:
        case MENU_END: {
            uint32_t index = elapsed * FSK_RATE / MODEM_AUDIO_RATE;
            uint8_t bit = modem->sound == MENU ? menu_bit(index) : index % 10 == 9;
            return tone(&modem->tones[0], (answering ? 1650 : 980) + (bit ? 0 : 200));
        }
        case INFO:
        case TONE:
        case TONE_FLIP: {
            const uint32_t length = MODEM_AUDIO_RATE / INFO_RATE;
            uint32_t index = elapsed * INFO_RATE / MODEM_AUDIO_RATE;
            bool new_bit = elapsed == 0 || index != (elapsed - 1) * INFO_RATE / MODEM_AUDIO_RATE;

            if (modem->sound == INFO && new_bit) {
                // All begin with the same 12 bits.
                if (index < 12 ? (0xF72 >> (11 - index)) & 1 : scrambled_bits(modem, 1))
                    flip(modem);
            }

            float amount = fminf(1.0f, (call->sample - modem->flip_start) / (float)length);
            amount = 0.5f - 0.5f * cosf(PI * amount);
            float sign = modem->last_sign + (modem->sign - modem->last_sign) * amount;
            if (!answering)
                return tone(&modem->tones[0], 1200) * sign;
            // The other end adds a steady tone.
            return tone(&modem->tones[0], 2400) * sign * 0.89f + tone(&modem->tones[1], 1800) * 0.45f;
        }
        case PROBE_LOUD:
            return call->probe[call->sample % PROBE_STEPS] * LEVEL_PROBE;
        case PROBE:
            return call->probe[call->sample % PROBE_STEPS] * LEVEL_PROBE * 0.5f;
        default:
            return 0;
    }
}


static float end_sample(modem_t* modem, const step_t* step, bool new_symbol) {
    uint8_t sound = modem == &call->near ? step->near : step->far;

    if (sound != modem->sound) {
        if ((sound == TONE && modem->sound == TONE_FLIP) || (sound == TONE_FLIP && modem->sound == TONE))
            flip(modem);
        modem->sound = sound;
        modem->sound_start = call->sample;
    }

    uint32_t elapsed = call->sample - modem->sound_start;
    if (sound == ANSWER || sound == ANSWER_AM_TONE)
        return answer_sample(sound, elapsed);

    float level = modem == &call->near ? LEVEL_NEAR : LEVEL_FAR;
    return (modem_sample(modem, sound, new_symbol) + v34_sample(modem, elapsed)) * level;
}


static int16_t next_sample(void) {
    const standard_t* standard = call->standard;
    const step_t* step = &call->steps[call->step];

    if (call->sample == call->step_start && step->click)
        call->click = LEVEL_CLICK;

    bool new_symbol = false;
    call->pulse_phase += standard->pulse_step;
    if (call->pulse_phase >= standard->pulse_phases) {
        call->pulse_phase -= standard->pulse_phases;
        new_symbol = true;
    }

    float value = network_sample(step->near, step->digit) + network_sample(step->far, 0);
    value += end_sample(&call->near, step, new_symbol);
    value += end_sample(&call->far, step, new_symbol);
    value += hiss() * (LEVEL_HISS + call->click);
    call->click *= 0.975f;

    call->sample++;
    if (call->sample >= call->step_end) {
        call->step++;
        call->step_start = call->step_end;
        if (call->step < call->total_steps)
            call->step_end += samples_from_ms(call->steps[call->step].ms);
    }

    value = value > 1.0f ? 1.0f : (value < -1.0f ? -1.0f : value);
    return value * INT16_MAX;
}


// One cycle of every tone in the probe.  Some are skipped to leave room for the modems' own tones.
// They're offset by half a turn in places, so that the peaks don't all align.
static void probe_init(void) {
    static const int8_t signs[] = {
        // 150 Hz, 300 Hz, 450 Hz, ... 3750 Hz
        1, -1, 1, 1, 1, 0, 1, 0, 1, 1, -1, 0, 1, 1, -1, 0, 1, -1, 1, -1, -1, -1, -1, 1, 1,
    };
    const uint8_t total = sizeof(signs);
    const float scale = 1.0f / sqrtf(total - 4); // As loud as a single tone

    for (uint8_t i = 0; i < total; i++) {
        uint32_t step = (uint32_t)(((uint64_t)(i + 1) * PROBE_HZ << 32) / MODEM_AUDIO_RATE);
        for (uint16_t j = 0; j < PROBE_STEPS; j++) {
            call->probe[j] += signs[i] * scale * sine(step * j + (1u << 30));
        }
    }
}


static void add_steps(const step_t* steps, uint8_t total) {
    for (uint8_t i = 0; i < total && call->total_steps < MAX_STEPS; i++) {
        call->steps[call->total_steps++] = steps[i];
    }
}

#define ADD_STEPS(steps) add_steps(steps, sizeof(steps) / sizeof(steps[0]))


static void add_voice(const modem_plan_t* plan) {
    const step_t step = {
        .scene = MODEM_PERSON,
        .near = QUIET,
        .far = VOICE,
        .ms = plan->voice_size / sizeof(int16_t) / (MODEM_AUDIO_RATE / 1000),
    };
    call->voice = plan->voice;
    call->voice_size = plan->voice_size;
    call->voice_start_ms = modem_audio_length_ms();
    add_steps(&step, 1);
}


// Returns false if there isn't enough memory
bool modem_audio_begin(const modem_plan_t* plan) {
    modem_audio_end();
    call = calloc(1, sizeof(call_t));
    if (call == NULL)
        return false;
    call->standard = &standards[plan->standard];

    ADD_STEPS(dialing_steps);
    if (plan->outcome == MODEM_LINE_BUSY) {
        ADD_STEPS(busy_steps);
    }
    else {
        for (uint8_t i = 0; i < plan->rings; i++) {
            if (i > 0)
                ADD_STEPS(ring_gap_steps);
            ADD_STEPS(ring_steps);
        }
    }
    if (plan->outcome == MODEM_CONNECTS) {
        ADD_STEPS(answer_steps);
        add_steps(call->standard->steps, call->standard->total_steps);
    }
    else if (plan->outcome == MODEM_WRONG_NUMBER) {
        ADD_STEPS(pick_up_steps);
        add_voice(plan);
        ADD_STEPS(hang_up_steps);
    }

    for (uint16_t i = 0; i < SINE_STEPS; i++) {
        call->sine[i] = sinf(2.0f * PI * i / SINE_STEPS);
    }
    for (uint8_t phase = 0; phase < call->standard->pulse_phases; phase++) {
        for (uint8_t tap = 0; tap < PULSE_TAPS; tap++) {
            float time = tap - PULSE_TAPS / 2 + phase / (float)call->standard->pulse_phases;
            call->pulse[phase][tap] = pulse_shape(time);
        }
    }

    if (plan->standard == MODEM_V34)
        probe_init();

    call->noise = 1;
    call->near.sign = call->near.last_sign = 1;
    call->far.sign = call->far.last_sign = 1;
    call->near.scrambler = 0x2AAAAA;
    call->near.tap = 18;
    call->far.scrambler = 0x155555;
    call->far.tap = 5;
    call->step_end = samples_from_ms(call->steps[0].ms);
    return true;
}


// Continue from the previous samples.  Returns fewer than requested once the call is over.
size_t modem_audio_render(int16_t* samples, size_t total) {
    size_t count = 0;

    while (count < total && call->step < call->total_steps) {
        samples[count++] = next_sample();
    }
    return count;
}


void modem_audio_end(void) {
    free(call);
    call = NULL;
}


// Of the current call
uint32_t modem_audio_length_ms(void) {
    uint32_t ms = 0;

    for (uint8_t i = 0; i < call->total_steps; i++) {
        ms += call->steps[i].ms;
    }
    return ms;
}


modem_moment_t modem_audio_moment(uint32_t ms) {
    const step_t* steps = call->steps;
    uint32_t start = 0, scene_start = 0;

    for (uint8_t i = 0; i < call->total_steps; i++) {
        const step_t* step = &steps[i];
        if (i == 0 || steps[i - 1].scene != step->scene)
            scene_start = start;
        if (ms < start + step->ms) {
            return (modem_moment_t) {
                .scene = step->scene,
                .scene_ms = ms - scene_start,
                .step_ms = ms - start,
                .digit = step->digit,
                .near = step->near != QUIET,
                .far = step->far != QUIET,
                .voice = voice_loudness(ms),
            };
        }
        start += step->ms;
    }
    return (modem_moment_t) { .scene = MODEM_DONE, .scene_ms = ms - start, .step_ms = ms - start };
}
