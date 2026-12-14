/* SPDX-License-Identifier: Apache-2.0 */
#include "js_maze.h"

#include <math.h>
#include <string.h>

js_maze_validation_t js_maze_validate(const js_maze_spec_t *maze)
{
    const int rows = maze->rows, cols = maze->cols;
    if (rows < JS_MAZE_MIN || rows > JS_MAZE_MAX || cols < JS_MAZE_MIN || cols > JS_MAZE_MAX)
        return JS_MAZE_BAD_DIMENSIONS;
    int start = -1, goal = -1;
    for (int y = 0; y < rows; y++) {
        for (int x = 0; x < cols; x++) {
            const char cell = maze->cells[y][x];
            if (cell == '#') continue;
            if (y == 0 || y == rows - 1 || x == 0 || x == cols - 1) return JS_MAZE_OPEN_BORDER;
            if (cell == '.') continue;
            if (cell == 'S') {
                if (start >= 0) return JS_MAZE_BAD_MARKERS;
                start = y * cols + x;
            } else if (cell == 'E') {
                if (goal >= 0) return JS_MAZE_BAD_MARKERS;
                goal = y * cols + x;
            } else {
                return JS_MAZE_BAD_CELL;
            }
        }
    }
    if (start < 0 || goal < 0) return JS_MAZE_BAD_MARKERS;

    bool visited[JS_MAZE_MAX * JS_MAZE_MAX] = {0};
    uint8_t queue[JS_MAZE_MAX * JS_MAZE_MAX] = {(uint8_t)start};
    visited[start] = true;
    const int offsets[] = {-cols, cols, -1, 1};
    unsigned tail = 1;
    for (unsigned head = 0; head < tail; head++) {
        const int cell = queue[head];
        if (cell == goal) return JS_MAZE_VALID;
        for (unsigned d = 0; d < sizeof(offsets) / sizeof(offsets[0]); d++) {
            const int next = cell + offsets[d];
            if (!visited[next] && maze->cells[next / cols][next % cols] != '#') {
                visited[next] = true;
                queue[tail++] = (uint8_t)next;
            }
        }
    }
    return JS_MAZE_NO_ROUTE;
}

void js_maze_reset(js_maze_t *state, const js_maze_spec_t *maze, uint32_t elapsed)
{
    *state = (js_maze_t){.elapsed = elapsed};
    for (unsigned y = 0; y < maze->rows; y++) {
        const char *start = memchr(maze->cells[y], 'S', maze->cols);
        if (!start) continue;
        state->x = start - maze->cells[y] + 0.5f;
        state->y = y + 0.5f;
        return;
    }
}

static float clamp(float value, float low, float high)
{
    return fminf(fmaxf(value, low), high);
}

static bool hits_wall(const js_maze_spec_t *maze, float x, float y)
{
    const float r = JS_MAZE_BALL_RADIUS;
    for (int row = (int)floorf(y - r); row <= (int)floorf(y + r); row++) {
        for (int col = (int)floorf(x - r); col <= (int)floorf(x + r); col++) {
            if (row < 0 || row >= maze->rows || col < 0 || col >= maze->cols) return true;
            if (maze->cells[row][col] != '#') continue;
            const float dx = x - clamp(x, col, col + 1);
            const float dy = y - clamp(y, row, row + 1);
            if (dx * dx + dy * dy < r * r) return true;
        }
    }
    return false;
}

void js_maze_step(js_maze_t *state, const js_maze_spec_t *maze, uint32_t elapsed, const js_motion_t *motion)
{
    const unsigned gap = elapsed - state->elapsed;
    state->elapsed = elapsed;
    if (state->won || !motion) {
        state->vx = state->vy = 0;
        state->credit = 0;
        return;
    }
    enum { HZ = 120, MAX_GAP_MS = 50 };
    const float gx = clamp(motion->gravity_x, -1, 1);
    const float gy = clamp(motion->gravity_y, -1, 1);
    state->credit += (gap < MAX_GAP_MS ? gap : MAX_GAP_MS) * HZ;
    while (state->credit >= 1000) {
        state->credit -= 1000;
        state->vx = clamp((state->vx + gx * 32 / HZ) * .969f, -7, 7);
        state->vy = clamp((state->vy + gy * 32 / HZ) * .969f, -7, 7);
        const float x = state->x + state->vx / HZ, y = state->y + state->vy / HZ;
        if (hits_wall(maze, x, state->y)) state->vx = 0;
        else state->x = x;
        if (hits_wall(maze, state->x, y)) state->vy = 0;
        else state->y = y;

        const int col = (int)state->x, row = (int)state->y;
        if (maze->cells[row][col] == 'E' &&
            fabsf(state->x - col - .5f) <= .33f && fabsf(state->y - row - .5f) <= .33f) {
            state->won = true;
            state->vx = state->vy = 0;
            return;
        }
    }
}
