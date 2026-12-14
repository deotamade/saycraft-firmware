/* SPDX-License-Identifier: Apache-2.0 */
#include "standby.h"
#include "standby_gaze.h"

#include "esp_random.h"
#include <string.h>

enum { CENTER = 180, FACE_POLLS_US = 33333 };
static lv_obj_t *face, *time_label;
static saycraft_reminder_clock_t dial;
static saycraft_gaze_t gaze;
static int64_t next_pose_us;
static bool shown, timed;

typedef struct {
    int radius, x, y, width, height;
} eye_pose_t;

static eye_pose_t eyes;

static lv_point_t radial(unsigned minute, int distance)
{
    /* A whole local day occupies the upper arc, leaving the lower arc to the reminder. */
    const int quarter = (minute * 576 + 720) / 1440;
    const int angle = quarter / 4 - 72, fraction = quarter % 4;
    const int x = lv_trigo_sin(angle) * (4 - fraction) + lv_trigo_sin(angle + 1) * fraction;
    const int y = lv_trigo_cos(angle) * (4 - fraction) + lv_trigo_cos(angle + 1) * fraction;
    return (lv_point_t){ CENTER + x * distance / (4 * LV_TRIGO_SIN_MAX),
                         CENTER - y * distance / (4 * LV_TRIGO_SIN_MAX) };
}

static void draw_dial(lv_event_t *event)
{
    if (!timed) return;
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_draw_line_dsc_t style;
    lv_draw_line_dsc_init(&style);
    style.round_start = true;
    style.round_end = true;
    for (unsigned hour = 0; hour <= 24; hour++) {
        const bool major = hour % 6 == 0;
        style.color = lv_color_hex(major ? 0x598c84 : 0x31504c);
        style.width = major ? 3 : 2;
        const lv_point_t from = radial(hour * 60, major ? 148 : 154);
        const lv_point_t to = radial(hour * 60, 160);
        lv_draw_line(ctx, &style, &from, &to);
    }
    style.color = lv_color_hex(0xffb995);
    style.width = 4;
    for (unsigned i = 0; i < dial.count; i++) {
        if (dial.marks[i] == UINT16_MAX) continue;
        const lv_point_t from = radial(dial.marks[i], 151);
        const lv_point_t to = radial(dial.marks[i], 165);
        lv_draw_line(ctx, &style, &from, &to);
    }
    if (dial.minute >= 0) {
        style.color = lv_color_hex(0xb0f6e2);
        style.width = 4;
        const lv_point_t from = radial(dial.minute, 114), to = radial(dial.minute, 140);
        lv_draw_line(ctx, &style, &from, &to);
    }
}

static lv_area_t eye_bounds(const eye_pose_t *pose, int side)
{
    const int x = CENTER + side * pose->radius / 4 + pose->x;
    const int y = pose->y;
    return (lv_area_t){x - pose->width / 2, y - pose->height / 2,
                       x + (pose->width - 1) / 2, y + (pose->height - 1) / 2};
}

static void draw_face(lv_event_t *event)
{
    if (!eyes.radius) return;
    lv_draw_ctx_t *draw = lv_event_get_draw_ctx(event);
    lv_draw_rect_dsc_t style;
    lv_draw_rect_dsc_init(&style);
    style.radius = LV_RADIUS_CIRCLE;
    style.bg_color = lv_color_hex(0x07161f);
    style.bg_opa = LV_OPA_COVER;
    for (int side = -1; side <= 1; side += 2) {
        const lv_area_t bounds = eye_bounds(&eyes, side);
        lv_draw_rect(draw, &style, &bounds);
    }
}

void saycraft_standby_init(lv_obj_t *screen)
{
    face = lv_obj_create(screen);
    lv_obj_remove_style_all(face);
    lv_obj_set_size(face, 360, 360);
    lv_obj_clear_flag(face, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(face, draw_dial, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_add_event_cb(face, draw_face, LV_EVENT_DRAW_MAIN_END, NULL);
    time_label = lv_label_create(face);
    lv_obj_set_style_text_color(time_label, lv_color_hex(0xc5efe6), 0);
    lv_obj_set_style_text_font(time_label, &lv_font_montserrat_20, 0);
    lv_obj_add_flag(time_label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(face, LV_OBJ_FLAG_HIDDEN);
}

static void redraw_expression(int side, const eye_pose_t *old, const eye_pose_t *next)
{
    const lv_area_t previous = eye_bounds(old, side);
    const lv_area_t current = eye_bounds(next, side);
    lv_area_t dirty;
    _lv_area_join(&dirty, &previous, &current);
    lv_obj_invalidate_area(face, &dirty);
}

static void place_expression(int radius, int64_t now_us, bool animate)
{
    const saycraft_gaze_offset_t offset = animate || gaze.moving
        ? saycraft_gaze_step(&gaze, now_us / 1000, esp_random) : (saycraft_gaze_offset_t){0};
    const eye_pose_t next = {
        .radius = radius, .x = (int)(radius * offset.x),
        .y = CENTER + radius / 24 + (int)(radius * offset.y),
        .width = 1 + (int)(radius * 0.13f),
        .height = (int)(radius * 0.38f),
    };
    if (!memcmp(&eyes, &next, sizeof(next))) return;
    if (eyes.radius) {
        redraw_expression(-1, &eyes, &next);
        redraw_expression(1, &eyes, &next);
    } else {
        lv_obj_invalidate(face);
    }
    eyes = next;
}

void saycraft_standby_update(bool visible, bool with_dial, bool animate, const saycraft_reminder_clock_t *clock,
                             int radius, int64_t now_us)
{
    if (visible != shown) {
        shown = visible;
        if (visible) {
            saycraft_gaze_reset(&gaze, now_us / 1000, esp_random());
            next_pose_us = now_us;
            eyes.radius = 0;
            lv_obj_clear_flag(face, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(face, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (!visible) return;
    const bool redraw = timed != with_dial || (with_dial &&
        (dial.minute != clock->minute || dial.count != clock->count ||
         memcmp(dial.marks, clock->marks, sizeof(dial.marks))));
    timed = with_dial;
    if (redraw) {
        dial = *clock;
        if (timed) {
            if (dial.minute < 0) lv_label_set_text(time_label, "--:--");
            else lv_label_set_text_fmt(time_label, "%02d:%02d", dial.minute / 60, dial.minute % 60);
            lv_obj_align(time_label, LV_ALIGN_CENTER, 0, -88);
            lv_obj_clear_flag(time_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(time_label, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_invalidate(face);
    }
    if (((animate || gaze.moving) && now_us >= next_pose_us) || eyes.radius != radius) {
        if (now_us >= next_pose_us) {
            next_pose_us += FACE_POLLS_US;
            if (next_pose_us <= now_us) next_pose_us = now_us + FACE_POLLS_US;
        }
        place_expression(radius, now_us, animate);
    }
}
