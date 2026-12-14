/* SPDX-License-Identifier: Apache-2.0 */
#include "js_view.h"
#include <stdlib.h>

static const int heights[] = {28, 74, 24, 44, 44};

void js_view_layout(const js_view_t *view, js_box_t boxes[JS_VIEW_ITEMS])
{
    int gap = 8;
    int total = -gap;
    int lines = 0;
    for (int i = 0; i < view->count; i++) {
        const js_item_kind_t kind = view->items[i].kind;
        const bool pair = kind == JS_BUTTON && i + 1 < view->count && view->items[i + 1].kind == JS_BUTTON;
        const int width = kind == JS_BUTTON && !pair ? 152 : 240;
        boxes[i] = (js_box_t){(360 - width) / 2, total + gap, width, heights[kind]};
        total += gap + heights[kind];
        lines++;
        if (pair) {
            boxes[i].w = 116;
            boxes[i + 1] = boxes[i];
            boxes[++i].x = 184;
        }
    }
    if (total > 240) {
        // Up to five items fit by reducing gaps first, then shortening metric rows.
        const int smaller_gap = 4;
        total -= (lines - 1) * (gap - smaller_gap);
        int offset = 0;
        for (int i = 0; i < view->count; i++) {
            boxes[i].y -= offset;
            if (view->items[i].kind == JS_METRIC && total > 240) {
                const int cut = total - 240 < 36 ? total - 240 : 36;
                boxes[i].h -= cut;
                total -= cut;
                offset += cut;
            }
            if (i + 1 < view->count && boxes[i + 1].x == 184) {
                boxes[i + 1].y = boxes[i].y;
                i++;
            }
            offset += gap - smaller_gap;
        }
    }
    for (int i = 0; i < view->count; i++) boxes[i].y += (360 - total) / 2;
}

static bool contains(js_box_t box, int x, int y)
{
    return x >= box.x && x < box.x + box.w && y >= box.y && y < box.y + box.h;
}

int js_view_hit(const js_view_t *view, const js_box_t boxes[JS_VIEW_ITEMS], int x, int y)
{
    for (int i = 0; i < view->count; i++) {
        if (view->items[i].action[0] && contains(boxes[i], x, y)) return i;
    }
    return view->tap_region.action[0] && contains(view->tap_region.box, x, y) ? JS_VIEW_ITEMS : -1;
}

js_touch_result_t js_touch_update(js_touch_t *touch, js_touch_step_t step, int16_t x, int16_t y)
{
    enum { TAP_SLOP = 18, SWIPE_DISTANCE = 30 };
    if (step == JS_TOUCH_BEGIN) {
        *touch = (js_touch_t){.x = x, .y = y, .down = true};
        return JS_TOUCH_NONE;
    }
    if (step == JS_TOUCH_CANCEL) touch->down = false;
    if (!touch->down) return JS_TOUCH_NONE;

    const int dx = (int)x - touch->x, dy = (int)y - touch->y;
    const int ax = abs(dx), ay = abs(dy);
    touch->moved = touch->moved || ax >= TAP_SLOP || ay >= TAP_SLOP;
    if (step != JS_TOUCH_END) return JS_TOUCH_NONE;
    touch->down = false;
    if (ax >= SWIPE_DISTANCE && ax > ay) return dx < 0 ? JS_SWIPE_LEFT : JS_SWIPE_RIGHT;
    if (ay >= SWIPE_DISTANCE && ay > ax) return dy < 0 ? JS_SWIPE_UP : JS_SWIPE_DOWN;
    return touch->moved ? JS_TOUCH_NONE : JS_TOUCH_TAP;
}
