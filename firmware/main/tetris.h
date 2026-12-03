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

#ifndef TETRIS_H
#define TETRIS_H

#include <stdbool.h>
#include <stdint.h>

// A game of Tetris that plays itself, in time with the music.  It plays well at first, then
// struggles, until a new piece has nowhere to go about 30 seconds in.  The game is only stepped
// and drawn by the patterns task, through patterns_tetris(); the music task only checks whether
// it has topped out.

// The board is black, and each game has its own still background around it
enum tetris_background {
    TETRIS_BRIGHT,      // Every light at 75%
    TETRIS_DIM,         // Every light at 10%
    TETRIS_GRADIENT,    // Brightest at the top, fading to a quarter at the bottom
};

void tetris_reset(enum tetris_background background);
void tetris_chord(void);                    // A group of notes began together
void tetris_update(float seconds, float now); // Seconds elapsed, and since the game began
float tetris_level(uint8_t x, uint8_t y);  // Perceived brightness of an LED
bool tetris_topped_out(void);               // The music should stop
bool tetris_finished(void);                 // The curtain has covered the board
float tetris_speed(float seconds);          // Tempo, as a multiple, this long into a game
uint16_t tetris_lines(void);
uint16_t tetris_pieces(void);

#endif
