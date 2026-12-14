/* SPDX-License-Identifier: Apache-2.0 */
#include "scene_draw.h"

#include <math.h>
#include <stdlib.h>

#define DEG (3.14159265f / 180.0f)

static lv_point_t radial(lv_point_t center, int radius, float degrees)
{
    float angle = degrees * DEG;
    return (lv_point_t){center.x + lroundf(sinf(angle) * radius),
                        center.y - lroundf(cosf(angle) * radius)};
}

static void stroke(lv_draw_ctx_t *ctx, lv_point_t a, lv_point_t b, int width, uint32_t rgb)
{
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = lv_color_hex(rgb);
    dsc.width = width;
    dsc.round_start = dsc.round_end = true;
    lv_draw_line(ctx, &dsc, &a, &b);
}

static void rect(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int radius, uint32_t rgb, int border)
{
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.radius = radius;
    dsc.bg_color = lv_color_hex(rgb);
    dsc.bg_opa = border ? LV_OPA_TRANSP : LV_OPA_COVER;
    dsc.border_color = dsc.bg_color;
    dsc.border_width = border;
    dsc.border_opa = LV_OPA_COVER;
    lv_area_t area = {x, y, x + w - 1, y + h - 1};
    lv_draw_rect(ctx, &dsc, &area);
}

static void disc(lv_draw_ctx_t *ctx, lv_point_t p, int radius, uint32_t rgb)
{
    rect(ctx, p.x - radius, p.y - radius, 2 * radius + 1, 2 * radius + 1, radius + 1, rgb, 0);
}

static void arc(lv_draw_ctx_t *ctx, lv_point_t center, int outer, int width, int start, int sweep,
                uint32_t rgb, bool round)
{
    if (!sweep) return;
    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.color = lv_color_hex(rgb);
    dsc.width = width;
    dsc.rounded = round;
    int offset = (start + 270) % 360;
    if (offset < 0) offset += 360;
    if (sweep == 360) {
        lv_draw_arc(ctx, &dsc, &center, outer, 0, 360);
    } else {
        lv_draw_arc(ctx, &dsc, &center, outer, offset, (offset + sweep) % 360);
    }
}

static void centered(lv_draw_ctx_t *ctx, lv_point_t p, const char *text, uint32_t rgb)
{
    lv_draw_label_dsc_t dsc;
    lv_draw_label_dsc_init(&dsc);
    dsc.color = lv_color_hex(rgb);
    dsc.font = &lv_font_montserrat_14;
    lv_point_t size;
    lv_txt_get_size(&size, text, dsc.font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    int x = p.x - size.x / 2, y = p.y - size.y / 2;
    lv_area_t area = {x, y, x + size.x, y + size.y};
    lv_draw_label(ctx, &dsc, &area, text, NULL);
}

static void spark(lv_draw_ctx_t *ctx, lv_point_t p, int r, uint32_t rgb)
{
    lv_draw_rect_dsc_t fill;
    lv_draw_rect_dsc_init(&fill);
    fill.bg_color = lv_color_hex(rgb);
    for (int i = 0; i < 4; ++i) {
        lv_point_t v[4] = {p, radial(p, r / 2, i * 90 - 35), radial(p, r, i * 90),
                          radial(p, r / 2, i * 90 + 35)};
        lv_draw_polygon(ctx, &fill, v, 4);
    }
}

static void icon(lv_draw_ctx_t *ctx, const scene_mark_t *m, lv_point_t p)
{
    int r = m->w / 2 - 1;
    int pen = LV_MAX(1, m->w / 14);
    uint32_t ink = m->color;
    switch (m->variant) {
        case SCENE_DRAW_SPARK:
            spark(ctx, p, r, ink);
            break;
        case SCENE_DRAW_SUN:
            disc(ctx, p, r / 2, ink);
            for (int i = 0; i < 8; ++i) stroke(ctx, radial(p, r * 3 / 4, i * 45), radial(p, r, i * 45), pen, ink);
            break;
        case SCENE_DRAW_CLOUD:
            disc(ctx, (lv_point_t){p.x - r / 2, p.y}, r / 2, ink);
            disc(ctx, (lv_point_t){p.x + r / 2, p.y}, r / 2, ink);
            disc(ctx, (lv_point_t){p.x, p.y - r / 3}, r * 2 / 3, ink);
            rect(ctx, p.x - r / 2, p.y, r, r / 2 + 1, 0, ink, 0);
            break;
        case SCENE_DRAW_LAMP:
            disc(ctx, (lv_point_t){p.x, p.y - r / 4}, r * 2 / 3, ink);
            stroke(ctx, (lv_point_t){p.x - r / 3, p.y + r / 2}, (lv_point_t){p.x + r / 3, p.y + r / 2}, pen, ink);
            stroke(ctx, (lv_point_t){p.x - r / 5, p.y + r * 3 / 4}, (lv_point_t){p.x + r / 5, p.y + r * 3 / 4}, pen, ink);
            break;
        case SCENE_DRAW_CHECK:
        case SCENE_DRAW_SQUARE:
            rect(ctx, p.x - r, p.y - r, 2 * r, 2 * r, pen * 2, ink, pen);
            if (m->variant == SCENE_DRAW_CHECK) {
                lv_point_t bend = {p.x - r / 5, p.y + r / 3};
                stroke(ctx, (lv_point_t){p.x - r / 2, p.y}, bend, pen, ink);
                stroke(ctx, bend, (lv_point_t){p.x + r / 2, p.y - r / 3}, pen, ink);
            }
            break;
        case SCENE_DRAW_MIC:
            rect(ctx, p.x - r / 3, p.y - r, LV_MAX(2, 2 * r / 3), r * 3 / 2, r / 3, ink, 0);
            arc(ctx, p, r * 2 / 3, pen, 90, 180, ink, true);
            stroke(ctx, (lv_point_t){p.x, p.y + r / 2}, (lv_point_t){p.x, p.y + r}, pen, ink);
            break;
        default:
            break;
    }
}

void scene_draw_mark(lv_event_t *event)
{
    const scene_mark_t *m = lv_event_get_user_data(event);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(event);
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target(event), &area);
    lv_point_t center = {area.x1 + m->w / 2, area.y1 + m->h / 2};

    switch (m->variant) {
        case SCENE_DRAW_LINE:
            for (int i = 1; i < m->count; ++i) {
                lv_point_t a = {m->points[i - 1].x - m->x + area.x1, m->points[i - 1].y - m->y + area.y1};
                lv_point_t b = {m->points[i].x - m->x + area.x1, m->points[i].y - m->y + area.y1};
                stroke(ctx, a, b, m->stroke, m->color);
            }
            break;
        case SCENE_DRAW_EDGE:
            arc(ctx, center, m->radius + (m->stroke + 1) / 2, m->stroke, m->angle, m->progress, m->color, true);
            break;
        case SCENE_DRAW_TICKS:
            for (int i = 0; i < 48; ++i) {
                float a = i * 7.5f;
                stroke(ctx, radial(center, m->radius - (i % 4 ? 5 : 10), a),
                       radial(center, m->radius - 2, a), 1, m->color);
            }
            break;
        case SCENE_DRAW_DOTS:
            for (int y = -80; y <= 80; y += 20) {
                for (int x = -120; x <= 120; x += 20)
                    if (x * x + y * y <= (m->radius - 3) * (m->radius - 3))
                        disc(ctx, (lv_point_t){center.x + x, center.y + y}, 1, m->color);
            }
            break;
        case SCENE_DRAW_WAVE: {
            static const uint8_t shape[] = {5, 9, 6, 18, 25, 10, 38, 15, 26, 52, 20, 32, 13, 35, 22, 11, 26, 13, 18, 9, 6};
            for (int i = 0; i < 21; ++i) {
                int x = area.x1 + 4 + i * (m->w - 8) / 20;
                int envelope = m->progress ? 22 + abs((i * 9 + m->progress * 4) % 60 - 30) : 15;
                int h = LV_MAX(2, shape[i] * envelope / 50);
                rect(ctx, x - 2, center.y - h / 2, 4, h, 2, m->color, 0);
            }
            break;
        }
        case SCENE_DRAW_WHEEL: {
            int span = 360 / m->count;
            const int rotation = m->stroke ? -(m->stroke - 1) * span : m->progress;
            for (int i = 0; i < m->count; ++i) {
                int angle = rotation + i * span;
                bool selected = i + 1 == m->stroke;
                const uint32_t fill = selected ? m->accent : i % 2 ? m->color : m->track;
                arc(ctx, center, m->radius, m->radius / 2, angle - span / 2 + 1, span - 2, fill, false);
                centered(ctx, radial(center, m->radius * 3 / 4, angle), m->labels[i], selected ? m->on : m->ink);
            }
            stroke(ctx, radial(center, m->radius - 3, -3), radial(center, m->radius - 16, 0), 2, m->ink);
            stroke(ctx, radial(center, m->radius - 3, 3), radial(center, m->radius - 16, 0), 2, m->ink);
            break;
        }
        default:
            icon(ctx, m, center);
            break;
    }
}
