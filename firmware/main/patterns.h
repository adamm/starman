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

#ifndef PATTERNS_H
#define PATTERNS_H

// Techncially the star is 16 LEDs wide and 15 LEDs tall, and is only 144 LEDs total. 
// In order to make the math for rotation and flipping easier, we assume it's 16x16 square.
// Thus, the top row will be ignored when updating the lights.
// 
// In other words, if XX is a LED, data outside of XX will be thrown away:
// 
//      1  2  3  4  5  6  7  8  9 10 11 12 13 14 15 16
//  1  __ __ __ __ __ __ __ __ __ __ __ __ __ __ __ __
//  2  __ __ __ __ __ __ __ XX XX __ __ __ __ __ __ __
//  3  __ __ __ __ __ __ XX XX XX XX __ __ __ __ __ __
//  4  __ __ __ __ __ __ XX XX XX XX __ __ __ __ __ __
//  5  __ __ __ __ __ XX XX XX XX XX XX __ __ __ __ __
//  6  XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX
//  7  XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX
//  8  __ XX XX XX XX XX XX XX XX XX XX XX XX XX XX __
//  9  __ __ XX XX XX XX XX XX XX XX XX XX XX XX __ __
// 10  __ __ __ XX XX XX XX XX XX XX XX XX XX __ __ __
// 11  __ __ XX XX XX XX XX XX XX XX XX XX XX XX __ __
// 12  __ __ XX XX XX XX XX XX XX XX XX XX XX XX __ __
// 13  __ XX XX XX XX XX XX XX XX XX XX XX XX XX XX __
// 14  __ XX XX XX XX XX XX __ __ XX XX XX XX XX XX __
// 15  XX XX XX XX XX __ __ __ __ __ __ XX XX XX XX XX
// 16  XX XX XX __ __ __ __ __ __ __ __ __ __ XX XX XX
//

// Each function begins a pattern.  It's then animated by a background task, in time with the
// music, until another pattern begins or patterns_stop() is called.

void patterns_init(void);
void patterns_stop(void);
void patterns_bars(void);
void patterns_beacon(void);
void patterns_bump(void);
void patterns_checker_tunnel(void);
void patterns_checkers(void);
void patterns_chest(void);
void patterns_comets(void);
void patterns_drain(void);
void patterns_embers(void);
void patterns_falling_stars(void);
void patterns_fire(void);
void patterns_fireworks(void);
void patterns_flare(void);
void patterns_gol_cross_2(void);
void patterns_gol_four_blinkers_four_blocks(void);
void patterns_gol_galaxy(void);
void patterns_gol_pentadecathlon(void);
void patterns_gol_sprinkles(void);
void patterns_grow(void);
void patterns_item(void);
void patterns_kaleidoscope(void);
void patterns_ribbon(void);
void patterns_rotozoom(void);
void patterns_sword(void);
void patterns_tetris_fire(void);
void patterns_tetris_gradient(void);
void patterns_tetris_star(void);
void patterns_tunnel(void);
void patterns_water(void);

#endif
