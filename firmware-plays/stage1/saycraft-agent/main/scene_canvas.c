/* SPDX-License-Identifier: Apache-2.0 */
#include "scene_canvas.h"

#include <math.h>
#include <string.h>

typedef struct {
    int x, y, tile;
} board_t;

static board_t board_position(const js_maze_spec_t *maze)
{
    const int tile = 240 / LV_MAX(maze->cols, maze->rows);
    return (board_t){(360 - maze->cols * tile) / 2, (360 - maze->rows * tile) / 2, tile};
}

static void rect(lv_draw_ctx_t *draw, int x, int y, int w, int h, int radius, uint32_t color, lv_opa_t opa)
{
    const lv_area_t area = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect_dsc_t style;
    lv_draw_rect_dsc_init(&style);
    style.bg_color = lv_color_hex(color);
    style.bg_opa = opa;
    style.radius = radius;
    lv_draw_rect(draw, &style, &area);
}

static void circle(lv_draw_ctx_t *draw, int x, int y, int radius, uint32_t color, lv_opa_t opa)
{
    rect(draw, x - radius, y - radius, 2 * radius, 2 * radius, LV_RADIUS_CIRCLE, color, opa);
}

static void line(lv_draw_ctx_t *draw, lv_point_t a, lv_point_t b, int width, uint32_t color, lv_opa_t opa)
{
    lv_draw_line_dsc_t style;
    lv_draw_line_dsc_init(&style);
    style.color = lv_color_hex(color);
    style.opa = opa;
    style.width = width;
    style.round_start = style.round_end = true;
    lv_draw_line(draw, &style, &a, &b);
}

static void draw_command(lv_draw_ctx_t *draw, int x, int y, const js_draw_t *command)
{
    const uint16_t *p = command->p;
    const uint32_t color = command->color;
    const lv_opa_t opa = command->opacity;
    const lv_point_t a = {x + p[0], y + p[1]};
    switch (command->kind) {
    case JS_DRAW_CIRCLE:
        circle(draw, a.x, a.y, p[2], color, opa);
        break;
    case JS_DRAW_RECT:
        rect(draw, a.x, a.y, p[2], p[3], p[4], color, opa);
        break;
    case JS_DRAW_LINE:
        line(draw, a, (lv_point_t){x + p[2], y + p[3]}, p[4], color, opa);
        break;
    case JS_DRAW_ARC: {
        lv_draw_arc_dsc_t style;
        lv_draw_arc_dsc_init(&style);
        style.color = lv_color_hex(color);
        style.opa = opa;
        style.width = p[5];
        style.rounded = true;
        lv_draw_arc(draw, &style, &a, p[2], p[3], p[4]);
        break;
    }
    case JS_DRAW_TRIANGLE: {
        const lv_point_t vertices[] = {a, {x + p[2], y + p[3]}, {x + p[4], y + p[5]}};
        lv_draw_rect_dsc_t style;
        lv_draw_rect_dsc_init(&style);
        style.bg_color = lv_color_hex(color);
        style.bg_opa = opa;
        lv_draw_triangle(draw, &style, vertices);
        break;
    }
    }
}

static void draw_maze(lv_draw_ctx_t *draw, const lv_area_t *area, const scene_canvas_t *canvas)
{
    const js_maze_spec_t *maze = &canvas->maze;
    const board_t board = board_position(maze);
    const int tile = board.tile, x = area->x1 + board.x, y = area->y1 + board.y;
    rect(draw, x, y, maze->cols * tile, maze->rows * tile, 0, maze->floor, LV_OPA_COVER);
    for (int row = 0; row < maze->rows; row++) {
        const int top = y + row * tile;
        if (top > draw->clip_area->y2 || top + tile <= draw->clip_area->y1) continue;
        for (int col = 0; col < maze->cols;) {
            const char cell = maze->cells[row][col];
            const int left = x + col * tile;
            if (cell == '#') {
                const int first = col++;
                while (col < maze->cols && maze->cells[row][col] == '#') col++;
                rect(draw, left, top, (col - first) * tile, tile, 0, maze->wall, LV_OPA_COVER);
            } else {
                if (cell == 'E' || cell == 'S') {
                    const bool goal = cell == 'E';
                    circle(draw, left + tile / 2, top + tile / 2, goal ? tile * 2 / 5 : tile / 5,
                           goal ? maze->goal : maze->wall, LV_OPA_COVER);
                    if (goal && !canvas->ball.won)
                        circle(draw, left + tile / 2, top + tile / 2, tile / 4, maze->floor, LV_OPA_COVER);
                }
                col++;
            }
        }
    }
    const int bx = x + lroundf(canvas->ball.x * tile), by = y + lroundf(canvas->ball.y * tile);
    const int r = lroundf(tile * JS_MAZE_BALL_RADIUS);
    circle(draw, bx, by + 2, r, 0x000000, LV_OPA_50);
    circle(draw, bx, by, r, canvas->ball.won ? maze->goal : maze->ball, LV_OPA_COVER);
    circle(draw, bx - r / 3, by - r / 3, LV_MAX(1, r / 4), 0xffffff, LV_OPA_80);
    if (canvas->ball.won) {
        const int cx = area->x1 + 180, cy = y - 19;
        circle(draw, cx, cy, 14, maze->goal, LV_OPA_COVER);
        const lv_point_t bend = {cx - 2, cy + 4};
        line(draw, (lv_point_t){cx - 6, cy}, bend, 3, maze->floor, LV_OPA_COVER);
        line(draw, bend, (lv_point_t){cx + 6, cy - 5}, 3, maze->floor, LV_OPA_COVER);
    }
}

static void draw_canvas(lv_event_t *event)
{
    const scene_canvas_t *canvas = lv_event_get_user_data(event);
    lv_draw_ctx_t *draw = lv_event_get_draw_ctx(event);
    lv_area_t area;
    lv_obj_get_coords(canvas->object, &area);
    for (unsigned i = 0; i < canvas->draw_count; i++)
        draw_command(draw, area.x1, area.y1, &canvas->draw[i]);
    if (canvas->maze.rows) draw_maze(draw, &area, canvas);
}

bool scene_canvas_init(scene_canvas_t *canvas, lv_obj_t *parent)
{
    canvas->object = lv_obj_create(parent);
    if (!canvas->object) return false;
    lv_obj_remove_style_all(canvas->object);
    lv_obj_clear_flag(canvas->object, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(canvas->object, 0, 0);
    lv_obj_set_size(canvas->object, 360, 360);
    lv_obj_add_event_cb(canvas->object, draw_canvas, LV_EVENT_DRAW_MAIN, canvas);
    return true;
}

static bool same_command(const js_draw_t *a, const js_draw_t *b)
{
    return a->kind == b->kind && a->color == b->color && a->opacity == b->opacity &&
        !memcmp(a->p, b->p, sizeof(a->p));
}

static lv_area_t command_bounds(const js_draw_t *command)
{
    const uint16_t *p = command->p;
    switch (command->kind) {
    case JS_DRAW_CIRCLE:
    case JS_DRAW_ARC:
        return (lv_area_t){p[0] - p[2] - 1, p[1] - p[2] - 1, p[0] + p[2] + 1, p[1] + p[2] + 1};
    case JS_DRAW_RECT:
        return (lv_area_t){p[0], p[1], p[0] + p[2], p[1] + p[3]};
    case JS_DRAW_LINE: {
        const int pad = (p[4] + 1) / 2 + 1;
        return (lv_area_t){LV_MIN(p[0], p[2]) - pad, LV_MIN(p[1], p[3]) - pad,
                           LV_MAX(p[0], p[2]) + pad, LV_MAX(p[1], p[3]) + pad};
    }
    case JS_DRAW_TRIANGLE:
        return (lv_area_t){LV_MIN(p[0], LV_MIN(p[2], p[4])) - 1, LV_MIN(p[1], LV_MIN(p[3], p[5])) - 1,
                           LV_MAX(p[0], LV_MAX(p[2], p[4])) + 1, LV_MAX(p[1], LV_MAX(p[3], p[5])) + 1};
    }
    return (lv_area_t){0, 0, 359, 359};
}

static void invalidate(lv_obj_t *object, lv_area_t area)
{
    lv_area_t coords;
    lv_obj_get_coords(object, &coords);
    area.x1 += coords.x1;
    area.x2 += coords.x1;
    area.y1 += coords.y1;
    area.y2 += coords.y1;
    lv_obj_invalidate_area(object, &area);
}

static void update_draw(scene_canvas_t *canvas, const js_view_t *view)
{
    const unsigned count = LV_MAX(canvas->draw_count, view->draw_count);
    for (unsigned i = 0; i < count; i++) {
        const bool before = i < canvas->draw_count, after = i < view->draw_count;
        if (before && after && same_command(&canvas->draw[i], &view->draw[i])) continue;
        if (before) invalidate(canvas->object, command_bounds(&canvas->draw[i]));
        if (after) invalidate(canvas->object, command_bounds(&view->draw[i]));
    }
    memcpy(canvas->draw, view->draw, view->draw_count * sizeof(view->draw[0]));
    canvas->draw_count = view->draw_count;
}

static bool same_board(const js_maze_spec_t *a, const js_maze_spec_t *b)
{
    return a->rows == b->rows && a->cols == b->cols &&
        !memcmp(a->cells, b->cells, sizeof(a->cells));
}

void scene_canvas_update(scene_canvas_t *canvas, const js_view_t *view, uint32_t elapsed,
                         const js_motion_t *motion)
{
    update_draw(canvas, view);
    const js_maze_spec_t *maze = &view->maze;
    const bool same = same_board(&canvas->maze, maze);
    const bool reenter = !same || canvas->maze.reset != maze->reset;
    const bool recolor = canvas->maze.wall != maze->wall || canvas->maze.floor != maze->floor ||
        canvas->maze.ball != maze->ball || canvas->maze.goal != maze->goal;
    canvas->maze = *maze;
    if (reenter || recolor) lv_obj_invalidate(canvas->object);
    if (!maze->rows) {
        canvas->ball.won = false;
        return;
    }
    if (reenter) js_maze_reset(&canvas->ball, maze, elapsed);

    const board_t board = board_position(maze);
    const int ox = lroundf(canvas->ball.x * board.tile), oy = lroundf(canvas->ball.y * board.tile);
    const bool was_won = canvas->ball.won;
    js_maze_step(&canvas->ball, maze, elapsed, motion);
    const int nx = lroundf(canvas->ball.x * board.tile), ny = lroundf(canvas->ball.y * board.tile);
    if (was_won != canvas->ball.won) lv_obj_invalidate(canvas->object);
    else if (ox != nx || oy != ny) {
        const int pad = lroundf(board.tile * JS_MAZE_BALL_RADIUS) + 3;
        invalidate(canvas->object, (lv_area_t){
            board.x + LV_MIN(ox, nx) - pad, board.y + LV_MIN(oy, ny) - pad,
            board.x + LV_MAX(ox, nx) + pad, board.y + LV_MAX(oy, ny) + pad,
        });
    }
}
