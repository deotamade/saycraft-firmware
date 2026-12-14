/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "js_view.h"
#include "lvgl.h"

typedef struct {
    lv_obj_t *object;
    js_maze_spec_t maze;
    js_maze_t ball;
    js_draw_t draw[JS_DRAW_LIMIT];
    uint8_t draw_count;
} scene_canvas_t;

/** Creates the drawing layer owned by the app root. Returns false on allocation failure. */
bool scene_canvas_init(scene_canvas_t *canvas, lv_obj_t *parent);

/** Publishes bounded drawing commands and advances the native maze with the current tilt. */
void scene_canvas_update(scene_canvas_t *canvas, const js_view_t *view, uint32_t elapsed,
                         const js_motion_t *motion);
