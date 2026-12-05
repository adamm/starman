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
#include <esp_log.h>
#include <string.h>
#include <stdio.h>

#include "display.h"
#include "font.h"

#include "text.h"

#define FONT simple_font

static const char *TAG = "starman-text";


void text_scroll(display_t* display) {
    uint8_t temp = 0;
    for (uint8_t y = 0; y < FONT.char_height; y++) {
        temp = display->text[y][0];
        for (uint16_t x = 0; x < display->text_width - 1; x++) {
            display->text[y][x] = display->text[y][x + 1];
        }
        display->text[y][display->text_width - 1] = temp;
    }
}


// Width of a space, which has no lit columns to measure
#define TEXT_SPACE_WIDTH 3


static const unsigned char* text_glyph(char chr) {
    // The font only contains ASCII characters between 32..126
    uint8_t ord = (uint8_t) chr;
    if (ord < 32 || ord > 126)
        return NULL;
    ord -= 32;

    uint8_t per_row = FONT.data_width / FONT.char_width;
    return FONT.pixel_data
        + (ord / per_row) * FONT.char_height * FONT.data_width
        + (ord % per_row) * FONT.char_width;
}


static void text_glyph_columns(const unsigned char* glyph, uint8_t* first, uint8_t* last) {
    // Find the first and last columns with any lit pixel; first > last if there are none
    *first = FONT.char_width;
    *last = 0;
    for (uint8_t row = 0; row < FONT.char_height; row++) {
        for (uint8_t col = 0; col < FONT.char_width; col++) {
            if (glyph[row * FONT.data_width + col]) {
                if (col < *first) *first = col;
                if (col > *last) *last = col;
            }
        }
    }
}


static uint8_t text_char_advance(char chr) {
    // Variable width: the glyph's lit columns plus a one-pixel gap, but no wider than the font's cell
    const unsigned char* glyph = text_glyph(chr);
    if (glyph == NULL)
        return 0;

    uint8_t first, last;
    text_glyph_columns(glyph, &first, &last);
    if (first > last)
        return TEXT_SPACE_WIDTH;

    uint8_t advance = last - first + 2;
    return advance > FONT.char_width ? FONT.char_width : advance;
}


void text_draw_char(display_t* display, uint16_t x, uint8_t y, char chr) {
    // Draw the character's lit columns into the display, starting at (x,y)
    const unsigned char* glyph = text_glyph(chr);
    if (glyph == NULL)
        return;

    uint8_t first, last;
    text_glyph_columns(glyph, &first, &last);

    for (uint8_t row = 0; row < FONT.char_height && y + row < display->text_height; row++) {
        for (uint8_t col = first; col <= last && x + col - first < display->text_width; col++) {
            display->text[y + row][x + col - first] = glyph[row * FONT.data_width + col];
        }
    }
}


void text_write_string(display_t* display, char* string) {
    size_t len = strlen(string);
    uint16_t x = 3;

    ESP_LOGI(TAG, "%s", string);

    text_clear_string(display);

    // Only one line of text is supported.
    display->text_height = FONT.char_height;
    display->text_width = x;
    for (size_t pos = 0; pos < len; pos++) {
        display->text_width += text_char_advance(string[pos]);
    }
    display->text = calloc(display->text_height, sizeof(uint8_t*));
    for (uint8_t i = 0; i < display->text_height; i++) {
        display->text[i] = calloc(display->text_width, sizeof(uint8_t));
    }

    for (size_t pos = 0; pos < len; pos++) {
        text_draw_char(display, x, 0, string[pos]);
        x += text_char_advance(string[pos]);
    }

/*
    for (uint8_t c = 0; c < display->text_width; c++) {
        printf("\t%d", c);
    }
    printf("\n");
    for (uint8_t r = 0; r < display->text_height; r++) {
        printf("%d", r);
        for (uint8_t c = 0; c < display->text_width; c++) {
            printf("\t%d", display->text[r][c]);
        }
        printf("\n");
    }
*/
}


void text_clear_string(display_t* display) {
    if (display->text != NULL) {
        for (uint8_t i = 0; i < display->text_height; i++) {
            free(display->text[i]);
        }
        free(display->text);
        display->text = NULL;
    }
    display->text_height = 0;
    display->text_width = 0;
}
