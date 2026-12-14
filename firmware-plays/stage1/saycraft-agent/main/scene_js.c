/* SPDX-License-Identifier: Apache-2.0 */
#include "scene.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ink_type.h"
#include "js_runtime.h"
#include "js_view.h"
#include "scene_physics.h"
#include "scene_canvas.h"
#include "scene_mesh.h"
#ifdef SAYCRAFT_VOICE_BENCH
#include "esp_rom_sys.h"
#endif
#include "sdgoods_app_shell.h"
#include "sdgoods_power.h"
#include "sugarat_imu.h"

LV_FONT_DECLARE(saycraft_caption_font);

typedef struct {
    uint32_t bg, surface, fg, muted, accent, on, line;
    int radius;
} palette_t;

static const palette_t palettes[] = {
    [JS_MINT]  = {0x102023, 0x1b3032, 0xf0f8ed, 0xa2bdb6, 0xb9f77a, 0x172515, 0x45625d, 20},
    [JS_PAPER] = {0xf3e9d8, 0xfff8ed, 0x302019, 0x715748, 0xa63e25, 0xfff6eb, 0xc6a990, 15},
    [JS_PIXEL] = {0x1b142b, 0x2b2041, 0xfaf1ff, 0xccb7e0, 0xedbe55, 0x241937, 0x6a5586, 4},
    [JS_EMBER] = {0x191414, 0x392b28, 0xfff2de, 0xdab9a7, 0xff805c, 0x231511, 0x624743, 20},
};

typedef struct {
    lv_obj_t *box, *label, *check;
} widget_t;

typedef struct {
    saycraft_js_guest_t *guest;
    lv_obj_t *root, *ring;
    lv_obj_t *labels[JS_VIEW_LABELS];
    widget_t widgets[JS_VIEW_ITEMS];
    js_box_t boxes[JS_VIEW_ITEMS];
    js_view_t painted, next;
    scene_canvas_t canvas;
    scene_physics_t physics;
    scene_mesh_t mesh;
    int64_t next_3d_us;
#ifdef SAYCRAFT_VOICE_BENCH
    int64_t swipe_us, last_present_us;
    js_touch_result_t swipe_kind;
    uint32_t gap_hist[101], frames_3d, drops_3d, small_3d, gap_total_us, max_gap_us;
    uint32_t script_us, raster_us, panel_us;
#endif
    bool motion_attempted;
    uint32_t motion_samples;
    int64_t motion_sample_us;
    js_effect_t effect;
    bool bottle_allowed;
    js_sound_t pending_sound;
    bool sound_queued, queued_region;
    bool played_any;
    uint32_t played_seq;
    char queued_action[JS_VIEW_ACTION];
    int pressed;
    char pressed_action[JS_VIEW_ACTION];
    js_touch_t touch;
    js_touch_result_t queued_swipe;
    lv_point_t input_end;
} app_t;

static app_t *active;
static const char *recorder = "idle";
static float mic_dbfs;
static bool mic_valid;
static uint32_t duration;

static void fill(lv_obj_t *obj, uint32_t color)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *obj = lv_obj_create(parent);
    if (obj) {
        lv_obj_remove_style_all(obj);
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    }
    return obj;
}

static void visible(lv_obj_t *obj, bool show)
{
    if (show) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static bool same_view(const js_view_t *a, const js_view_t *b)
{
    if (a->count != b->count || a->theme != b->theme || a->ring != b->ring || a->motion != b->motion ||
        a->mic_level != b->mic_level || a->rain != b->rain)
        return false;
    for (int i = 0; i < a->count; i++) {
        const js_item_t *x = &a->items[i], *y = &b->items[i];
        if (x->kind != y->kind || x->marked != y->marked ||
            strcmp(x->text, y->text) || strcmp(x->action, y->action)) return false;
    }
    return true;
}

static const lv_font_t *item_font(const js_item_t *item, int width, int height)
{
    if (item->caption_font) return &saycraft_caption_font;
    const bool digits = strspn(item->text, "0123456789:") == strlen(item->text);
    const lv_font_t *font = &lv_font_montserrat_20;
    if (item->kind == JS_METRIC) {
        font = digits && height >= 70 &&
            lv_txt_get_width(item->text, strlen(item->text), &ink_clock_79, 0, LV_TEXT_FLAG_NONE) <= width
            ? &ink_clock_79 : &lv_font_montserrat_32;
    }
    if (lv_txt_get_width(item->text, strlen(item->text), font, 0, LV_TEXT_FLAG_NONE) > width)
        font = &lv_font_montserrat_14;
    return font;
}

static bool paint_labels(app_t *app, const js_view_t *view)
{
    for (unsigned i = 0; i < view->label_count; i++) {
        const js_label_t *label = &view->labels[i];
        const js_label_t *previous = &app->painted.labels[i];
        lv_obj_t *obj = app->labels[i];
        if (!obj) {
            obj = app->labels[i] = lv_label_create(app->root);
            if (!obj) return false;
            lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
        }
        const bool added = i >= app->painted.label_count;
        if (added || strcmp(previous->text, label->text)) lv_label_set_text(obj, label->text);
        if (added || previous->size != label->size)
            lv_obj_set_style_text_font(obj, label->size == 32 ? &lv_font_montserrat_32 : &saycraft_caption_font, 0);
        if (added || previous->color != label->color) lv_obj_set_style_text_color(obj, lv_color_hex(label->color), 0);
        if (added || previous->opacity != label->opacity) lv_obj_set_style_text_opa(obj, label->opacity, 0);
        if (added || previous->x != label->x || previous->y != label->y)
            lv_obj_align(obj, LV_ALIGN_CENTER, label->x - 180, label->y - 180);
        if (added) visible(obj, true);
        app->painted.labels[i] = *label;
    }
    for (unsigned i = view->label_count; i < app->painted.label_count; i++) visible(app->labels[i], false);
    app->painted.label_count = view->label_count;
    return true;
}

static void paint(app_t *app, const js_view_t *view)
{
    if (same_view(&app->painted, view)) return;
    const palette_t *colors = &palettes[view->theme];
    fill(app->root, colors->bg);
    visible(app->ring, view->ring >= 0);
    if (view->ring >= 0) {
        lv_obj_set_style_arc_color(app->ring, lv_color_hex(colors->line), LV_PART_MAIN);
        lv_obj_set_style_arc_color(app->ring, lv_color_hex(colors->accent), LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(app->ring, view->ring ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_INDICATOR);
        lv_arc_set_value(app->ring, view->ring);
    }
    js_view_layout(view, app->boxes);
    for (int i = 0; i < JS_VIEW_ITEMS; i++) {
        const widget_t *widget = &app->widgets[i];
        visible(widget->box, i < view->count);
        if (i >= view->count) continue;
        const js_item_t *item = &view->items[i];
        const js_box_t *pos = &app->boxes[i];
        const bool row = item->kind == JS_ROW;
        const bool button = item->kind == JS_BUTTON;
        const bool primary = button && !item->marked;
        lv_obj_set_pos(widget->box, pos->x, pos->y);
        lv_obj_set_size(widget->box, pos->w, pos->h);
        lv_obj_set_style_radius(widget->box, colors->radius, 0);
        if (row || button) fill(widget->box, primary ? colors->accent : colors->surface);
        else lv_obj_set_style_bg_opa(widget->box, LV_OPA_TRANSP, 0);

        const int width = pos->w - (row ? 54 : button ? 18 : 0);
        lv_obj_set_width(widget->label, width);
        lv_obj_set_style_text_font(widget->label, item_font(item, width, pos->h), 0);
        lv_obj_set_style_text_align(widget->label, row ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_CENTER, 0);
        const uint32_t ink = primary ? colors->on : item->kind == JS_TITLE ? colors->accent :
            item->kind == JS_TEXT ? colors->muted : colors->fg;
        lv_obj_set_style_text_color(widget->label, lv_color_hex(ink), 0);
        if (strcmp(lv_label_get_text(widget->label), item->text)) lv_label_set_text(widget->label, item->text);
        lv_obj_align(widget->label, row ? LV_ALIGN_LEFT_MID : LV_ALIGN_CENTER, row ? 40 : 0, 0);

        visible(widget->check, row);
        if (row) {
            fill(widget->check, item->marked ? colors->accent : colors->surface);
            lv_obj_set_style_border_color(widget->check, lv_color_hex(item->marked ? colors->accent : colors->line), 0);
        }
    }
    app->painted = *view;
}

static void dispose(app_t *app)
{
    if (!app) return;
    if (app->root) lv_obj_del(app->root);
    scene_mesh_free(&app->mesh);
    saycraft_js_guest_close(app->guest);
    free(app);
}

static const char *hit_action(const app_t *app, int index)
{
    return index == JS_VIEW_ITEMS ? app->painted.tap_region.action : app->painted.items[index].action;
}

static void touch_input(app_t *app, js_touch_step_t step, lv_point_t point)
{
    const js_touch_result_t result = js_touch_update(&app->touch, step, point.x, point.y);
    if (step == JS_TOUCH_BEGIN) {
        app->pressed = js_view_hit(&app->painted, app->boxes, point.x, point.y);
        if (app->pressed >= 0) strcpy(app->pressed_action, hit_action(app, app->pressed));
        return;
    }
    if (step == JS_TOUCH_MOVE) return;

    const int pressed = app->pressed;
    app->pressed = -1;
    if (result == JS_TOUCH_NONE || app->queued_action[0] || app->queued_swipe != JS_TOUCH_NONE) return;
    if (result == JS_TOUCH_TAP) {
        const int index = js_view_hit(&app->painted, app->boxes, point.x, point.y);
        if (index >= 0 && index == pressed && !strcmp(app->pressed_action, hit_action(app, index))) {
            strcpy(app->queued_action, hit_action(app, index));
            app->queued_region = index == JS_VIEW_ITEMS;
            app->input_end = point;
        }
    } else if (js_view_has_gesture(app->guest)) {
        const bool vertical = result == JS_SWIPE_UP || result == JS_SWIPE_DOWN;
        if (vertical && (!app->mesh.image || app->touch.y <= 50 || app->touch.y >= 310)) return;
        app->queued_swipe = result;
        app->input_end = point;
#ifdef SAYCRAFT_VOICE_BENCH
        app->swipe_us = esp_timer_get_time();
        app->swipe_kind = result;
#endif
    }
}

static void touch(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
        code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    app_t *app = lv_event_get_user_data(event);
    lv_indev_t *input = lv_indev_get_act();
    if (code == LV_EVENT_PRESS_LOST || !input || lv_indev_get_scroll_obj(input)) {
        touch_input(app, JS_TOUCH_CANCEL, (lv_point_t){0});
        return;
    }
    lv_area_t area;
    lv_obj_get_coords(app->root, &area);
    lv_point_t point;
    lv_indev_get_point(input, &point);
    point.x -= area.x1;
    point.y -= area.y1;
    const js_touch_step_t step = code == LV_EVENT_PRESSED ? JS_TOUCH_BEGIN :
        code == LV_EVENT_PRESSING ? JS_TOUCH_MOVE : JS_TOUCH_END;
    touch_input(app, step, point);
}

static bool make_widgets(app_t *app, lv_obj_t *parent)
{
    app->root = plain(parent);
    if (!app->root) return false;
    lv_obj_add_flag(app->root, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(app->root, 360, 360);
    lv_obj_set_pos(app->root, 0, 0);
    if (!scene_physics_init(&app->physics, app->root)) return false;
    if (js_view_geometry(app->guest) && !scene_mesh_init(&app->mesh, app->root)) return false;
    if (!scene_canvas_init(&app->canvas, app->root)) return false;
    app->ring = lv_arc_create(app->root);
    if (!app->ring) return false;
    lv_obj_remove_style_all(app->ring);
    lv_obj_clear_flag(app->ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(app->ring, 348, 348);
    lv_obj_center(app->ring);
    lv_arc_set_rotation(app->ring, 270);
    lv_arc_set_bg_angles(app->ring, 0, 360);
    lv_arc_set_range(app->ring, 0, 1000);
    lv_obj_set_style_arc_width(app->ring, 7, LV_PART_MAIN);
    lv_obj_set_style_arc_width(app->ring, 7, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(app->ring, true, LV_PART_INDICATOR);
    for (int i = 0; i < JS_VIEW_ITEMS; i++) {
        widget_t *widget = &app->widgets[i];
        widget->box = plain(app->root);
        if (!widget->box) return false;
        widget->label = lv_label_create(widget->box);
        widget->check = plain(widget->box);
        if (!widget->label || !widget->check) return false;
        lv_label_set_long_mode(widget->label, LV_LABEL_LONG_DOT);
        lv_obj_set_size(widget->check, 16, 16);
        lv_obj_align(widget->check, LV_ALIGN_LEFT_MID, 14, 0);
        lv_obj_set_style_radius(widget->check, 4, 0);
        lv_obj_set_style_border_width(widget->check, 2, 0);
        lv_obj_set_style_border_opa(widget->check, LV_OPA_COVER, 0);
    }
    lv_obj_add_event_cb(app->root, touch, LV_EVENT_ALL, app);
    return true;
}

bool scene_start_for_request(lv_obj_t *view, const char *source, bool bottle_allowed,
                             bool flight_first_tap, const char **failure)
{
    const char *diagnostic;
    if (!failure) failure = &diagnostic;
    *failure = NULL;
    const size_t prefix = sizeof(SAYCRAFT_JS_SOURCE_PREFIX) - 1;
    if (strncmp(source, SAYCRAFT_JS_SOURCE_PREFIX, prefix)) {
        *failure = "expected a QuickJS scene";
        return false;
    }
    /* A different material is a new app, so the previous container does not carry over. */
    const js_physics_kind_t previous_kind = active ? active->physics.model.spec.kind : JS_PHYSICS_NONE;
    app_t *candidate = heap_caps_calloc(1, sizeof(*candidate), MALLOC_CAP_SPIRAM);
    if (!candidate) {
        *failure = "scene allocation failed";
        return false;
    }
    candidate->pressed = -1;
    candidate->bottle_allowed = bottle_allowed;
    candidate->painted.count = -1;
    js_view_t *first = &candidate->next;
    candidate->guest = flight_first_tap
        ? js_view_open_flight(source + prefix, first, failure)
        : js_view_open_checked(source + prefix, first, failure);
    if (!candidate->guest) {
        dispose(candidate);
        return false;
    }
    if (!make_widgets(candidate, view)) {
        *failure = "scene widget allocation failed";
        ESP_LOGW("saycraft", "QuickJS app rejected before first paint");
        dispose(candidate);
        return false;
    }
    if (!candidate->bottle_allowed ||
        (previous_kind != JS_PHYSICS_NONE && first->physics.kind != previous_kind))
        first->physics.vessel = JS_VESSEL_SCREEN;
    candidate->bottle_allowed = first->physics.vessel == JS_VESSEL_BOTTLE;
    if (first->pose.visible && !scene_mesh_paint(&candidate->mesh, js_view_geometry(candidate->guest), &first->pose)) {
        *failure = "initial 3D frame exceeded the raster budget; reduce on-screen geometry and coverage";
        ESP_LOGW("saycraft", "%s", *failure);
        dispose(candidate);
        return false;
    }
    if (!paint_labels(candidate, first)) {
        *failure = "scene label allocation failed";
        ESP_LOGW("saycraft", "%s", *failure);
        dispose(candidate);
        return false;
    }
    paint(candidate, first);
    scene_canvas_update(&candidate->canvas, first, 0, NULL);
    scene_physics_update(&candidate->physics, &first->physics, 0, NULL);
    scene_stop();
    active = candidate;
    visible(active->root, true);
    return true;
}

bool scene_start(lv_obj_t *view, const char *source)
{
    return scene_start_for_request(view, source, false, false, NULL);
}

static bool uses_motion(const app_t *app)
{
    return app->painted.motion || app->canvas.maze.rows || app->physics.model.spec.kind != JS_PHYSICS_NONE;
}

bool scene_wants_motion(void)
{
    return active && uses_motion(active);
}

static const js_motion_t *scene_motion(app_t *app, js_motion_t *out)
{
    if (sdgoods_app_shell_menu_is_open() || sdgoods_power_is_suspended() || !uses_motion(app)) {
        scene_pause_motion();
        return NULL;
    }
    if (!app->motion_attempted) {
        app->motion_attempted = true;
        sugarat_imu_config_t config = sugarat_imu_default_config();
        config.sample_hz = 50;
        config.step_detection = false;
        const esp_err_t error = sugarat_imu_start(&config);
        if (error != ESP_OK)
            ESP_LOGW("saycraft", "QuickJS motion unavailable: %s", esp_err_to_name(error));
    }

    sugarat_imu_state_t state;
    sugarat_imu_get_state(&state);
    const int64_t now = esp_timer_get_time();
#if defined(SAYCRAFT_VOICE_BENCH)
    if (state.sensor_ok && state.samples && app->motion_samples == 0)
        ESP_LOGI("saycraft", "QuickJS motion sampled: gravity=%+.2f,%+.2f,%+.2f",
                 -state.accel_g.x, state.accel_g.y, state.accel_g.z);
#endif
    if (state.samples != app->motion_samples) {
        app->motion_samples = state.samples;
        app->motion_sample_us = now;
    }
    if (!state.running || !state.sensor_ok || !app->motion_sample_us ||
        now - app->motion_sample_us > 300000) return NULL;

    *out = (js_motion_t){
        .gravity_x = -state.accel_g.x, .gravity_y = state.accel_g.y, .gravity_z = state.accel_g.z,
        .gyro_x = state.gyro_dps.x, .gyro_y = -state.gyro_dps.y, .gyro_z = -state.gyro_dps.z,
    };
    return out;
}

void scene_pause_motion(void)
{
    if (!active || !active->motion_attempted) return;
    sugarat_imu_stop();
    active->motion_attempted = false;
    active->motion_samples = 0;
    active->motion_sample_us = 0;
}

static void queue_sound(app_t *app, js_sound_t sound)
{
    app->pending_sound = sound;
    app->sound_queued = true;
}

bool scene_has_3d(void)
{
    return active && active->mesh.image;
}

#ifdef SAYCRAFT_VOICE_BENCH
static void measure_3d(app_t *app, int64_t start, int64_t parsed, int64_t rasterized, unsigned side)
{
    lv_disp_draw_buf_t *buf = lv_disp_get_draw_buf(lv_disp_get_default());
    const int64_t timeout = esp_timer_get_time() + 5000;
    while (buf->flushing && esp_timer_get_time() < timeout) esp_rom_delay_us(25);
    const int64_t now = esp_timer_get_time();
    if (buf->flushing) {
        app->drops_3d++;
        return;
    }
    if (app->swipe_us && !app->queued_swipe) {
        ESP_LOGI("saycraft3d", "swipe_kind=%d swipe_to_frame_us=%lld", app->swipe_kind, now - app->swipe_us);
        app->swipe_us = 0;
    }
    if (app->last_present_us) {
        const unsigned gap = now - app->last_present_us;
        const unsigned bucket = (gap + 999) / 1000;
        app->gap_hist[LV_MIN(bucket,100)]++;
        app->gap_total_us += gap;
        app->max_gap_us = LV_MAX(app->max_gap_us,gap);
        app->frames_3d++;
        app->script_us += parsed - start;
        app->raster_us += rasterized - parsed;
        app->panel_us += now - rasterized;
        if (side < JS_3D_SIDE) app->small_3d++;
    }
    app->last_present_us = now;
    if (app->frames_3d < 48) return;
    unsigned p95 = 0, samples = 0;
    for (; p95 < 100; p95++) {
        samples += app->gap_hist[p95];
        if (samples * 100 >= app->frames_3d * 95) break;
    }
    const unsigned n = app->frames_3d;
    ESP_LOGI("saycraft3d", "frames=%u fps100=%u p95_gap_ms=%u max_gap_us=%u js_us=%u raster_us=%u panel_us=%u low_res=%u drops=%u",
             n, (unsigned)(100000000ULL * n / app->gap_total_us), p95, (unsigned)app->max_gap_us,
             (unsigned)(app->script_us/n), (unsigned)(app->raster_us/n), (unsigned)(app->panel_us/n),
             (unsigned)app->small_3d, (unsigned)app->drops_3d);
    memset(app->gap_hist,0,sizeof(app->gap_hist));
    app->frames_3d = app->gap_total_us = app->max_gap_us = 0;
    app->script_us = app->raster_us = app->panel_us = app->small_3d = app->drops_3d = 0;
}
#endif

bool scene_tick(uint32_t elapsed_ms)
{
    if (!active) return true;
    const bool mesh = scene_has_3d();
    const int64_t start = mesh ? esp_timer_get_time() : 0;
    if (mesh) {
        enum { FRAME_US = 1000000 / 24 };
        if (sdgoods_app_shell_menu_is_open() || sdgoods_power_is_suspended()) return true;
        if (start < active->next_3d_us) return true;
        if (start - active->next_3d_us >= FRAME_US) active->next_3d_us = start;
        active->next_3d_us += FRAME_US;
    }
    js_effect_t effect = JS_EFFECT_NONE;
    const bool acted = active->queued_action[0] && active->effect == JS_EFFECT_NONE;
    if (acted) {
        js_view_action(active->guest, elapsed_ms, active->queued_action,
                       active->input_end.x, active->input_end.y, &effect);
        active->queued_action[0] = '\0';
    } else if (active->queued_swipe != JS_TOUCH_NONE && active->effect == JS_EFFECT_NONE) {
        if (!sdgoods_app_shell_menu_is_open() && !sdgoods_power_is_suspended())
            js_view_gesture(active->guest, elapsed_ms, active->queued_swipe,
                            active->input_end.x, active->input_end.y, &effect);
        active->queued_swipe = JS_TOUCH_NONE;
    }
    js_view_t *view = &active->next;
    js_motion_t sample;
    const js_motion_t *motion = scene_motion(active, &sample);
    if (!js_view_read(active->guest, elapsed_ms, recorder, duration, active->painted.motion ? motion : NULL,
                      active->painted.mic_level && mic_valid ? &mic_dbfs : NULL,
                      active->canvas.ball.won, view)) {
        ESP_LOGW("saycraft", "QuickJS app stopped after an invalid view or input");
        scene_stop();
        return false;
    }
#ifdef SAYCRAFT_VOICE_BENCH
    if (view->mic_level && mic_valid) {
        static int64_t next_report_us;
        const int64_t now = esp_timer_get_time();
        if (now >= next_report_us) {
            next_report_us = now + 200000;
            for (int i = 0; i < view->count; i++) {
                if (view->items[i].kind != JS_METRIC) continue;
                ESP_LOGI("saycraft", "meter: sample=%.1f dBFS display=%s", mic_dbfs, view->items[i].text);
                break;
            }
        }
    }
    const int64_t parsed = mesh ? esp_timer_get_time() : 0;
#endif
    const unsigned mesh_side = mesh ? scene_mesh_paint(&active->mesh, js_view_geometry(active->guest), &view->pose) : 0;
#ifdef SAYCRAFT_VOICE_BENCH
    const int64_t rasterized = mesh ? esp_timer_get_time() : 0;
    if (view->pose.visible && !mesh_side) active->drops_3d++;
#endif
    if (!active->bottle_allowed) view->physics.vessel = JS_VESSEL_SCREEN;
    if (!paint_labels(active, view)) {
        ESP_LOGW("saycraft", "QuickJS app stopped after label allocation failed");
        scene_stop();
        return false;
    }
    active->painted.tap_region = view->tap_region;
    paint(active, view);
    scene_canvas_update(&active->canvas, view, elapsed_ms, motion);
    scene_physics_update(&active->physics, &view->physics, elapsed_ms, motion);
    if (mesh_side) {
        lv_refr_now(NULL);
#ifdef SAYCRAFT_VOICE_BENCH
        measure_3d(active, start, parsed, rasterized, mesh_side);
#endif
    }
    if (effect != JS_EFFECT_NONE) active->effect = effect;
    if (acted && effect != JS_REC_RECORD && effect != JS_REC_STOP && effect != JS_REC_PLAY)
        queue_sound(active, (js_sound_t){.kind = active->queued_region ? JS_SOUND_KNOCK : JS_SOUND_TICK});
    if (view->sound.kind != JS_SOUND_NONE &&
        (!active->played_any || view->sound.seq != active->played_seq)) {
        active->played_any = true;
        active->played_seq = view->sound.seq;
        queue_sound(active, view->sound);
    }
    return true;
}

void scene_stop(void)
{
    scene_pause_motion();
    dispose(active);
    active = NULL;
    recorder = "idle";
    duration = 0;
    mic_valid = false;
}

bool scene_take_sound(js_sound_t *sound)
{
    if (!active || !active->sound_queued) return false;
    active->sound_queued = false;
    *sound = active->pending_sound;
    return true;
}

scene_recorder_action_t scene_take_recorder_action(void)
{
    if (!active) return SCENE_REC_NONE;
    scene_recorder_action_t action;
    switch (active->effect) {
        case JS_REC_RECORD: action = SCENE_REC_RECORD; break;
        case JS_REC_STOP: action = SCENE_REC_STOP; break;
        case JS_REC_PLAY: action = SCENE_REC_PLAY; break;
        default: return SCENE_REC_NONE;
    }
    active->effect = JS_EFFECT_NONE;
    return action;
}

saycraft_panel_t scene_take_panel(void)
{
    if (!active) return SAYCRAFT_PANEL_NONE;
    saycraft_panel_t panel;
    switch (active->effect) {
        case JS_PANEL_WIFI: panel = SAYCRAFT_PANEL_WIFI; break;
        case JS_PANEL_COVER: panel = SAYCRAFT_PANEL_COVER; break;
        default: return SAYCRAFT_PANEL_NONE;
    }
    active->effect = JS_EFFECT_NONE;
    return panel;
}

bool scene_wants_mic_level(void)
{
    return active && active->painted.mic_level;
}

bool scene_wants_rain(void)
{
    return active && active->painted.rain;
}

void scene_set_mic_level(const float *dbfs)
{
    mic_valid = dbfs != NULL;
    if (dbfs) mic_dbfs = *dbfs;
}

void scene_set_recorder_status(const char *state, uint32_t duration_ms)
{
    recorder = state;
    duration = duration_ms;
}

#ifdef SAYCRAFT_VOICE_BENCH
void scene_bench_tap(int x, int y)
{
    if (!active) return;
    const lv_point_t point = {x, y};
    touch_input(active, JS_TOUCH_BEGIN, point);
    touch_input(active, JS_TOUCH_END, point);
}

void scene_bench_touch(unsigned step, int x, int y)
{
    const js_touch_step_t steps[] = {JS_TOUCH_BEGIN, JS_TOUCH_MOVE, JS_TOUCH_END, JS_TOUCH_CANCEL};
    if (active && step < sizeof(steps) / sizeof(steps[0]))
        touch_input(active, steps[step], (lv_point_t){x, y});
}
#endif

bool scene_has_bottle(void)
{
    return active && active->physics.model.spec.kind != JS_PHYSICS_NONE &&
           active->physics.model.spec.vessel == JS_VESSEL_BOTTLE;
}
