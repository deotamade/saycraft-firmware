/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdint.h>
#include "lvgl.h"

enum { SCENE_POINTS = 24, SCENE_WHEEL_LABELS = 6, SCENE_WHEEL_LABEL_BYTES = 13 };

typedef enum {
    SCENE_DRAW_LINE, SCENE_DRAW_SPARK, SCENE_DRAW_SUN, SCENE_DRAW_CLOUD, SCENE_DRAW_LAMP,
    SCENE_DRAW_CHECK, SCENE_DRAW_SQUARE, SCENE_DRAW_MIC, SCENE_DRAW_TICKS, SCENE_DRAW_DOTS,
    SCENE_DRAW_WAVE, SCENE_DRAW_WHEEL, SCENE_DRAW_EDGE,
} scene_draw_kind_t;

typedef struct {
    int x, y, w, h, radius, stroke, progress, count, angle;
    scene_draw_kind_t variant;
    uint32_t color, track, accent, ink, on;
    lv_point_t points[SCENE_POINTS];
    char labels[SCENE_WHEEL_LABELS][SCENE_WHEEL_LABEL_BYTES];
} scene_mark_t;

/** Draws a validated Lua graphic inside its LVGL object's existing clip.
 * @param event LV_EVENT_DRAW_MAIN with the mark stored as event user data.
 */
void scene_draw_mark(lv_event_t *event);
