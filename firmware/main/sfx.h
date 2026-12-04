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

#ifndef SFX_H
#define SFX_H

#include <stdint.h>

#include "music.h"

// Sound effects, which borrow the last music channel while they play (see music_sfx_play()).
// Each writes its ticks, at most MUSIC_SFX_MAX_MS, and returns how many.

uint16_t sfx_line_clear(uint8_t lines, music_sfx_tick_t* ticks); // A swoosh, and a ding per line
uint16_t sfx_crumble(music_sfx_tick_t* ticks);                    // The stack falls apart

void sfx_play_line_clear(uint8_t lines);
void sfx_play_crumble(void);

#endif
