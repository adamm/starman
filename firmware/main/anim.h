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

#ifndef ANIM_H
#define ANIM_H

#include <math.h>
#include <stdint.h>

// Math shared by the animations.  Levels are as perceived, from 0 (off) to 1 (brightest).

// LED brightness is linear, but our eyes are not.
#define ANIM_GAMMA 2.2f

// In LEDs
#define ANIM_STAR_CENTRE_X 7.5f
#define ANIM_STAR_CENTRE_Y 8.0f


static inline float anim_clamp(float value) {
    return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
}


static inline float anim_lerp(float a, float b, float amount) {
    return a + (b - a) * amount;
}


static inline float anim_smoothstep(float value) {
    return value * value * (3.0f - 2.0f * value);
}


// Fade smoothly from 0 to 1 as the value moves from start to end (which may be descending)
static inline float anim_fade(float start, float end, float value) {
    return anim_smoothstep(anim_clamp((value - start) / (end - start)));
}


void anim_init(void);
uint32_t anim_hash(int32_t x, int32_t y, int32_t z);
float anim_noise(float x, float y, float z);
float anim_gauss(float distance);
uint16_t anim_gamma(float level);
float anim_star_outline(float dx, float dy);

#endif
