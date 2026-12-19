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

#include "anim.h"

// Number of noise grid points in each direction before the noise repeats (power of two)
#define NOISE_PERIOD 256

// The points and inner corners of the star, clockwise from the top
#define STAR_CORNERS 10
static const float star_corners[STAR_CORNERS][2] = {
    { 7.5f, 0.6f },   { 10.1f, 5.0f },  { 15.4f, 5.2f }, { 12.2f, 9.0f }, { 15.2f, 15.4f },
    { 7.5f, 12.3f },  { -0.2f, 15.4f }, { 2.8f, 9.0f },  { -0.4f, 5.2f }, { 4.9f, 5.0f },
};

// exp() and pow() are too slow to call many times for each LED, so look up the results.
#define GAUSS_RANGE 3.0f
#define GAUSS_STEPS 384
#define GAMMA_STEPS 2048

static float gauss_table[GAUSS_STEPS + 2];
static uint16_t gamma_table[GAMMA_STEPS + 1];


void anim_init(void) {
    for (uint16_t i = 0; i < GAUSS_STEPS + 2; i++) {
        float distance = i * GAUSS_RANGE / GAUSS_STEPS;
        gauss_table[i] = expf(-distance * distance);
    }
    for (uint16_t i = 0; i <= GAMMA_STEPS; i++) {
        gamma_table[i] = powf(i / (float)GAMMA_STEPS, ANIM_GAMMA) * UINT16_MAX;
    }
}


// A repeatable pseudo-random value for each point on a grid
uint32_t anim_hash(int32_t x, int32_t y, int32_t z) {
    uint32_t n = (uint32_t)(x & (NOISE_PERIOD - 1)) * 374761393u
               + (uint32_t)(y & (NOISE_PERIOD - 1)) * 668265263u
               + (uint32_t)(z & (NOISE_PERIOD - 1)) * 2146249080u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return n ^ (n >> 16);
}


static float noise_point(int32_t x, int32_t y, int32_t z) {
    return anim_hash(x, y, z) * (1.0f / 4294967296.0f);
}


// 3D value noise (0 to 1): smoothly blend between random values at the surrounding 8 grid points
float anim_noise(float x, float y, float z) {
    int32_t ix = floorf(x);
    int32_t iy = floorf(y);
    int32_t iz = floorf(z);
    float fx = anim_smoothstep(x - ix);
    float fy = anim_smoothstep(y - iy);
    float fz = anim_smoothstep(z - iz);
    float layer[2];

    for (uint8_t i = 0; i < 2; i++) {
        layer[i] = anim_lerp(
            anim_lerp(noise_point(ix, iy,     iz + i), noise_point(ix + 1, iy,     iz + i), fx),
            anim_lerp(noise_point(ix, iy + 1, iz + i), noise_point(ix + 1, iy + 1, iz + i), fx),
            fy);
    }
    return anim_lerp(layer[0], layer[1], fz);
}


// A soft spot: 1 at a distance of zero, about a third at 1, and 0 from 3 onward
float anim_gauss(float distance) {
    float position = fabsf(distance) * (GAUSS_STEPS / GAUSS_RANGE);
    if (!(position < GAUSS_STEPS))
        return 0;

    uint16_t i = position;
    return anim_lerp(gauss_table[i], gauss_table[i + 1], position - i);
}


// Convert a perceived level to what the LED drivers need for it to look that bright
uint16_t anim_gamma(float level) {
    return gamma_table[(uint16_t)(anim_clamp(level) * GAMMA_STEPS + 0.5f)];
}


// How far out a position is from the centre of the star: 0 at the centre and 1 along its outline, so
// lines of equal value are star-shaped
float anim_star_outline(float dx, float dy) {
    // Find which wedge of the star that the LED is in, and how far out it is from the centre.
    for (uint8_t i = 0; i < STAR_CORNERS; i++) {
        const float* a = star_corners[i];
        const float* b = star_corners[(i + 1) % STAR_CORNERS];
        float ax = a[0] - ANIM_STAR_CENTRE_X, ay = a[1] - ANIM_STAR_CENTRE_Y;
        float bx = b[0] - ANIM_STAR_CENTRE_X, by = b[1] - ANIM_STAR_CENTRE_Y;
        float area = ax * by - ay * bx;
        float u = (dx * by - dy * bx) / area;
        float v = (ax * dy - ay * dx) / area;

        if (u >= -0.00001f && v >= -0.00001f)
            return u + v;
    }
    return 0;
}
