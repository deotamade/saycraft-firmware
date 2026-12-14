/* SPDX-License-Identifier: Apache-2.0 */
#include "scene_physics.h"

#include <math.h>

typedef struct {
    _lv_draw_mask_common_dsc_t dsc;
    int cx, cy, normal_x, normal_y, tangent_x, tangent_y, offset;
    int16_t heights[JS_PHYSICS_WAVE_SEGMENTS + 1];
} wave_mask_t;

/* Pixel distances use 1/256 px. The tangent increments advance the sample index in 16.16. */
static lv_draw_mask_res_t wave_mask(lv_opa_t *coverage, lv_coord_t x, lv_coord_t y,
                                    lv_coord_t len, void *context)
{
    const wave_mask_t *wave = context;
    const int rx = x - wave->cx, ry = y - wave->cy;
    int distance = rx * wave->normal_x + ry * wave->normal_y - wave->offset;
    const int end = distance + wave->normal_x * (len - 1);
    const int margin = 22 * 256;
    if (distance >= margin && end >= margin) return LV_DRAW_MASK_RES_FULL_COVER;
    if (distance <= -margin && end <= -margin) return LV_DRAW_MASK_RES_TRANSP;
    int tangent = (JS_PHYSICS_WAVE_SEGMENTS << 15) + rx * wave->tangent_x + ry * wave->tangent_y;
    const int max_index = JS_PHYSICS_WAVE_SEGMENTS << 16;
    for (lv_coord_t i = 0; i < len; i++) {
        const int sample = LV_MAX(0, LV_MIN(tangent, max_index - 1));
        const unsigned index = (unsigned)sample >> 16;
        const int blend = (sample >> 8) & 255;
        const int h = wave->heights[index] +
            ((wave->heights[index + 1] - wave->heights[index]) * blend) / 256;
        const int alpha = distance - h + 128;
        if (alpha <= 0) coverage[i] = 0;
        else if (alpha < 255) coverage[i] = (lv_opa_t)(coverage[i] * alpha / 255);
        distance += wave->normal_x;
        tangent += wave->tangent_x;
    }
    return LV_DRAW_MASK_RES_CHANGED;
}

static void draw_liquid(lv_draw_ctx_t *draw, const lv_area_t *area, const js_physics_t *physics,
                        js_physics_vessel_t vessel, lv_color_t color)
{
    if (!physics->spec.fill) return;
    const float nx = sinf(physics->angle), ny = cosf(physics->angle);
    const float width = vessel.radius + fabsf(nx) * vessel.half_axis;
    const float offset = js_physics_liquid_level(physics, nx, ny);
    float heights[JS_PHYSICS_WAVE_SEGMENTS + 1];
    js_physics_wave(physics, width, heights);
    const int cx = (area->x1 + area->x2 + 1) / 2;
    const int cy = (area->y1 + area->y2 + 1) / 2;
    const float tangent_scale = (JS_PHYSICS_WAVE_SEGMENTS << 15) / width;
    wave_mask_t wave = {
        .dsc = {wave_mask, LV_DRAW_MASK_TYPE_LINE},
        .cx = cx, .cy = cy, .offset = lroundf(offset * 256),
        .normal_x = lroundf(nx * 256), .normal_y = lroundf(ny * 256),
        .tangent_x = lroundf(ny * tangent_scale), .tangent_y = lroundf(-nx * tangent_scale),
    };
    for (unsigned i = 0; i <= JS_PHYSICS_WAVE_SEGMENTS; i++)
        wave.heights[i] = lroundf(heights[i] * 256);
    const int16_t mask = physics->spec.fill < 1000 ? lv_draw_mask_add(&wave, NULL) : -1;
    if (physics->spec.fill == 1000 || mask >= 0) {
        lv_draw_rect_dsc_t liquid;
        lv_draw_rect_dsc_init(&liquid);
        liquid.bg_grad.dir = LV_GRAD_DIR_VER;
        liquid.bg_grad.stops[0].color = lv_color_mix(lv_color_white(), color, 95);
        liquid.bg_grad.stops[1].color = lv_color_mix(color, lv_color_hex(0x081d38), 147);
        lv_draw_rect(draw, &liquid, area);
    }
    if (mask < 0) return;
    lv_draw_mask_remove_id(mask);

    lv_draw_line_dsc_t rim;
    lv_draw_line_dsc_init(&rim);
    rim.color = lv_color_mix(lv_color_white(), color, 176);
    rim.width = 2;
    lv_point_t last = {0};
    for (unsigned i = 0; i <= JS_PHYSICS_WAVE_SEGMENTS; i++) {
        const float x = (2.0f * i / JS_PHYSICS_WAVE_SEGMENTS - 1) * width;
        const float y = offset + heights[i];
        const lv_point_t p = {lroundf(cx + ny * x + nx * y), lroundf(cy - nx * x + ny * y)};
        if (i) lv_draw_line(draw, &rim, &last, &p);
        last = p;
    }
}

static void draw_marbles(lv_draw_ctx_t *draw, const lv_area_t *area,
                          const js_physics_t *physics, lv_color_t color)
{
    static const uint32_t tints[] = {0x8de4ff, 0x21bcac, 0xf5dc80, 0xa9a7ff};
    const int cx = (area->x1 + area->x2 + 1) / 2;
    const int cy = (area->y1 + area->y2 + 1) / 2;
    const int r = physics->spec.radius;
    for (unsigned i = 0; i < physics->spec.count; i++) {
        const js_marble_t *ball = &physics->marbles[i];
        const int x = cx + lroundf(ball->x), y = cy + lroundf(ball->y);
        const lv_color_t tint = lv_color_mix(lv_color_hex(tints[i % 4]), color, 143);
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.radius = LV_RADIUS_CIRCLE;
        d.bg_color = lv_color_hex(0x02101a);
        d.bg_opa = LV_OPA_50;
        const lv_area_t shadow = {x - r + 2, y - r + 4, x + r + 2, y + r + 4};
        lv_draw_rect(draw, &d, &shadow);
        d.bg_opa = LV_OPA_COVER;
        d.bg_grad.dir = LV_GRAD_DIR_VER;
        d.bg_grad.stops[0].color = lv_color_mix(lv_color_white(), tint, 164);
        d.bg_grad.stops[1].color = lv_color_mix(tint, lv_color_hex(0x071830), 135);
        d.border_width = 1;
        d.border_color = tint;
        d.border_opa = LV_OPA_70;
        const lv_area_t orb = {x - r, y - r, x + r, y + r};
        lv_draw_rect(draw, &d, &orb);
        d.bg_grad.dir = LV_GRAD_DIR_NONE;
        d.bg_color = lv_color_white();
        d.bg_opa = LV_OPA_80;
        d.border_width = 0;
        const lv_area_t shine = {x - r / 2 - 2, y - r / 2 - 1, x - r / 7, y - r / 5};
        lv_draw_rect(draw, &d, &shine);
    }
}

static void draw_scene(lv_event_t *event)
{
    const scene_physics_t *scene = lv_event_get_user_data(event);
    lv_draw_ctx_t *draw = lv_event_get_draw_ctx(event);
    const js_physics_t *physics = &scene->model;
    const js_physics_vessel_t vessel = js_physics_vessel(physics->spec.vessel);
    lv_area_t object;
    lv_obj_get_coords(scene->object, &object);
    const int cx = object.x1 + 180, cy = object.y1 + vessel.screen_y;
    const int height = vessel.radius + vessel.half_axis;
    const lv_area_t area = {cx - vessel.radius, cy - height, cx + vessel.radius - 1, cy + height - 1};
    const lv_color_t color = lv_color_hex(physics->spec.rgb);
    lv_draw_rect_dsc_t shell;
    lv_draw_rect_dsc_init(&shell);
    shell.radius = vessel.radius;
    shell.bg_color = lv_color_mix(color, lv_color_hex(0x06111d), 28);
    shell.border_width = 2;
    shell.border_opa = LV_OPA_COVER;
    shell.border_color = lv_color_mix(color, lv_color_hex(0x7cbdd4), 76);
    const bool bottle = physics->spec.vessel == JS_VESSEL_BOTTLE;
    if (bottle) {
        lv_draw_rect_dsc_t neck = shell;
        neck.radius = 9;
        const lv_area_t opening = {cx - 32, object.y1 + 23, cx + 32, area.y1 + 38};
        lv_draw_rect(draw, &neck, &opening);
        neck.bg_color = lv_color_mix(shell.border_color, shell.bg_color, 105);
        const lv_area_t stopper = {cx - 38, object.y1 + 19, cx + 38, object.y1 + 33};
        lv_draw_rect(draw, &neck, &stopper);
        lv_draw_rect(draw, &shell, &area);
    }

    lv_draw_mask_radius_param_t inside;
    lv_draw_mask_radius_init(&inside, &area, shell.radius, false);
    const int16_t mask = lv_draw_mask_add(&inside, NULL);
    if (mask < 0) {
        lv_draw_mask_free_param(&inside);
        return;
    }
    if (physics->spec.kind == JS_PHYSICS_LIQUID) draw_liquid(draw, &area, physics, vessel, color);
    else draw_marbles(draw, &area, physics, color);
    lv_draw_mask_remove_id(mask);
    if (bottle) {
        shell.bg_opa = LV_OPA_TRANSP;
        shell.border_opa = LV_OPA_70;
        lv_draw_rect(draw, &shell, &area);
    }
}

bool scene_physics_init(scene_physics_t *scene, lv_obj_t *parent)
{
    scene->object = lv_obj_create(parent);
    if (!scene->object) return false;
    lv_obj_remove_style_all(scene->object);
    lv_obj_set_size(scene->object, 360, 360);
    lv_obj_set_pos(scene->object, 0, 0);
    lv_obj_clear_flag(scene->object, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(scene->object, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(scene->object, draw_scene, LV_EVENT_DRAW_MAIN, scene);
    return true;
}

static lv_area_t moving_bounds(scene_physics_t *scene)
{
    const js_physics_t *physics = &scene->model;
    const js_physics_vessel_t vessel = js_physics_vessel(physics->spec.vessel);
    lv_area_t area;
    lv_obj_get_coords(scene->object, &area);
    const int cx = area.x1 + 180, cy = area.y1 + vessel.screen_y;
    if (physics->spec.kind == JS_PHYSICS_MARBLES) {
        const int r = physics->spec.radius + 5;
        float x1 = physics->marbles[0].x, x2 = x1, y1 = physics->marbles[0].y, y2 = y1;
        for (unsigned i = 1; i < physics->spec.count; i++) {
            const js_marble_t *ball = &physics->marbles[i];
            x1 = fminf(x1, ball->x);
            x2 = fmaxf(x2, ball->x);
            y1 = fminf(y1, ball->y);
            y2 = fmaxf(y2, ball->y);
        }
        return (lv_area_t){cx + floorf(x1) - r, cy + floorf(y1) - r,
                           cx + ceilf(x2) + r, cy + ceilf(y2) + r};
    }
    const float nx = sinf(physics->angle), ny = cosf(physics->angle);
    const float width = vessel.radius + fabsf(nx) * vessel.half_axis;
    const float offset = js_physics_liquid_level(physics, nx, ny);
    const float amplitude = fminf(fabsf(physics->ripple[0]), 11) +
        fminf(fabsf(physics->ripple[1]), 7) + 4;
    const float x = cx + nx * offset, y = cy + ny * offset;
    const float dx = fabsf(ny) * width + fabsf(nx) * amplitude;
    const float dy = fabsf(nx) * width + fabsf(ny) * amplitude;
    return (lv_area_t){floorf(x - dx), floorf(y - dy), ceilf(x + dx), ceilf(y + dy)};
}

void scene_physics_update(scene_physics_t *scene, const js_physics_spec_t *spec,
                          uint32_t elapsed, const js_motion_t *motion)
{
    const js_physics_spec_t previous = scene->model.spec;
    const bool needs_redraw = js_physics_update(&scene->model, spec, elapsed, motion);
    if (spec->kind == JS_PHYSICS_NONE) {
        if (previous.kind != JS_PHYSICS_NONE) lv_obj_add_flag(scene->object, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    const bool full = previous.kind != spec->kind || previous.vessel != spec->vessel ||
        previous.rgb != spec->rgb || previous.fill != spec->fill || previous.count != spec->count ||
        previous.radius != spec->radius;
    if (previous.kind == JS_PHYSICS_NONE) lv_obj_clear_flag(scene->object, LV_OBJ_FLAG_HIDDEN);
    if (!full && spec->kind == JS_PHYSICS_LIQUID && (spec->fill == 0 || spec->fill == 1000)) return;
    const uint32_t gap = elapsed - scene->painted_ms;
    if (!full && (!needs_redraw || gap < 33)) return;
    const lv_area_t bounds = moving_bounds(scene);
    if (full) lv_obj_invalidate(scene->object);
    else {
        lv_area_t damage;
        _lv_area_join(&damage, &scene->painted_bounds, &bounds);
        lv_obj_invalidate_area(scene->object, &damage);
    }
    scene->painted_bounds = bounds;
    scene->painted_ms = !full && gap < 66 ? scene->painted_ms + 33 : elapsed;
}
