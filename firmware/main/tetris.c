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
#include "display.h"
#include "random.h"
#include "tetris.h"

// Everything is in display coordinates.  A cell is a place that can hold a block.  Above the
// board is open sky: pieces pass through it, but one that comes to rest there tops out.  Anything
// else is a wall.
//
// TETRIS_CLASSIC: a 10x12 board in the body of the star, from column 3 and row 1, including the
// cells of its top rows that have no LED.  The sky is above it.
//
// TETRIS_STAR: the whole star.  The cells are the LEDs and the eyes, whose blocks are there but
// unlit.  The only sky is just above the top point, so pieces come in through it, and the game
// ends when it clogs.
#define SIZE        16
#define CLASSIC_LEFT    3
#define CLASSIC_RIGHT   12
#define CLASSIC_TOP     1
#define CLASSIC_BOTTOM  12
#define STAR_SKY_LEFT   5   // Columns of the sky above the top point
#define STAR_SKY_RIGHT  10

#define TYPES       7
#define GIVE_UP     30.0f   // Seconds after the planned end to top out regardless
#define STEP_SECONDS 0.19f  // Between moves at first: a turn, a step sideways, or two rows down
#define SPEEDUP     1.05f   // How much faster the music and gravity get every 10 seconds
#define CLEAR_BLINK_SECONDS 0.10f // Full rows blink on and off for this long each, before they clear
#define CLEAR_BLINKS   4
#define STUCK_SECONDS  0.5f // The last piece flickers, then the curtain rises
#define CURTAIN_ROW_SECONDS 0.07f

// When the game tops out, on average, give or take half the spread
static const struct {
    float end_seconds;
    float end_spread;
} timing[] = {
    [TETRIS_CLASSIC] = { 30.0f, 10.0f },
    [TETRIS_STAR] = { 50.0f, 16.0f },
};

// The bot isn't a perfect player.  It weighs each spot loosely, rarely bothers to tuck a piece
// under an overhang, picks among the decent spots rather than always the best (more evenly as
// TEMPERATURE grows), and now and then just blunders.
#define W_LANDING   4.5f
#define W_ROWS      2.4f    // Row transitions
#define W_COLUMNS   6.0f    // Column transitions
#define W_HOLES     4.0f
#define W_WELLS     2.0f
#define W_TUCKS     3.0f    // Each sideways move or turn under something
#define W_CLEARED   3.4f
#define TEMPERATURE 3.0f
#define BLUNDER     0.08f   // Chance of a random pick among the better 40% of spots

// Every position a piece's box can be in, for searching where it can go
#define X_OFFSET    4
#define Y_OFFSET    4
#define SPAN        24
#define STATES      (4 * SPAN * SPAN)
#define NO_STATE    0xFFFF
#define MAX_PLACES  512
#define MAX_PATH    128

enum state { PLAYING, CURTAIN, TOPPED };
enum move { MOVE_DOWN, MOVE_LEFT, MOVE_RIGHT, MOVE_TURN };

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

typedef struct {
    uint16_t state;
    uint8_t tucks;
    float score;
} place_t;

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

static const int8_t kicks[] = { 0, -1, 1, -2, 2 };

// The order the search tries moves in, which decides the path among equally good ones.  On the
// classic board pieces turn and slide at the top, then drop; on the star they drop into the top
// point first, so that they're seen.
static const uint8_t move_order[][4] = {
    [TETRIS_CLASSIC] = { MOVE_TURN, MOVE_LEFT, MOVE_RIGHT, MOVE_DOWN },
    [TETRIS_STAR] = { MOVE_DOWN, MOVE_LEFT, MOVE_RIGHT, MOVE_TURN },
};

static cell_t rotations[TYPES][4][4];

static enum tetris_board kind;
static bool cell[SIZE][SIZE];       // Can hold a block
static bool counts[SIZE][SIZE];     // Must be filled to clear its row
static uint8_t row_counts[SIZE];
static int8_t sky_left, sky_right, sky_rows;
static int8_t top_row, bottom_row;  // Of the board, for the curtain

// Each cell is 0 when empty, or 1 + the type of the piece that filled it
static uint8_t board[SIZE][SIZE];
static piece_t piece;
static bool has_piece;
static uint8_t path[MAX_PATH];      // The moves left to get the piece where it's going
static uint8_t path_length, path_next;
static uint8_t bag[TYPES];
static uint8_t bag_left;

static enum state state;
static float now;
static float ending;            // Seconds since topping out
static float step_timer;
static float end_at, ramp_at;   // When to top out, and when to begin struggling toward it
static uint16_t lines, pieces;

static bool clearing;
static float clearing_seconds;
static bool full_rows[SIZE];

static float row_shift[SIZE];
static float lock_flash[SIZE][SIZE];

// For searching where the piece can go
static uint8_t seen[STATES];        // 0, 1 once reached, or 2 when reachable with another tuck
static uint16_t parent[STATES];
static uint8_t parent_move[STATES];
static uint16_t queue[STATES];
static uint16_t later[STATES];      // Reachable with one more tuck
static place_t places[MAX_PLACES];
static uint8_t after[SIZE][SIZE];
static int8_t first_block[SIZE];    // The highest block in each column

// Worked out at the end of each update, for drawing
static cell_t ghost[4];
static bool has_ghost;
static int8_t curtain_row;
static void (*on_clear)(uint8_t lines);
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


static void board_init(enum tetris_board board_kind) {
    kind = board_kind;
    for (uint8_t y = 0; y < SIZE; y++) {
        row_counts[y] = 0;
        for (uint8_t x = 0; x < SIZE; x++) {
            if (kind == TETRIS_CLASSIC) {
                cell[y][x] = x >= CLASSIC_LEFT && x <= CLASSIC_RIGHT && y >= CLASSIC_TOP && y <= CLASSIC_BOTTOM;
                counts[y][x] = cell[y][x];
            }
            else {
                // The eyes are the gaps in the middle of rows 6 to 8
                bool eye = y >= 6 && y <= 8 && x > 0 && x < SIZE - 1 && LED_LUT[y][x - 1] && LED_LUT[y][x + 1];
                counts[y][x] = LED_LUT[y][x] > 0;
                cell[y][x] = counts[y][x] || eye;
            }
            row_counts[y] += counts[y][x];
        }
    }

    if (kind == TETRIS_CLASSIC) {
        sky_left = CLASSIC_LEFT;
        sky_right = CLASSIC_RIGHT;
        sky_rows = CLASSIC_TOP;
        top_row = CLASSIC_TOP;
        bottom_row = CLASSIC_BOTTOM;
    }
    else {
        sky_left = STAR_SKY_LEFT;
        sky_right = STAR_SKY_RIGHT;
        sky_rows = 1;
        top_row = 0;
        bottom_row = SIZE - 1;
    }
}


static bool is_cell(int8_t x, int8_t y) {
    return x >= 0 && x < SIZE && y >= 0 && y < SIZE && cell[y][x];
}


static bool is_sky(int8_t x, int8_t y) {
    return x >= sky_left && x <= sky_right && y < sky_rows && !is_cell(x, y);
}


// Whether a block can pass through this cell, if it's empty
static bool open(int8_t x, int8_t y) {
    return is_cell(x, y) || is_sky(x, y);
}


static void cells_of(uint8_t type, uint8_t rot, int8_t x, int8_t y, cell_t cells[4]) {
    for (uint8_t i = 0; i < 4; i++) {
        cells[i].x = rotations[type][rot][i].x + x;
        cells[i].y = rotations[type][rot][i].y + y;
    }
}


static bool hits(uint8_t rot, int8_t x, int8_t y) {
    cell_t cells[4];
    cells_of(piece.type, rot, x, y, cells);
    for (uint8_t i = 0; i < 4; i++) {
        if (!open(cells[i].x, cells[i].y))
            return true;
        if (cells[i].y >= 0 && board[cells[i].y][cells[i].x])
            return true;
    }
    return false;
}


// The column the piece moves to when it turns, or SIZE if it can't
static int8_t turn_x(uint8_t rot, int8_t x, int8_t y) {
    for (uint8_t i = 0; i < sizeof(kicks); i++) {
        if (!hits((rot + 1) % 4, x + kicks[i], y))
            return x + kicks[i];
    }
    return SIZE;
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


static bool row_full(uint8_t b[SIZE][SIZE], uint8_t y) {
    if (!row_counts[y])
        return false;
    for (uint8_t x = 0; x < SIZE; x++) {
        if (counts[y][x] && !b[y][x])
            return false;
    }
    return true;
}


// Clear full rows.  Everything above falls a row, except blocks with no cell to fall into.
static uint8_t clear_rows(uint8_t b[SIZE][SIZE]) {
    uint8_t cleared = 0;
    for (int8_t y = SIZE - 1; y >= 0; ) {
        if (row_full(b, y)) {
            for (int8_t r = y; r > 0; r--) {
                for (uint8_t x = 0; x < SIZE; x++)
                    b[r][x] = cell[r][x] ? b[r - 1][x] : 0;
            }
            memset(b[0], 0, SIZE);
            cleared++;
        }
        else {
            y--;
        }
    }
    return cleared;
}


// Walls and blocks are solid; the sky isn't
static bool solid(uint8_t b[SIZE][SIZE], int8_t x, int8_t y) {
    if (is_cell(x, y))
        return b[y][x] != 0;
    return !is_sky(x, y);
}


// How rough the board is, after Pierre Dellacherie's Tetris player
static float roughness(uint8_t b[SIZE][SIZE]) {
    uint16_t row_changes = 0, column_changes = 0, holes = 0, wells = 0;

    for (uint8_t y = 0; y < SIZE; y++) {
        if (!row_counts[y])
            continue;
        bool prev = true;
        for (uint8_t x = 0; x <= SIZE; x++) {
            bool filled = x >= SIZE || !cell[y][x] || b[y][x];
            row_changes += filled != prev;
            prev = filled;
        }
    }

    for (int8_t x = 0; x < SIZE; x++) {
        bool prev = false, covered = false;
        uint8_t run = 0;
        for (int8_t y = 0; y <= SIZE; y++) {
            bool filled = solid(b, x, y);
            column_changes += filled != prev;
            prev = filled;
            if (y >= SIZE)
                break;
            if (!cell[y][x]) {
                covered = false;
                run = 0;
            }
            else if (b[y][x]) {
                covered = true;
                run = 0;
            }
            else {
                holes += covered;
                if (solid(b, x - 1, y) && solid(b, x + 1, y))
                    wells += ++run;
                else
                    run = 0;
            }
        }
    }

    return W_ROWS * row_changes + W_COLUMNS * column_changes + W_HOLES * holes + W_WELLS * wells;
}


static uint16_t state_of(uint8_t rot, int8_t x, int8_t y) {
    return (rot * SPAN + x + X_OFFSET) * SPAN + y + Y_OFFSET;
}

static void unpack(uint16_t s, uint8_t* rot, int8_t* x, int8_t* y) {
    *y = s % SPAN - Y_OFFSET;
    *x = (s / SPAN) % SPAN - X_OFFSET;
    *rot = s / (SPAN * SPAN);
}


// Whether a block is above the piece, so that moving it there is a tuck.  Walls don't count, or
// every move into the arms of the star would be one.
static bool under_something(uint16_t s) {
    cell_t cells[4];
    uint8_t rot;
    int8_t x, y;
    unpack(s, &rot, &x, &y);
    cells_of(piece.type, rot, x, y, cells);
    for (uint8_t i = 0; i < 4; i++) {
        if (cells[i].x >= 0 && cells[i].x < SIZE && first_block[cells[i].x] < cells[i].y)
            return true;
    }
    return false;
}


// Find every place the piece can come to rest, and how to get there with the fewest tucks: moves
// sideways or turns under a block.  Searches breadth first, one round for each tuck.  Returns
// how many places there are.
static uint16_t find_places(void) {
    uint16_t found = 0, later_count = 0;
    uint8_t tucks = 0;

    for (int8_t x = 0; x < SIZE; x++) {
        first_block[x] = SIZE;
        for (int8_t y = 0; y < SIZE; y++) {
            if (board[y][x]) {
                first_block[x] = y;
                break;
            }
        }
    }

    memset(seen, 0, sizeof(seen));
    uint16_t start = state_of(piece.rot, piece.x, piece.y);
    seen[start] = 1;
    parent[start] = NO_STATE;
    uint16_t head = 0, tail = 0;
    queue[tail++] = start;

    for (;;) {
        while (head < tail) {
            uint16_t s = queue[head++];
            uint8_t rot;
            int8_t x, y;
            unpack(s, &rot, &x, &y);

            for (uint8_t i = 0; i < 4; i++) {
                uint8_t m = move_order[kind][i];
                uint8_t r2 = rot;
                int8_t x2 = x, y2 = y;
                if (m == MOVE_DOWN) {
                    y2++;
                    if (hits(r2, x2, y2)) {
                        if (found < MAX_PLACES)
                            places[found++] = (place_t) { s, tucks, 0 };
                        continue;
                    }
                }
                else if (m == MOVE_TURN) {
                    x2 = turn_x(rot, x, y);
                    if (x2 == SIZE)
                        continue;
                    r2 = (rot + 1) % 4;
                }
                else {
                    x2 += m == MOVE_LEFT ? -1 : 1;
                    if (hits(r2, x2, y2))
                        continue;
                }

                uint16_t s2 = state_of(r2, x2, y2);
                if (seen[s2] == 1)
                    continue;
                if (m != MOVE_DOWN && (under_something(s) || under_something(s2))) {
                    // Only if it can't be reached in this round without one
                    if (!seen[s2]) {
                        seen[s2] = 2;
                        parent[s2] = s;
                        parent_move[s2] = m;
                        later[later_count++] = s2;
                    }
                    continue;
                }
                seen[s2] = 1;
                parent[s2] = s;
                parent_move[s2] = m;
                queue[tail++] = s2;
            }
        }

        // The next round begins from what one more tuck reaches
        if (later_count == 0)
            break;
        tucks++;
        head = tail = 0;
        for (uint16_t i = 0; i < later_count; i++) {
            if (seen[later[i]] == 2) {
                seen[later[i]] = 1;
                queue[tail++] = later[i];
            }
        }
        later_count = 0;
    }
    return found;
}


// Score dropping the piece at a place it can rest
static float evaluate(const place_t* place, float u) {
    cell_t cells[4];
    uint8_t rot;
    int8_t x, y;
    bool sky = false;
    float landing = 0;

    unpack(place->state, &rot, &x, &y);
    cells_of(piece.type, rot, x, y, cells);
    memcpy(after, board, sizeof(board));
    for (uint8_t i = 0; i < 4; i++) {
        if (is_cell(cells[i].x, cells[i].y))
            after[cells[i].y][cells[i].x] = 1;
        else
            sky = true;
        landing += cells[i].y / 4.0f;   // Bigger is lower
    }

    uint8_t cleared = sky ? 0 : clear_rows(after);
    float s = W_LANDING * landing / SIZE * 4 + W_CLEARED * cleared - roughness(after) - W_TUCKS * place->tucks;
    if (u > 0) {
        // Struggling: get sloppier and stack upward, so that it tops out near end_at
        s = s * (1 - fminf(1, u) * 0.85f) - u * 30 * landing / SIZE + random_float() * 25 * u;
    }
    if (sky)
        s += u >= 1 ? 50 : -1000;
    return s;
}


// Choose where the piece goes, and plan the moves to get it there.  Returns false if it can't
// go anywhere.
static bool choose_target(void) {
    float u = now > ramp_at ? fminf(1.3f, (now - ramp_at) / (end_at - ramp_at)) : 0;
    uint16_t count = find_places();
    if (count == 0)
        return false;

    // Score them, then sort them best first, keeping ties in the order they were found
    for (uint16_t i = 0; i < count; i++)
        places[i].score = evaluate(&places[i], u);
    for (uint16_t i = 1; i < count; i++) {
        place_t p = places[i];
        int16_t j = i - 1;
        while (j >= 0 && places[j].score < p.score) {
            places[j + 1] = places[j];
            j--;
        }
        places[j + 1] = p;
    }

    uint16_t pick = 0;
    if (random_float() < BLUNDER && places[0].score > -500) {
        uint16_t ok = 0;
        while (ok < count && places[ok].score > -500)
            ok++;
        uint16_t pool = (uint16_t)ceilf(ok * 0.4f);
        if (pool < 1)
            pool = 1;
        pick = (uint16_t)floorf(random_float() * pool);
    }
    else {
        float total = 0;
        for (uint16_t i = 0; i < count; i++)
            total += expf((places[i].score - places[0].score) / TEMPERATURE);
        float r = random_float() * total;
        uint16_t i;
        for (i = 0; i < count; i++) {
            r -= expf((places[i].score - places[0].score) / TEMPERATURE);
            if (r <= 0)
                break;
        }
        pick = i < count ? i : 0;   // Rounding left some over
    }

    // Walk back from there to where the piece is now
    uint16_t s = places[pick].state;
    uint8_t n = 0;
    for (uint16_t t = s; parent[t] != NO_STATE; t = parent[t])
        n++;
    if (n > MAX_PATH)
        n = MAX_PATH;
    path_length = n;
    path_next = 0;
    for (uint16_t t = s; parent[t] != NO_STATE && n > 0; t = parent[t])
        path[--n] = parent_move[t];
    return true;
}


static bool spawn(void) {
    piece.type = next_type();
    piece.rot = 0;
    piece.x = SIZE / 2 - (shapes[piece.type].size + 1) / 2;
    // On the classic board it begins in the top row; on the star, just above the top point
    int8_t top = SIZE;
    for (uint8_t i = 0; i < 4; i++) {
        if (shapes[piece.type].cells[i].y < top)
            top = shapes[piece.type].cells[i].y;
    }
    piece.y = (kind == TETRIS_CLASSIC ? CLASSIC_TOP : -1) - top;
    piece.shown_x = piece.x;
    piece.shown_y = piece.y - 1;
    has_piece = true;
    pieces++;

    if (hits(piece.rot, piece.x, piece.y))
        return false;
    return choose_target();
}


static void top_out(void) {
    state = CURTAIN;
    ending = 0;
}


static void lock(void) {
    cell_t cells[4];
    bool above = false;

    cells_of(piece.type, piece.rot, piece.x, piece.y, cells);
    for (uint8_t i = 0; i < 4; i++) {
        if (is_cell(cells[i].x, cells[i].y)) {
            board[cells[i].y][cells[i].x] = piece.type + 1;
            lock_flash[cells[i].y][cells[i].x] = 1.0f;
        }
        else {
            above = true;
        }
    }
    has_piece = false;

    uint8_t full = 0;
    for (uint8_t y = 0; y < SIZE; y++) {
        full_rows[y] = row_full(board, y);
        full += full_rows[y];
    }

    // Full rows blink while nothing moves, then clear
    if (above)
        top_out();
    else if (full > 0) {
        clearing = true;
        clearing_seconds = 0;
        if (on_clear != NULL)
            on_clear(full);
    }
    else if (!spawn()) {
        top_out();
    }
}


static void finish_clear(void) {
    clearing = false;
    lines += clear_rows(board);

    // Rows that fell dim for a moment
    for (uint8_t y = 0; y < SIZE; y++) {
        for (uint8_t below = y + 1; below < SIZE; below++) {
            if (full_rows[below]) {
                row_shift[y] += 1;
                break;
            }
        }
    }
    memset(lock_flash, 0, sizeof(lock_flash));

    if (!spawn())
        top_out();
}


// Make one move.  Returns whether the piece moved.
static bool step(uint8_t move) {
    if (!has_piece)
        return false;

    if (move == MOVE_DOWN) {
        if (!hits(piece.rot, piece.x, piece.y + 1)) {
            piece.y++;
            return true;
        }
        lock();
        return false;
    }

    if (move == MOVE_TURN) {
        int8_t x = turn_x(piece.rot, piece.x, piece.y);
        if (x == SIZE)
            return false;
        piece.rot = (piece.rot + 1) % 4;
        piece.x = x;
        return true;
    }

    int8_t dx = move == MOVE_LEFT ? -1 : 1;
    if (!hits(piece.rot, piece.x + dx, piece.y)) {
        piece.x += dx;
        return true;
    }
    return false;
}


static uint8_t next_move(void) {
    return path_next < path_length ? path[path_next++] : MOVE_DOWN;
}


// Take the next move toward the target, or two if they're both down
static void act(void) {
    if (!has_piece || clearing || state != PLAYING)
        return;
    uint8_t move = next_move();
    if (move == MOVE_DOWN) {
        bool more = path_next < path_length;
        if (step(MOVE_DOWN) && !(more && path[path_next] != MOVE_DOWN))
            step(next_move());
    }
    else {
        step(move);
    }
}


void tetris_reset(enum tetris_board board_kind) {
    rotations_init();
    board_init(board_kind);

    memset(board, 0, sizeof(board));
    memset(row_shift, 0, sizeof(row_shift));
    memset(lock_flash, 0, sizeof(lock_flash));
    has_piece = false;
    clearing = false;
    bag_left = 0;
    state = PLAYING;
    now = 0;
    ending = 0;
    step_timer = 0;
    lines = pieces = 0;

    // Play loosely until ramp_at, then struggle so that the stack tops out around end_at
    end_at = timing[kind].end_seconds + (random_float() - 0.5f) * timing[kind].end_spread;
    ramp_at = end_at * (0.55f + 0.15f * random_float());

    if (!spawn())
        top_out();
    tetris_update(0, 0);
}


float tetris_speed(float seconds) {
    return powf(SPEEDUP, seconds / 10.0f);
}

void tetris_update(float seconds, float time) {
    now = time;
    if (state == PLAYING && now > end_at + GIVE_UP)
        top_out();

    float shift_fade = expf(-seconds / 0.05f), lock_fade = expf(-seconds / 0.12f);
    for (uint8_t y = 0; y < SIZE; y++) {
        row_shift[y] *= shift_fade;
        if (row_shift[y] < 0.01f)
            row_shift[y] = 0;
        for (uint8_t x = 0; x < SIZE; x++)
            lock_flash[y][x] *= lock_fade;
    }

    if (clearing) {
        clearing_seconds += seconds;
        if (clearing_seconds >= 2 * CLEAR_BLINKS * CLEAR_BLINK_SECONDS)
            finish_clear();
    }

    if (state == PLAYING && has_piece && !clearing) {
        // The pieces keep time with the tempo, which rises as the game goes on, not with the notes
        float interval = STEP_SECONDS / tetris_speed(now);
        step_timer += seconds;
        if (step_timer >= interval) {
            step_timer = fminf(step_timer - interval, interval);
            act();
        }
    }

    uint8_t rows = bottom_row - top_row + 1;
    if (state == CURTAIN) {
        ending += seconds;
        if (ending > STUCK_SECONDS)
            has_piece = false;
        if (ending > STUCK_SECONDS + rows * CURTAIN_ROW_SECONDS)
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
        while (!hits(piece.rot, piece.x, y + 1))
            y++;
        cells_of(piece.type, piece.rot, piece.x, y, ghost);
    }

    // The curtain rises from the bottom once the last piece has flickered, and stays up
    if (state == CURTAIN)
        curtain_row = bottom_row - (int8_t)floorf(fmaxf(0, ending - STUCK_SECONDS) / CURTAIN_ROW_SECONDS);
    else
        curtain_row = state == PLAYING ? SIZE : -1;
    stuck = state == CURTAIN && ending < STUCK_SECONDS ? 0.5f + 0.5f * cosf(ending * 40.0f) : 1.0f;
}


bool tetris_on_board(uint8_t x, uint8_t y) {
    return x < SIZE && y < SIZE && (kind == TETRIS_STAR || cell[y][x]);
}


float tetris_level(uint8_t x, uint8_t y, float background) {
    if (x >= SIZE || y >= SIZE)
        return 0;

    if (!tetris_on_board(x, y))
        return anim_clamp(background);

    // Full rows blink before they clear: on, off, on, off...
    if (clearing && full_rows[y])
        return (int)(clearing_seconds / CLEAR_BLINK_SECONDS) % 2 == 0 ? 1.0f : 0;

    float v = 0;
    uint8_t c = board[y][x];
    if (c) {
        v = shapes[c - 1].level;
        if (row_shift[y] > 0)
            v *= anim_clamp(1.0f - row_shift[y] * 0.5f);
    }
    if (y >= curtain_row)
        v = fmaxf(v, 0.6f);
    if (lock_flash[y][x] > 0)
        v = fmaxf(v, shapes[c ? c - 1 : 0].level + 0.55f * lock_flash[y][x]);

    if (has_ghost) {
        for (uint8_t i = 0; i < 4; i++) {
            if (ghost[i].x == x && ghost[i].y == y)
                v = fmaxf(v, 0.2f);
        }
    }

    // The piece glides between cells, so it lights the LEDs near it in proportion
    if (has_piece) {
        for (uint8_t i = 0; i < 4; i++) {
            const cell_t* p = &rotations[piece.type][piece.rot][i];
            float cover = anim_clamp(1.0f - fabsf(piece.shown_x + p->x - x))
                        * anim_clamp(1.0f - fabsf(piece.shown_y + p->y - y));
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


bool tetris_curtain_rising(void) {
    return state == TOPPED || (state == CURTAIN && ending > STUCK_SECONDS);
}


void tetris_on_clear(void (*callback)(uint8_t lines)) {
    on_clear = callback;
}


uint16_t tetris_lines(void) {
    return lines;
}


uint16_t tetris_pieces(void) {
    return pieces;
}
