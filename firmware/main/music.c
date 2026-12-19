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
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <string.h>

#include "config.h"
#include "ext.h"

#include "music.h"

static const char *TAG = "starman-music";

static const char notes[][4] = {
   "C1", "C#1", "D1", "D#1", "E1", "F1", "F#1", "G1", "G#1", "A1", "A#1", "B1",
   "C2", "C#2", "D2", "D#2", "E2", "F2", "F#2", "G2", "G#2", "A2", "A#2", "B2",
   "C3", "C#3", "D3", "D#3", "E3", "F3", "F#3", "G3", "G#3", "A3", "A#3", "B3",
   "C4", "C#4", "D4", "D#4", "E4", "F4", "F#4", "G4", "G#4", "A4", "A#4", "B4",
   "C5", "C#5", "D5", "D#5", "E5", "F5", "F#5", "G5", "G#5", "A5", "A#5", "B5",
   "C6", "C#6", "D6", "D#6", "E6", "F6", "F#6", "G6", "G#6", "A6", "A#6", "B6",
   "C7", "C#7", "D7", "D#7", "E7", "F7", "F#7", "G7", "G#7", "A7", "A#7", "B7",
   "C8", "C#8", "D8", "D#8", "E8", "F8", "F#8", "G8", "G#8", "A8", "A#8", "B8",
   "C9", "C#9", "D9", "D#9", "E9", "F9", "F#9", "G9", "G#9", "A9", "A#9", "B9",
   "C10", "C#10", "D10", "D#10", "E10", "F10", "F#10", "G10", "G#10", "A10", "A#10", "B10",
   "C11", "C#11", "D11", "D#11", "E11", "F11", "F#11", "G11", "G#11", "A11", "A#11", "B11",
   "C12", "C#12", "D12", "D#12", "E12", "F12", "F#12", "G12",
};

// Table of midi note frequencies times 8
//   They are times 8 for greater accuracy.
//   Generated from Excel by =ROUND(8*440/32*(2^((x-9)/12)),0) for 0<x<128
static const uint32_t freqs[] = {
   // C1,    C#1,    D#,   D#1,    E1,    F1,   F#1,    G1,   G#1,   A1,    A#1,    B1,
      33,     35,    37,    39,    41,    44,    46,    49,   52,    55,     58,    62,
   // C2,    C#2,    D2,   D#2,    E2,    F2,   F#2,    G2,   G#2,    A2,   A#2,    B2,
      65,     69,    73,    78,    82,    87,    92,    98,   104,   110,   117,   123,   // 0..11
   // C3,    C#3,    D3,   D#3,    E3,    F3,   F#3,    G3,   G#3,    A3,   A#3,    B3, 
     131,    139,   147,   156,   165,   175,   185,   196,   208,   220,   233,   247,   // 12..23
   // C4,    C#4,    D4,   D#4,    E4,    F4,   F#4,    G4,   G#4,    A4,   A#4,    B4, 
     262,    277,   294,   311,   330,   349,   370,   392,   415,   440,   466,   494,   // 24..35
   // C5,    C#5,    D5,   D#5,    E5,    F5,   F#5,    G5,   G#5,    A5,   A#5,    B5, 
     523,    554,   587,   622,   659,   698,   740,   784,   831,   880,   932,   988,   // 36..47
   // C6,    C#6,    D6,   D#6,    E6,    F6,   F#6,    G6,   G#6,    A6,   A#6,    B6, 
    1047,   1109,  1175,  1245,  1319,  1397,  1480,  1568,  1661,  1760,  1865,  1976,   // 48..59
   // C7,    C#7,    D7,   D#7,    E7,    F7,   F#7,    G7,   G#7,    A7,   A#7,    B7, 
    2093,   2217,  2349,  2489,  2637,  2794,  2960,  3136,  3322,  3520,  3729,  3951,   // 60..71
   // C8,    C#8,    D8,   D#8,    E8,    F8,   F#8,    G8,   G#8,    A8,   A#8,    B8, 
    4186,   4435,  4699,  4978,  5274,  5588,  5920,  6272,  6645,  7040,  7459,  7902,   // 72..83
   // C9,    C#9,    D9,   D#9,    E9,    F9,   F#9,    G9,   G#9,    A9,   A#9,    B9, 
    8372,   8870,  9397,  9956, 10548, 11175, 11840, 12544, 13290, 14080, 14917, 15804,   // 84..95
   // C10,  C#10,   D10,  D#10,   E10,   F10,  F#10,   G10,  G#10,   A10,  A#10,   B10, 
    16744, 17740, 18795, 19912, 21096, 22351, 23680, 25088, 26580, 28160, 29834, 31609,  // 96..107
   // C11,  C#11,   D11,  D#11,   E11,   F11,  F#11,   G11,  G#11,   A11,  A#11,   B11, 
    33488, 35479, 37589, 39824, 42192, 44701, 47359, 50175, 53159, 56320, 59669, 63217, // 108..119
   // C12,  C#12,   D12,  D#12,   E12,   F12,  F#12,    G12,
    66976, 70959, 75178, 79649, 84385, 89402, 94719, 100351                             // 120..127
   };

// Pulse width for every tone, in counts of the 13-bit LEDC timer (8192 = 100%).
// 4096 is a 50% square wave; 2048 is a thinner, more NES-like 25% pulse.
#define MUSIC_DUTY 4096

static ledc_timer_config_t* ledc_timer;
static ledc_channel_config_t* ledc_channel;

uint8_t _tune_speed = 100;
volatile const byte *score_start = 0;
volatile const byte *score_cursor = 0;
volatile bool music_playing = false;
static bool volume_present = false;
static bool (*callback_func)(uint32_t) = NULL;
static void (*event_callback_func)(const music_event_t*) = NULL;

// Waits are timed against the clock from the start of playback, so the time spent playing
// notes doesn't slow the song down, and waits aren't rounded to a FreeRTOS tick (10 ms).
#define MUSIC_MAX_LATE_US 100000 // Don't rush to catch up if we're later than this

static esp_timer_handle_t wait_timer = NULL;
static SemaphoreHandle_t wait_done = NULL;
static int64_t next_event_time = 0;
static music_chord_t chord;

static void music_stepscore(void);
static void music_stopscore(void);

// A sound effect borrows the last channel from the score while it plays, as on the NES, and the
// score's note comes back when it's done.  Its timer runs in the esp_timer task, so sfx_lock
// guards the channel and the state below.
#define SFX_CHANNEL (MUSIC_MAX_CHANNELS - 1)

static music_sfx_tick_t sfx_ticks[MUSIC_SFX_MAX_MS];
static uint16_t sfx_count;
static int64_t sfx_started_us;
static bool sfx_active = false;
static music_sfx_tick_t sfx_current;  // What the effect has put on the channel
static uint32_t sfx_score_hz = 0;     // The score's note on the channel, 0 when it's silent
static SemaphoreHandle_t sfx_lock = NULL;
static esp_timer_handle_t sfx_timer = NULL;

static inline void music_test_chords(void) {
    
    int total = sizeof(freqs) / sizeof(uint32_t);

    for (int i = 36; i < total - 10; i++) {

        ESP_LOGD(TAG, "Music note %d: %s %dhz", i, notes[i], freqs[i]);
        ledc_set_freq(ledc_channel[0].speed_mode, ledc_timer[0].timer_num, freqs[i]);
        ledc_set_duty(ledc_channel[0].speed_mode, ledc_channel[0].channel, MUSIC_DUTY);
        ledc_update_duty(ledc_channel[0].speed_mode, ledc_channel[0].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: %s %dhz, %s %dhz", i, notes[i], freqs[i], notes[i+4], freqs[i+4]);
        ledc_set_freq(ledc_channel[1].speed_mode, ledc_timer[1].timer_num, freqs[i+4]);
        ledc_set_duty(ledc_channel[1].speed_mode, ledc_channel[1].channel, MUSIC_DUTY);
        ledc_update_duty(ledc_channel[1].speed_mode, ledc_channel[1].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: %s %dhz, %s %dhz, %s %dhz", i, notes[i], freqs[i], notes[i+4], freqs[i+4], notes[i+7], freqs[i+7]);
        ledc_set_freq(ledc_channel[2].speed_mode, ledc_timer[2].timer_num, freqs[i+7]);
        ledc_set_duty(ledc_channel[2].speed_mode, ledc_channel[2].channel, MUSIC_DUTY);
        ledc_update_duty(ledc_channel[2].speed_mode, ledc_channel[2].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: %s %dhz, %s %dhz, %s %dhz, %s %dhz", i, notes[i], freqs[i], notes[i+4], freqs[i+4], notes[i+7], freqs[i+7], notes[i+12], freqs[i+12]);
        ledc_set_freq(ledc_channel[3].speed_mode, ledc_timer[3].timer_num, freqs[i+12]);
        ledc_set_duty(ledc_channel[3].speed_mode, ledc_channel[3].channel, MUSIC_DUTY);
        ledc_update_duty(ledc_channel[3].speed_mode, ledc_channel[3].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: %s %dhz, %s %dhz, %s %dhz", i, notes[i+4], freqs[i+4], notes[i+7], freqs[i+7], notes[i+12], freqs[i+12]);
        ledc_set_duty(ledc_channel[0].speed_mode, ledc_channel[0].channel, 0);
        ledc_update_duty(ledc_channel[0].speed_mode, ledc_channel[0].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: %s %dhz, %s %dhz", i, notes[i+7], freqs[i+7], notes[i+12], freqs[i+12]);
        ledc_set_duty(ledc_channel[1].speed_mode, ledc_channel[1].channel, 0);
        ledc_update_duty(ledc_channel[1].speed_mode, ledc_channel[1].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: %s %dhz", i, notes[i+12], freqs[i+12]);
        ledc_set_duty(ledc_channel[2].speed_mode, ledc_channel[2].channel, 0);
        ledc_update_duty(ledc_channel[2].speed_mode, ledc_channel[2].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);

        ESP_LOGD(TAG, "Music note %d: ", i );
        ledc_set_duty(ledc_channel[3].speed_mode, ledc_channel[3].channel, 0);
        ledc_update_duty(ledc_channel[3].speed_mode, ledc_channel[3].channel);
        vTaskDelay(1000 / portTICK_PERIOD_MS * 0.5);
    }

    ESP_LOGD(TAG, "Music off");
    for (int i = 0; i < MUSIC_MAX_CHANNELS; i++) {
        ledc_set_duty(ledc_channel[i].speed_mode, ledc_channel[i].channel, 0);
        ledc_update_duty(ledc_channel[i].speed_mode, ledc_channel[i].channel);
    }
}


void music_callback(bool (*callback)(uint32_t)) {
    callback_func = callback;
}


// The callback is run in the same task that's playing the music, so it must not block.
void music_event_callback(void (*callback)(const music_event_t*)) {
    event_callback_func = callback;
}


static void music_send_event(music_event_t* event) {
    void (*callback)(const music_event_t*) = event_callback_func;

    event->time_us = esp_timer_get_time();
    if (callback != NULL)
        callback(event);
}


static void music_wait_timer_callback(void* arg) {
    xSemaphoreGive(wait_done);
}


static void music_wait(uint32_t ms) {
    int64_t now = esp_timer_get_time();

    next_event_time += (int64_t)ms * 1000;
    if (now - next_event_time > MUSIC_MAX_LATE_US)
        next_event_time = now;
    if (next_event_time <= now)
        return;

    // Ensure that nothing is left over from the previous wait.
    esp_timer_stop(wait_timer);
    xSemaphoreTake(wait_done, 0);

    esp_timer_start_once(wait_timer, next_event_time - now);

    // The timer should always wake us first.  The timeout ensures that we can't be stuck.
    xSemaphoreTake(wait_done, (next_event_time - now) / 1000 / portTICK_PERIOD_MS + 2);
}


// Read through a score, without playing it, to learn about the song.
static void music_analyze_score(const byte* score, uint32_t start_time, music_song_t* song) {
    uint16_t counts[128] = {0};
    uint32_t total = 0;
    const byte* ptr = score;

    memset(song, 0, sizeof(music_song_t));

    while (1) {
        if (ptr == score + start_time)
            song->start_ms = song->duration_ms;

        byte cmd = *ptr++;
        byte opcode = cmd & 0xf0;

        if (cmd < 0x80) {
            song->duration_ms += ((uint32_t)cmd << 8) | *ptr++;
        }
        else if (opcode == CMD_PLAYNOTE) {
            byte note = *ptr++ & 0x7f;
            if (volume_present)
                ptr++;
            if ((cmd & 0x0f) < MUSIC_MAX_CHANNELS) {
                counts[note]++;
                total++;
            }
        }
        else if (opcode == CMD_STOP || opcode == CMD_RESTART) {
            break;
        }
    }

    if (total == 0)
        return;

    // The median divides the bass from the melody.
    uint32_t seen = 0, melody_total = 0;
    bool found_lowest = false, found_median = false;
    for (uint8_t note = 0; note < 128; note++) {
        if (counts[note] == 0)
            continue;
        if (!found_lowest) {
            song->lowest = note;
            found_lowest = true;
        }
        song->highest = note;
        seen += counts[note];
        if (!found_median && seen > total / 2) {
            song->median = note;
            found_median = true;
        }
        if (found_median)
            melody_total += counts[note];
    }

    seen = 0;
    bool found_melody_lowest = false;
    for (uint8_t note = song->median; note < 128; note++) {
        if (counts[note] == 0)
            continue;
        seen += counts[note];
        if (!found_melody_lowest && seen > melody_total * 4 / 100) {
            song->melody_lowest = note;
            found_melody_lowest = true;
        }
        if (seen > melody_total * 96 / 100) {
            song->melody_highest = note;
            break;
        }
    }
}


// A frequency of 0, or a duty of 0, silences the channel
static void music_channel_write(byte chan, uint32_t freq, uint32_t duty) {
    if (freq == 0)
        duty = 0;
    if (duty > 0)
        ledc_set_freq(ledc_channel[chan].speed_mode, ledc_timer[chan].timer_num, freq);
    ledc_set_duty(ledc_channel[chan].speed_mode, ledc_channel[chan].channel, duty);
    ledc_update_duty(ledc_channel[chan].speed_mode, ledc_channel[chan].channel);
}


// The score's notes, which wait on the last channel while a sound effect has it
static void music_channel_score(byte chan, uint32_t freq) {
    if (chan != SFX_CHANNEL) {
        music_channel_write(chan, freq, MUSIC_DUTY);
        return;
    }

    xSemaphoreTake(sfx_lock, portMAX_DELAY);
    sfx_score_hz = freq;
    if (!sfx_active)
        music_channel_write(chan, freq, MUSIC_DUTY);
    xSemaphoreGive(sfx_lock);
}


static void music_playnote(byte chan, byte note) {
    uint32_t freq = freqs[note];

    if (chan >= MUSIC_MAX_CHANNELS)
        return;

    ESP_LOGD(TAG, "chan: %d\tnote: %s\tfreq: %d", chan, notes[note], freq);
    music_channel_score(chan, freq);
}


static void music_stopnote(byte chan) {
    if (chan >= MUSIC_MAX_CHANNELS)
        return;

    // ESP_LOGD(TAG, "chan: %d\tstop", chan);
    music_channel_score(chan, 0);
}


// Called by sfx_timer every millisecond while an effect plays
static void music_sfx_step(void* arg) {
    xSemaphoreTake(sfx_lock, portMAX_DELAY);
    if (sfx_active) {
        // Timed against the start, so a late callback doesn't stretch the effect
        int64_t ms = (esp_timer_get_time() - sfx_started_us) / 1000;
        if (ms >= sfx_count) {
            sfx_active = false;
            esp_timer_stop(sfx_timer);
            music_channel_write(SFX_CHANNEL, sfx_score_hz, MUSIC_DUTY);
        }
        else {
            music_sfx_tick_t tick = sfx_ticks[ms];
            if (tick.hz != sfx_current.hz || tick.duty != sfx_current.duty) {
                music_channel_write(SFX_CHANNEL, tick.hz, tick.duty);
                sfx_current = tick;
            }
        }
    }
    xSemaphoreGive(sfx_lock);
}


// Plays one pitch and pulse width per millisecond on the last channel, whether or not music is
// playing, and replaces any effect already playing.  The ticks are copied.  The amplifier must be
// unmuted.
void music_sfx_play(const music_sfx_tick_t* ticks, uint16_t count) {
    if (count > MUSIC_SFX_MAX_MS)
        count = MUSIC_SFX_MAX_MS;
    if (count == 0 || sfx_lock == NULL)
        return;

    xSemaphoreTake(sfx_lock, portMAX_DELAY);
    memcpy(sfx_ticks, ticks, count * sizeof(music_sfx_tick_t));
    sfx_count = count;
    sfx_started_us = esp_timer_get_time();
    sfx_current = ticks[0];
    music_channel_write(SFX_CHANNEL, ticks[0].hz, ticks[0].duty);
    if (!sfx_active) {
        sfx_active = true;
        esp_timer_start_periodic(sfx_timer, 1000);
    }
    xSemaphoreGive(sfx_lock);
}


bool music_sfx_playing(void) {
    return sfx_active;
}


uint32_t music_playscore(const byte* score) {
    return music_playscore_at_time(score, 0);
}


uint32_t music_playscore_at_time(const byte* score, uint32_t start_time) {
    music_header_t file_header;

    score_start = score;

    // Read header
    // look for the optional file header
    memcpy(&file_header, score, sizeof(music_header_t)); // copy possible header from PROGMEM to RAM
    if (file_header.id1 == 'P' && file_header.id2 == 't') { // validate it
        volume_present = file_header.f1 & HDR_F1_VOLUME_PRESENT;
        ESP_LOGD(TAG, "header: volume_present=%d, tones=%d", volume_present, file_header.num_tgens);
        score_start += file_header.hdr_length; // skip the whole header
    }
    score_cursor = score_start + start_time;
    music_playing = true;

    // Mute on the amplifier is active-low
    gpio_set_level(MUSIC_AMP_MUTE_GPIO, 1);

    music_event_t event = { .type = MUSIC_EVENT_START };
    music_analyze_score((const byte*)score_start, start_time, &event.song);
    music_send_event(&event);

    chord.total = 0;
    next_event_time = esp_timer_get_time();
    music_stepscore();  /* execute initial commands */

    // If the song stops early, return the current timestamp
    return (uint32_t)(score_cursor - score_start);
}


// Stay quiet for a while after a score has ended.  The current pattern continues to be drawn.
void music_rest(uint32_t ms) {
    music_wait(ms);
}


static void music_stepscore(void) {
    byte cmd, opcode, chan, note;
    uint32_t pos = (uint32_t)(score_cursor - score_start);
    unsigned duration;

    /* if CMD < 0x80, then the other 7 bits and the next byte are a 15-bit big-endian number of msec to wait */
    while (1) {
        cmd = *score_cursor++;
        ESP_LOGD(TAG, "cmd: %x", cmd);
        ext_led_flip();
        if (++pos % 200 == 0)
            ESP_LOGI(TAG, "Playing score at byte: %d", pos);

        if (cmd < 0x80) { /* wait count in msec. */
            duration = ((unsigned)cmd << 8) | (*score_cursor++);
            if (_tune_speed != 100)
                duration = (unsigned) (((unsigned long)duration * 100UL) / _tune_speed);

            ESP_LOGD(TAG, "wait: %d ms", duration);

            // Everything played since the last wait began at the same moment.
            if (chord.total > 0) {
                music_event_t event = { .type = MUSIC_EVENT_CHORD, .chord = chord };
                music_send_event(&event);
                chord.total = 0;
            }

            if (callback_func != NULL && music_playing) {
                bool stop = callback_func((uint32_t)(score_cursor - score_start));
                if (stop) {
                    music_stopscore();
                    break;
                }
            }

            music_wait(duration);
        }
        else {
            opcode = cmd & 0xf0;
            chan = cmd & 0x0f;

            if (opcode == CMD_STOPNOTE) { /* stop note */
                music_stopnote(chan);
            }
            else if (opcode == CMD_PLAYNOTE) { /* play note */
                note = *score_cursor++;
                if (volume_present) {
                    // TODO: find a way to implement volume, until then...
                    score_cursor++; // ... just ignore volume byte if present
                }

                if (chan < MUSIC_MAX_CHANNELS && chord.total < MUSIC_MAX_CHANNELS)
                    chord.notes[chord.total++] = note;

                // Note represented in score is offset by two octives above. Compensate.
                note -= 12*2;

                music_playnote(chan, note);
            }
            else if (opcode == CMD_RESTART) { /* restart score */
                score_cursor = score_start;
            }
            else if (opcode == CMD_TEMPO) { /* set tempo */
                _tune_speed = *score_cursor++;
            }
            else if (opcode == CMD_STOP) { /* stop score */
                music_stopscore();
                break;
            }
        }
    }
}


size_t music_get_score_length(const byte* score) {
    size_t len = 0;
    const byte* ptr = score;
    size_t max = 0xffff;

    // XXX: Be careful!  When scanning for the end, if a play-note byte in the
    // song 0xF0 or 240 ms, it'll cause premature ending of the song!
    while (*ptr != CMD_STOP && len < max) {
        len++;
        ptr++;
    }

    return len;
}


uint8_t music_gettempo(void) {
    return _tune_speed;
}


void music_settempo(uint8_t new_tempo) {
    _tune_speed = new_tempo;
}


static void music_stopscore(void) {
    gpio_set_level(MUSIC_AMP_MUTE_GPIO, 0);
    for (int i = 0; i < MUSIC_MAX_CHANNELS; i++)
        music_channel_score(i, 0);
    ext_led_off();

    ESP_LOGI(TAG, "done");

    music_playing = false;
}


void music_amp_unmute(void) {
    // Mute is active-low
    gpio_set_level(MUSIC_AMP_MUTE_GPIO, 1);
}



void music_amp_mute(void) {
    // Mute is active-low
    gpio_set_level(MUSIC_AMP_MUTE_GPIO, 0);
}


void music_play_note(music_notes_t note, float time) {
    uint8_t i = (uint8_t)note;
    ESP_LOGI(TAG, "Play note #%d: %s (%dhz) for %0.2f seconds", i, notes[i], freqs[i], time);
    ledc_set_freq(ledc_channel[0].speed_mode, ledc_timer[0].timer_num, freqs[i]);
    ledc_set_duty(ledc_channel[0].speed_mode, ledc_channel[0].channel, MUSIC_DUTY);
    ledc_update_duty(ledc_channel[0].speed_mode, ledc_channel[0].channel);
    vTaskDelay(1000 / portTICK_PERIOD_MS * time);
}


// Take back the music pins after something else has used them
void music_attach_pins(void) {
    for (int i = 0; i < MUSIC_MAX_CHANNELS; i++) {
        ledc_set_pin(ledc_channel[i].gpio_num, ledc_channel[i].speed_mode, ledc_channel[i].channel);
    }
}


void music_init(void) {
    gpio_config_t io_conf = {};

    // Ensure all sound channels are set to output and at zero.
    io_conf.intr_type = GPIO_INTR_DISABLE;
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pin_bit_mask = ((1ULL << MUSIC_CHANNEL_1_GPIO) | (1ULL << MUSIC_CHANNEL_2_GPIO) |
                            (1ULL << MUSIC_CHANNEL_3_GPIO) | (1ULL << MUSIC_CHANNEL_4_GPIO) |
                            (1ULL << MUSIC_AMP_MUTE_GPIO));
    io_conf.pull_down_en = 0;
    io_conf.pull_up_en = 0;
    gpio_config(&io_conf);
    gpio_set_level(MUSIC_CHANNEL_1_GPIO, 0);
    gpio_set_level(MUSIC_CHANNEL_2_GPIO, 0);
    gpio_set_level(MUSIC_CHANNEL_3_GPIO, 0);
    gpio_set_level(MUSIC_CHANNEL_4_GPIO, 0);
    music_amp_mute();

    const esp_timer_create_args_t wait_timer_args = {
        .callback = music_wait_timer_callback,
        .name = "music-wait",
    };
    ESP_ERROR_CHECK(esp_timer_create(&wait_timer_args, &wait_timer));
    wait_done = xSemaphoreCreateBinary();

    const esp_timer_create_args_t sfx_timer_args = {
        .callback = music_sfx_step,
        .name = "music-sfx",
    };
    ESP_ERROR_CHECK(esp_timer_create(&sfx_timer_args, &sfx_timer));
    sfx_lock = xSemaphoreCreateMutex();

    ledc_timer = calloc(MUSIC_MAX_CHANNELS, sizeof(ledc_timer_config_t));

    ledc_timer[0].duty_resolution = LEDC_TIMER_13_BIT;
    ledc_timer[0].freq_hz = 2000;
    ledc_timer[0].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_timer[0].timer_num = LEDC_TIMER_0;
    ledc_timer[0].clk_cfg = LEDC_AUTO_CLK;

    ledc_timer[1].duty_resolution = LEDC_TIMER_13_BIT;
    ledc_timer[1].freq_hz = 2000;
    ledc_timer[1].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_timer[1].timer_num = LEDC_TIMER_1;
    ledc_timer[1].clk_cfg = LEDC_AUTO_CLK;

    ledc_timer[2].duty_resolution = LEDC_TIMER_13_BIT;
    ledc_timer[2].freq_hz = 2000;
    ledc_timer[2].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_timer[2].timer_num = LEDC_TIMER_2;
    ledc_timer[2].clk_cfg = LEDC_AUTO_CLK;

    ledc_timer[3].duty_resolution = LEDC_TIMER_13_BIT;
    ledc_timer[3].freq_hz = 2000;
    ledc_timer[3].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_timer[3].timer_num = LEDC_TIMER_3;
    ledc_timer[3].clk_cfg = LEDC_AUTO_CLK;

    for (int i = 0; i < MUSIC_MAX_CHANNELS; i++) {
        esp_err_t err = ledc_timer_config(&ledc_timer[i]);
        ESP_LOGE(TAG, "ledc_timer_config[%d]: %d", i, err);
    }

    ledc_channel = calloc(MUSIC_MAX_CHANNELS, sizeof(ledc_channel_config_t));

    ledc_channel[0].channel = LEDC_CHANNEL_0;
    ledc_channel[0].duty = 0;
    ledc_channel[0].gpio_num = MUSIC_CHANNEL_1_GPIO;
    ledc_channel[0].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_channel[0].hpoint = 0;
    ledc_channel[0].intr_type = LEDC_INTR_DISABLE;
    ledc_channel[0].timer_sel = LEDC_TIMER_0;
    ledc_channel[0].flags.output_invert = 0;

    ledc_channel[1].channel = LEDC_CHANNEL_1;
    ledc_channel[1].duty = 0;
    ledc_channel[1].gpio_num = MUSIC_CHANNEL_2_GPIO;
    ledc_channel[1].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_channel[1].hpoint = 0;
    ledc_channel[1].intr_type = LEDC_INTR_DISABLE;
    ledc_channel[1].timer_sel = LEDC_TIMER_1;
    ledc_channel[1].flags.output_invert = 0;

    ledc_channel[2].channel = LEDC_CHANNEL_2;
    ledc_channel[2].duty = 0;
    ledc_channel[2].gpio_num = MUSIC_CHANNEL_3_GPIO;
    ledc_channel[2].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_channel[2].hpoint = 0;
    ledc_channel[2].intr_type = LEDC_INTR_DISABLE;
    ledc_channel[2].timer_sel = LEDC_TIMER_2;
    ledc_channel[2].flags.output_invert = 0;

    ledc_channel[3].channel = LEDC_CHANNEL_3;
    ledc_channel[3].duty = 0;
    ledc_channel[3].gpio_num = MUSIC_CHANNEL_4_GPIO;
    ledc_channel[3].speed_mode = LEDC_LOW_SPEED_MODE;
    ledc_channel[3].hpoint = 0;
    ledc_channel[3].intr_type = LEDC_INTR_DISABLE;
    ledc_channel[3].timer_sel = LEDC_TIMER_3;
    ledc_channel[3].flags.output_invert = 0;

    for (int i = 0; i < MUSIC_MAX_CHANNELS; i++) {
        esp_err_t err = ledc_channel_config(&ledc_channel[i]);
        ESP_LOGE(TAG, "ledc_channel_config[%d]: %d", i, err);
    }

    ESP_LOGI(TAG, "Init success");
}


void music_stop(void) {
    for (int i = 0; i < MUSIC_MAX_CHANNELS; i++) {
        ledc_set_duty(ledc_channel[i].speed_mode, ledc_channel[i].channel, 0);
        ledc_update_duty(ledc_channel[i].speed_mode, ledc_channel[i].channel);
    }

    free(ledc_channel);
    free(ledc_timer);
}
