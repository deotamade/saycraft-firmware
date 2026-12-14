/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdint.h>

enum { JS_DRAW_LIMIT = 48, JS_DRAW_ARGS = 6 };
typedef enum { JS_DRAW_CIRCLE, JS_DRAW_RECT, JS_DRAW_LINE, JS_DRAW_ARC, JS_DRAW_TRIANGLE } js_draw_kind_t;

typedef struct {
    uint32_t color;
    uint16_t p[JS_DRAW_ARGS];
    uint8_t kind, opacity;
} js_draw_t;
