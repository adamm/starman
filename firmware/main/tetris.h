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

// A game of Tetris that plays itself, keeping time with the music's tempo, which rises as the game
// goes on.  It plays loosely and makes mistakes, then struggles, until it tops out.  The game is
// only stepped and drawn by the patterns task, through the patterns_tetris_*() patterns; the music
// task only checks whether it has topped out, and how far the curtain has come.

enum tetris_board {
    TETRIS_CLASSIC,     // 10x12 in the body of the star, with a background around it; ~30 s
    TETRIS_STAR,        // The whole star; ~50 s
};

void tetris_reset(enum tetris_board board);
void tetris_update(float seconds, float now); // Seconds elapsed, and since the game began
bool tetris_on_board(uint8_t x, uint8_t y);  // Otherwise the background shows
float tetris_level(uint8_t x, uint8_t y, float background); // Perceived brightness of an LED
bool tetris_topped_out(void);               // The music should stop
bool tetris_curtain_rising(void);           // The last piece has stopped flickering
bool tetris_finished(void);                 // The curtain has covered the board
// Called by the patterns task as each piece locks, with the rows it filled, which start to blink.
// Not for the piece that tops out.
void tetris_on_land(void (*callback)(uint8_t lines));
float tetris_speed(float seconds);          // Tempo, as a multiple, this long into a game
uint16_t tetris_lines(void);
uint16_t tetris_pieces(void);

#endif
