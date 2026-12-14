/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "js_runtime.h"
#include "js_canvas.h"
#include "js_3d.h"
#include "js_maze.h"
#include "js_physics.h"
#include "js_sound.h"

enum { JS_VIEW_ITEMS = 5, JS_VIEW_TEXT = 33, JS_VIEW_ACTION = 17, JS_VIEW_LABELS = 8 };

typedef enum { JS_TITLE, JS_METRIC, JS_TEXT, JS_ROW, JS_BUTTON } js_item_kind_t;
typedef enum { JS_MINT, JS_PAPER, JS_PIXEL, JS_EMBER } js_theme_t;
typedef enum {
    JS_EFFECT_NONE, JS_PANEL_WIFI, JS_PANEL_COVER,
    JS_REC_RECORD, JS_REC_STOP, JS_REC_PLAY,
} js_effect_t;

typedef struct {
    js_item_kind_t kind;
    char text[JS_VIEW_TEXT], action[JS_VIEW_ACTION];
    bool marked, caption_font;
} js_item_t;

typedef struct {
    int16_t x, y, w, h;
} js_box_t;

typedef struct {
    js_box_t box;
    char action[JS_VIEW_ACTION];
    int16_t preview_x, preview_y;
    bool has_preview;
} js_tap_region_t;

typedef struct {
    char text[JS_VIEW_TEXT];
    uint16_t x, y;
    uint8_t opacity, size;
    uint32_t color;
} js_label_t;

typedef struct {
    js_theme_t theme;
    bool motion, mic_level, rain;
    js_physics_spec_t physics;
    int ring; /* -1 hides the ring. */
    js_sound_t sound; /* One playback per new seq; JS_SOUND_NONE requests nothing. */
    js_maze_spec_t maze;
    js_3d_pose_t pose;
    uint8_t draw_count;
    js_draw_t draw[JS_DRAW_LIMIT];
    js_tap_region_t tap_region;
    uint8_t label_count;
    js_label_t labels[JS_VIEW_LABELS];
    int count;
    js_item_t items[JS_VIEW_ITEMS];
} js_view_t;

typedef enum { JS_TOUCH_NONE, JS_TOUCH_TAP, JS_SWIPE_LEFT, JS_SWIPE_RIGHT, JS_SWIPE_UP, JS_SWIPE_DOWN } js_touch_result_t;
typedef enum { JS_TOUCH_BEGIN, JS_TOUCH_MOVE, JS_TOUCH_END, JS_TOUCH_CANCEL } js_touch_step_t;
typedef struct {
    int16_t x, y;
    bool down, moved;
} js_touch_t;

/** Tracks one press and classifies its release. A canceled press cannot commit an input. */
js_touch_result_t js_touch_update(js_touch_t *touch, js_touch_step_t step, int16_t x, int16_t y);

/** Returns the guest-owned immutable geometry, or NULL for a 2D app. */
const js_3d_geometry_t *js_view_geometry(const saycraft_js_guest_t *guest);

/**
 * Validates startup and the primary tap, including the first arcade play tap after start.
 * The preview applies no device effects.
 * @param source Complete QuickJS script.
 * @param initial Receives the valid first frame on success.
 * @param failure Optional output for a static diagnostic on rejection, or NULL on success.
 * @returns A fresh guest at frame zero on success, or NULL on rejection.
 */
saycraft_js_guest_t *js_view_open_checked(const char *source, js_view_t *initial, const char **failure);

/**
 * Requires visible opening artwork and animated gameplay after one full-screen start tap.
 * @param source Complete QuickJS script.
 * @param initial Receives the valid first frame on success.
 * @param failure Optional output for a static diagnostic on rejection, or NULL on success.
 * @returns A fresh guest at frame zero on success, or NULL on rejection.
 */
saycraft_js_guest_t *js_view_open_flight(const char *source, js_view_t *initial, const char **failure);

/** Read a complete view. A null mic_dbfs pointer means no current microphone sample. */
bool js_view_read(saycraft_js_guest_t *guest, uint32_t elapsed, const char *recorder,
                  uint32_t duration, const js_motion_t *motion, const float *mic_dbfs,
                  bool maze_won, js_view_t *view);

/**
 * Runs a tap callback and attaches a returned sound request to the next valid frame.
 * @param guest App that received the tap.
 * @param elapsed Elapsed app milliseconds.
 * @param action Hit item's or region's action name.
 * @param x Screen-relative release coordinate on the horizontal axis.
 * @param y Screen-relative release coordinate on the vertical axis.
 * @param effect Receives the validated device request or JS_EFFECT_NONE.
 * @returns True if the callback and its return value were accepted.
 */
bool js_view_action(saycraft_js_guest_t *guest, uint32_t elapsed, const char *action,
                    int16_t x, int16_t y, js_effect_t *effect);

/** Returns whether the app provides the optional gesture callback. */
bool js_view_has_gesture(const saycraft_js_guest_t *guest);

/** Runs the optional swipe handler with release coordinates and the elapsed app time. */
bool js_view_gesture(saycraft_js_guest_t *guest, uint32_t elapsed, js_touch_result_t swipe,
                     int16_t x, int16_t y, js_effect_t *effect);

/** Position a validated view's items in the 360 px round screen's content area. */
void js_view_layout(const js_view_t *view, js_box_t boxes[JS_VIEW_ITEMS]);

/** Return the hit action's item index, JS_VIEW_ITEMS for the drawing region, or -1. */
int js_view_hit(const js_view_t *view, const js_box_t boxes[JS_VIEW_ITEMS], int x, int y);
