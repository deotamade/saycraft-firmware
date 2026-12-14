/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "js_physics.h"

enum { JS_MAZE_MIN = 5, JS_MAZE_MAX = 15 };
#define JS_MAZE_BALL_RADIUS 0.28f

typedef struct {
    char cells[JS_MAZE_MAX][JS_MAZE_MAX];
    uint8_t rows, cols;
    uint32_t reset, wall, floor, ball, goal;
} js_maze_spec_t;

typedef struct {
    uint32_t elapsed, credit;
    float x, y, vx, vy;
    bool won;
} js_maze_t;

typedef enum {
    JS_MAZE_VALID,
    JS_MAZE_BAD_DIMENSIONS,
    JS_MAZE_OPEN_BORDER,
    JS_MAZE_BAD_CELL,
    JS_MAZE_BAD_MARKERS,
    JS_MAZE_NO_ROUTE,
} js_maze_validation_t;

/** Returns the first invalid dimension, border, tile, marker or route in a rectangular maze. */
js_maze_validation_t js_maze_validate(const js_maze_spec_t *maze);

/** Places the ball at the start of a validated board and clears the win. */
void js_maze_reset(js_maze_t *state, const js_maze_spec_t *maze, uint32_t elapsed);

/** Advances a validated board in tile coordinates, freezing without fresh tilt or after a win. */
void js_maze_step(js_maze_t *state, const js_maze_spec_t *maze, uint32_t elapsed, const js_motion_t *motion);
