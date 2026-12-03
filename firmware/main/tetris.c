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

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "random.h"
#include "tetris.h"

// The board fills the body of the star.  Pieces enter at its top point.
#define WIDTH       10
#define HEIGHT      12
#define LEFT        3       // Display column of the board's left edge
#define TOP         1       // Display row of the board's top

#define TYPES       7
#define END_SECONDS 30.0f   // When the game tops out, on average
#define END_SPREAD  10.0f   // ... give or take half of this
#define GIVE_UP     30.0f   // Seconds after that to top out regardless
#define GRAVITY     0.6f    // Seconds without a note before the piece moves anyway, at first
#define SPEEDUP     1.05f   // How much faster the music and gravity get every 10 seconds
#define CLEAR_SECONDS  0.22f
#define STUCK_SECONDS  0.5f // The last piece flickers, then the curtain rises
#define CURTAIN_ROW_SECONDS 0.07f

enum state { PLAYING, CURTAIN, TOPPED };

typedef struct {
    int8_t x;
    int8_t y;
} cell_t;

typedef struct {
    uint8_t type;
    uint8_t rot;
    int8_t x;
    int8_t y;
    float shown_x;  // Where it's drawn, as it glides toward x and y
    float shown_y;
} piece_t;

// Box size, the cells in the first rotation, and the brightness once settled
static const struct {
    uint8_t size;
    cell_t cells[4];
    float level;
} shapes[TYPES] = {
    { 4, { { 0, 1 }, { 1, 1 }, { 2, 1 }, { 3, 1 } }, 0.62f },   // I
    { 2, { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } }, 0.48f },   // O
    { 3, { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 } }, 0.55f },   // T
    { 3, { { 1, 0 }, { 2, 0 }, { 0, 1 }, { 1, 1 } }, 0.45f },   // S
    { 3, { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 2, 1 } }, 0.52f },   // Z
    { 3, { { 0, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 } }, 0.58f },   // J
    { 3, { { 2, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 } }, 0.50f },   // L
};

static cell_t rotations[TYPES][4][4];

// Each cell is 0 when empty, or 1 + the type of the piece that filled it
static uint8_t board[HEIGHT][WIDTH];
static piece_t piece;
static bool has_piece;
static uint8_t target_rot;
static int8_t target_x;
static uint8_t bag[TYPES];
static uint8_t bag_left;

static enum tetris_background background;
static enum state state;
static float now;
static float ending;            // Seconds since topping out
static float drop_timer;
static float end_at, ramp_at;   // When to top out, and when to begin struggling toward it
static float ramp_height;       // Stack height when the struggle began, or negative before
static uint16_t lines, pieces;

static bool clearing;
static float clearing_seconds;
static bool full_rows[HEIGHT];

static float flash;
static float row_flash[HEIGHT];
static float row_shift[HEIGHT];
static float lock_flash[HEIGHT][WIDTH];

// Worked out at the end of each update, for drawing
static cell_t ghost[4];
static bool has_ghost;
static int8_t curtain_row;
static float stuck;


static float random_float(void) {
    return random_value_within_int(1 << 24) / (float)(1 << 24);
}


static void rotations_init(void) {
    static bool done = false;
    if (done)
        return;
    for (uint8_t t = 0; t < TYPES; t++) {
        for (uint8_t i = 0; i < 4; i++)
            rotations[t][0][i] = shapes[t].cells[i];
        for (uint8_t r = 1; r < 4; r++) {
            for (uint8_t i = 0; i < 4; i++) {
                cell_t c = rotations[t][r - 1][i];
                rotations[t][r][i] = (cell_t) { shapes[t].size - 1 - c.y, c.x };
            }
        }
    }
    done = true;
}


static void cells_of(const piece_t* p, uint8_t rot, int8_t x, int8_t y, cell_t cells[4]) {
    for (uint8_t i = 0; i < 4; i++) {
        cells[i].x = rotations[p->type][rot][i].x + x;
        cells[i].y = rotations[p->type][rot][i].y + y;
    }
}


// Whether the cells overlap the walls, floor, or settled pieces.  Above the board is open.
static bool hits(uint8_t b[HEIGHT][WIDTH], const cell_t cells[4]) {
    for (uint8_t i = 0; i < 4; i++) {
        if (cells[i].x < 0 || cells[i].x >= WIDTH || cells[i].y >= HEIGHT)
            return true;
        if (cells[i].y >= 0 && b[cells[i].y][cells[i].x])
            return true;
    }
    return false;
}


static bool piece_hits(uint8_t rot, int8_t x, int8_t y) {
    cell_t cells[4];
    cells_of(&piece, rot, x, y, cells);
    return hits(board, cells);
}


static uint8_t next_type(void) {
    // Shuffle all seven, then deal them out
    if (bag_left == 0) {
        for (uint8_t i = 0; i < TYPES; i++)
            bag[i] = i;
        for (uint8_t i = TYPES - 1; i > 0; i--) {
            uint8_t j = (uint8_t)floorf(random_float() * (i + 1));
            uint8_t swap = bag[i];
            bag[i] = bag[j];
            bag[j] = swap;
        }
        bag_left = TYPES;
    }
    return bag[--bag_left];
}


static uint8_t stack_height(uint8_t b[HEIGHT][WIDTH], uint8_t heights[WIDTH]) {
    uint8_t highest = 0;
    for (uint8_t x = 0; x < WIDTH; x++) {
        heights[x] = 0;
        for (uint8_t y = 0; y < HEIGHT; y++) {
            if (b[y][x]) {
                heights[x] = HEIGHT - y;
                break;
            }
        }
        if (heights[x] > highest)
            highest = heights[x];
    }
    return highest;
}


static bool row_full(const uint8_t row[WIDTH]) {
    for (uint8_t x = 0; x < WIDTH; x++) {
        if (!row[x])
            return false;
    }
    return true;
}


// Score dropping the piece from where it is with the given rotation and column.  Returns false if
// it can't go there.
static bool evaluate(uint8_t rot, int8_t x, float* score) {
    static uint8_t after[HEIGHT][WIDTH];
    cell_t cells[4];
    int8_t y = piece.y;

    if (piece_hits(rot, x, y))
        return false;
    while (!piece_hits(rot, x, y + 1))
        y++;
    cells_of(&piece, rot, x, y, cells);
    for (uint8_t i = 0; i < 4; i++) {
        if (cells[i].y < 0)
            return false;
    }

    // Place it and clear any rows it fills
    memcpy(after, board, sizeof(board));
    for (uint8_t i = 0; i < 4; i++)
        after[cells[i].y][cells[i].x] = 1;
    uint8_t cleared = 0;
    for (int8_t row = HEIGHT - 1; row >= 0; ) {
        if (row_full(after[row])) {
            memmove(&after[1], &after[0], row * sizeof(after[0]));
            memset(&after[0], 0, sizeof(after[0]));
            cleared++;
        }
        else {
            row--;
        }
    }

    uint8_t heights[WIDTH];
    uint8_t highest = stack_height(after, heights);
    uint16_t holes = 0, total = 0, bumps = 0;
    for (uint8_t col = 0; col < WIDTH; col++) {
        for (uint8_t row = HEIGHT - heights[col]; row < HEIGHT; row++) {
            if (!after[row][col])
                holes++;
        }
        total += heights[col];
        if (col > 0)
            bumps += abs(heights[col] - heights[col - 1]);
    }

    float s;
    if (ramp_height >= 0) {
        // Struggling: aim the stack at a height that reaches the top at end_at
        float u = (now - ramp_at) / (end_at - ramp_at);
        float goal = ramp_height + (HEIGHT + 1 - ramp_height) * u;
        s = -1.4f * fabsf(highest - goal) + 0.5f * cleared - 0.2f * holes - 0.1f * bumps + random_float() * 0.6f
            - (u < 0.85f && highest >= HEIGHT - 2 ? 20.0f : 0.0f);

        // Out of time: pile up under the spawn point
        if (u >= 0.85f) {
            s = 0;
            for (uint8_t i = 0; i < 4; i++)
                s -= cells[i].y + 0.4f * fabsf(cells[i].x - (WIDTH - 1) / 2.0f);
            s += random_float();
        }
    }
    else {
        // Playing well
        float over = fmaxf(0, highest - HEIGHT / 2.0f);
        s = -0.51f * total + 0.76f * cleared - 0.36f * holes - 0.18f * bumps - 0.3f * over * over + random_float() * 0.2f;
        if (highest >= HEIGHT - 4)
            s -= 10.0f * (highest - HEIGHT + 5);
    }

    *score = s;
    return true;
}


static void choose_target(void) {
    bool found = false;
    float best = 0;

    target_rot = piece.rot;
    target_x = piece.x;
    for (uint8_t rot = 0; rot < 4; rot++) {
        for (int8_t x = -3; x < WIDTH + 1; x++) {
            float s;
            if (evaluate(rot, x, &s) && (!found || s > best)) {
                found = true;
                best = s;
                target_rot = rot;
                target_x = x;
            }
        }
    }
}


static bool spawn(void) {
    piece.type = next_type();
    piece.rot = 0;
    piece.x = (WIDTH - shapes[piece.type].size) / 2;
    // Its top row enters at the top of the board
    int8_t top = HEIGHT;
    for (uint8_t i = 0; i < 4; i++) {
        if (shapes[piece.type].cells[i].y < top)
            top = shapes[piece.type].cells[i].y;
    }
    piece.y = -top;
    piece.shown_x = piece.x;
    piece.shown_y = piece.y - 1;
    has_piece = true;
    pieces++;

    if (piece_hits(piece.rot, piece.x, piece.y))
        return false;
    choose_target();
    return true;
}


static void top_out(void) {
    state = CURTAIN;
    ending = 0;
}


static void lock(void) {
    cell_t cells[4];
    bool above = false;

    cells_of(&piece, piece.rot, piece.x, piece.y, cells);
    for (uint8_t i = 0; i < 4; i++) {
        if (cells[i].y >= 0) {
            board[cells[i].y][cells[i].x] = piece.type + 1;
            lock_flash[cells[i].y][cells[i].x] = 1.0f;
        }
        else {
            above = true;
        }
    }
    has_piece = false;

    uint8_t full = 0;
    for (uint8_t y = 0; y < HEIGHT; y++) {
        full_rows[y] = row_full(board[y]);
        if (full_rows[y]) {
            full++;
            row_flash[y] = 1.0f;
        }
    }

    if (full > 0) {
        clearing = true;
        clearing_seconds = 0;
        flash = fminf(1.0f, 0.4f + 0.15f * full);
    }
    else if (above || !spawn()) {
        top_out();
    }
}


static void finish_clear(void) {
    uint8_t kept[HEIGHT][WIDTH];
    uint8_t shift[HEIGHT];
    int8_t to = HEIGHT - 1;

    // Rows above each cleared row fall by one
    clearing = false;
    for (int8_t y = HEIGHT - 1; y >= 0; y--) {
        if (full_rows[y]) {
            lines++;
            continue;
        }
        uint8_t fell = 0;
        for (uint8_t below = y + 1; below < HEIGHT; below++)
            fell += full_rows[below];
        memcpy(kept[to], board[y], WIDTH);
        shift[to] = fell;
        to--;
    }
    for (; to >= 0; to--) {
        memset(kept[to], 0, WIDTH);
        shift[to] = 0;
    }

    memcpy(board, kept, sizeof(board));
    for (uint8_t y = 0; y < HEIGHT; y++)
        row_shift[y] += shift[y];
    memset(lock_flash, 0, sizeof(lock_flash));

    if (!spawn())
        top_out();
}


// Rotate, move sideways, or drop one row.  Returns whether the piece moved.
enum step { STEP_ROTATE, STEP_SIDEWAYS, STEP_DOWN };

static bool step(enum step direction) {
    if (!has_piece)
        return false;

    if (direction == STEP_ROTATE) {
        static const int8_t kicks[] = { 0, -1, 1, -2, 2 };
        uint8_t rot = (piece.rot + 1) % 4;
        for (uint8_t i = 0; i < sizeof(kicks); i++) {
            if (!piece_hits(rot, piece.x + kicks[i], piece.y)) {
                piece.rot = rot;
                piece.x += kicks[i];
                return true;
            }
        }
        target_rot = piece.rot;
        return false;
    }

    if (direction == STEP_SIDEWAYS) {
        int8_t dx = target_x > piece.x ? 1 : -1;
        if (!piece_hits(piece.rot, piece.x + dx, piece.y)) {
            piece.x += dx;
            return true;
        }
        target_x = piece.x;
        return false;
    }

    if (!piece_hits(piece.rot, piece.x, piece.y + 1)) {
        piece.y++;
        return true;
    }
    lock();
    return false;
}


static void act(void) {
    if (!has_piece || clearing)
        return;
    if (piece.rot != target_rot)
        step(STEP_ROTATE);
    else if (piece.x != target_x)
        step(STEP_SIDEWAYS);
    else if (step(STEP_DOWN))
        step(STEP_DOWN);
}


void tetris_reset(enum tetris_background style) {
    rotations_init();
    background = style;

    memset(board, 0, sizeof(board));
    memset(row_flash, 0, sizeof(row_flash));
    memset(row_shift, 0, sizeof(row_shift));
    memset(lock_flash, 0, sizeof(lock_flash));
    has_piece = false;
    clearing = false;
    bag_left = 0;
    flash = 0;
    state = PLAYING;
    now = 0;
    ending = 0;
    drop_timer = 0;
    lines = pieces = 0;

    // Play well until ramp_at, then struggle so that the stack reaches the top around end_at
    end_at = END_SECONDS + (random_float() - 0.5f) * END_SPREAD;
    ramp_at = end_at * (0.5f + 0.15f * random_float());
    ramp_height = -1;

    spawn();
    tetris_update(0, 0);
}


void tetris_chord(void) {
    if (state == PLAYING) {
        drop_timer = 0;
        act();
    }
}


float tetris_speed(float seconds) {
    return powf(SPEEDUP, seconds / 10.0f);
}

void tetris_update(float seconds, float time) {
    uint8_t heights[WIDTH];

    now = time;
    if (state == PLAYING && ramp_height < 0 && now > ramp_at)
        ramp_height = stack_height(board, heights);
    if (state == PLAYING && now > end_at + GIVE_UP)
        top_out();

    flash *= expf(-seconds / 0.25f);
    float shift_fade = expf(-seconds / 0.05f), row_fade = expf(-seconds / 0.1f), lock_fade = expf(-seconds / 0.12f);
    for (uint8_t y = 0; y < HEIGHT; y++) {
        row_shift[y] *= shift_fade;
        if (row_shift[y] < 0.01f)
            row_shift[y] = 0;
        row_flash[y] *= row_fade;
        for (uint8_t x = 0; x < WIDTH; x++)
            lock_flash[y][x] *= lock_fade;
    }

    if (clearing) {
        clearing_seconds += seconds;
        if (clearing_seconds > CLEAR_SECONDS)
            finish_clear();
    }

    if (state == PLAYING && has_piece && !clearing) {
        drop_timer += seconds;
        if (drop_timer > GRAVITY / tetris_speed(now)) {
            drop_timer = 0;
            act();
        }
    }

    if (state == CURTAIN) {
        ending += seconds;
        if (ending > STUCK_SECONDS)
            has_piece = false;
        if (ending > STUCK_SECONDS + HEIGHT * CURTAIN_ROW_SECONDS)
            state = TOPPED;
    }

    if (has_piece) {
        float k = 1.0f - expf(-seconds / 0.045f);
        piece.shown_x += (piece.x - piece.shown_x) * k;
        piece.shown_y += (piece.y - piece.shown_y) * k;
    }

    // Where the piece will land, for its faint shadow
    has_ghost = state == PLAYING && has_piece && !clearing;
    if (has_ghost) {
        int8_t y = piece.y;
        while (!piece_hits(piece.rot, piece.x, y + 1))
            y++;
        cells_of(&piece, piece.rot, piece.x, y, ghost);
    }

    // The curtain rises from the bottom once the last piece has flickered, and stays up
    if (state == CURTAIN)
        curtain_row = HEIGHT - 1 - (int8_t)floorf(fmaxf(0, ending - STUCK_SECONDS) / CURTAIN_ROW_SECONDS);
    else
        curtain_row = state == PLAYING ? HEIGHT : -1;
    stuck = state == CURTAIN && ending < STUCK_SECONDS ? 0.5f + 0.5f * cosf(ending * 40.0f) : 1.0f;
}


// The still background around the board, which doesn't follow the music
static float background_level(uint8_t x, uint8_t y) {
    switch (background) {
        case TETRIS_BRIGHT:
            return 0.75f;
        case TETRIS_DIM:
            return 0.1f;
        case TETRIS_GRADIENT:
        default:
            return 0.7f * (1.0f - 0.75f * anim_clamp((y - 5) / 10.0f));
    }
}


float tetris_level(uint8_t x, uint8_t y) {
    int8_t bx = x - LEFT, by = y - TOP;
    bool on_board = bx >= 0 && bx < WIDTH && by >= 0 && by < HEIGHT;

    if (!on_board) {
        // Cleared rows burst outward into the arms
        if (state != PLAYING)
            return background_level(x, y);
        float row = by >= 0 && by < HEIGHT ? row_flash[by] : 0;
        return anim_clamp(background_level(x, y) + 0.75f * row + 0.25f * flash);
    }

    float v = 0;
    uint8_t c = board[by][bx];
    if (c) {
        v = shapes[c - 1].level;
        if (row_shift[by] > 0)
            v *= anim_clamp(1.0f - row_shift[by] * 0.5f);
    }
    if (by >= curtain_row)
        v = fmaxf(v, 0.6f);
    v = fmaxf(v, row_flash[by]);
    if (lock_flash[by][bx] > 0)
        v = fmaxf(v, shapes[c ? c - 1 : 0].level + 0.55f * lock_flash[by][bx]);

    if (has_ghost) {
        for (uint8_t i = 0; i < 4; i++) {
            if (ghost[i].x == bx && ghost[i].y == by)
                v = fmaxf(v, 0.2f);
        }
    }

    // The piece glides between cells, so it lights the LEDs near it in proportion
    if (has_piece) {
        for (uint8_t i = 0; i < 4; i++) {
            const cell_t* c = &rotations[piece.type][piece.rot][i];
            float cover = anim_clamp(1.0f - fabsf(piece.shown_x + c->x - bx))
                        * anim_clamp(1.0f - fabsf(piece.shown_y + c->y - by));
            if (cover > 0)
                v = fmaxf(v, cover * stuck);
        }
    }
    return anim_clamp(v);
}


bool tetris_topped_out(void) {
    return state != PLAYING;
}


bool tetris_finished(void) {
    return state == TOPPED;
}


uint16_t tetris_lines(void) {
    return lines;
}


uint16_t tetris_pieces(void) {
    return pieces;
}
