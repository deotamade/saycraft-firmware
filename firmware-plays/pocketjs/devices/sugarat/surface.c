// SPDX-License-Identifier: Apache-2.0
#include "surface.h"
#include "esp_heap_caps.h"
enum { PLAY_SIDE = 360 };
static uint8_t *coverage;
bool pocket_scene_prepare(void) {
    if (!coverage)
        coverage = heap_caps_malloc(PLAY_SIDE * PLAY_SIDE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return coverage != NULL;
}

target_t pocket_target(const pui_draw_ctx_t *draw) {
    const pui_area_t *buffer = draw->buf_area, *clip = draw->clip_area;
    return (target_t){
        .pixels = draw->buf,
        .width = pui_area_get_width(buffer),
        .height = pui_area_get_height(buffer),
        .clip = {clip->x1 - buffer->x1, clip->y1 - buffer->y1, clip->x2 - buffer->x1 + 1,
                 clip->y2 - buffer->y1 + 1},
        .byte_swap = PUI_COLOR_16_SWAP,
    };
}

static void mask(pui_draw_ctx_t *draw, int x, int y, unsigned w, unsigned h, uint32_t color,
                 uint8_t opacity) {
    const target_t out = pocket_target(draw);
    pocket_rgb565_mask(&out, coverage, x - draw->buf_area->x1, y - draw->buf_area->y1, w, h, color, opacity);
}

static bool clipped(pui_draw_ctx_t *draw, const pui_area_t *area, pui_area_t *result) {
    return pui_area_intersect(result, area, draw->clip_area) &&
           pui_area_intersect(result, result, draw->buf_area) && pui_area_get_width(result) <= PLAY_SIDE &&
           pui_area_get_height(result) <= PLAY_SIDE;
}

static bool rounded_contains(const pui_area_t *b, int r, int x, int y) {
    if (x < b->x1 || x > b->x2 || y < b->y1 || y > b->y2)
        return false;
    if (r <= 0)
        return true;
    const int dx = PUI_MAX(b->x1 + r - x, x - (b->x2 - r));
    const int dy = PUI_MAX(b->y1 + r - y, y - (b->y2 - r));
    return dx <= 0 || dy <= 0 || dx * dx + dy * dy <= r * r;
}

static void draw_rect_layer(pui_draw_ctx_t *draw, const pui_draw_rect_dsc_t *style, const pui_area_t *area,
                            const pui_area_t *part, int radius, bool masks, bool border) {
    const int w = pui_area_get_width(part);
    const int border_width = style->border_width;
    const pui_area_t inside = {area->x1 + border_width, area->y1 + border_width, area->x2 - border_width,
                               area->y2 - border_width};
    const bool gradient = !border && style->bg_grad.dir == PUI_GRAD_DIR_VER;
    const uint8_t opacity = border ? style->border_opa : style->bg_opa;
    if (!opacity)
        return;

    for (int y = part->y1; y <= part->y2; y++) {
        uint8_t *row = coverage + (gradient ? 0 : (y - part->y1) * w);
        for (int x = part->x1; x <= part->x2; x++) {
            const bool inside_border = border && rounded_contains(&inside, radius - border_width, x, y);
            row[x - part->x1] = rounded_contains(area, radius, x, y) && !inside_border ? 255 : 0;
        }
        if (masks && pui_draw_mask_apply(row, part->x1, y, w) == PUI_DRAW_MASK_RES_TRANSP)
            memset(row, 0, w);
        if (gradient) {
            const int span = PUI_MAX(1, area->y2 - area->y1);
            const pui_color_t color = pui_color_mix(
                style->bg_grad.stops[1].color, style->bg_grad.stops[0].color, (y - area->y1) * 255 / span);
            mask(draw, part->x1, y, w, 1, pui_color_to32(color), opacity);
        }
    }
    if (!gradient)
        mask(draw, part->x1, part->y1, w, pui_area_get_height(part),
             pui_color_to32(border ? style->border_color : style->bg_color), opacity);
}

// The settings rows have solid interiors and borders. Compute each
// rounded edge once per scanline instead of building two full masks.
static int inset_at(const pui_area_t *box, int r, int y) {
    if (r <= 0) return 0;
    int dy = PUI_MAX(box->y1 + r - y, y - (box->y2 - r));
    return dy <= 0 ? 0 : r - (int)sqrtf((float)(r*r - dy*dy));
}

static void solid_span(const target_t *out, const pui_area_t *buf, const pui_area_t *clip,
                       int y, int left, int right, uint32_t color) {
    left = PUI_MAX(left, clip->x1);
    right = PUI_MIN(right, clip->x2);
    if (left <= right)
        pocket_rgb565_rect(out, left - buf->x1, y - buf->y1, right - left + 1, 1, color, 255);
}

static void solid_box(pui_draw_ctx_t *draw, const pui_draw_rect_dsc_t *style,
                      const pui_area_t *box, const pui_area_t *clip, int radius) {
    const target_t out = pocket_target(draw);
    int b = style->border_width;
    pui_area_t inner = {box->x1+b, box->y1+b, box->x2-b, box->y2-b};
    uint32_t bg = pui_color_to32(style->bg_color), edge = pui_color_to32(style->border_color);
    for (int y=clip->y1; y<=clip->y2; y++) {
        int pad = inset_at(box, radius, y);
        int left = box->x1 + pad, right = box->x2 - pad;
        if (!b || y < inner.y1 || y > inner.y2 || inner.x1 > inner.x2) {
            solid_span(&out, draw->buf_area, clip, y, left, right, b ? edge : bg);
            continue;
        }
        int margin = inset_at(&inner, radius-b, y);
        int first = PUI_MAX(left, inner.x1 + margin), last = PUI_MIN(right, inner.x2 - margin);
        solid_span(&out, draw->buf_area, clip, y, left, first-1, edge);
        solid_span(&out, draw->buf_area, clip, y, first, last, bg);
        solid_span(&out, draw->buf_area, clip, y, last+1, right, edge);
    }
}

void pocket_scene_rect(pui_draw_ctx_t *draw, const pui_draw_rect_dsc_t *style, const pui_area_t *area) {
    pui_area_t part;
    if (!coverage || !clipped(draw, area, &part))
        return;
    const int radius =
        PUI_MIN(style->radius, PUI_MIN(pui_area_get_width(area), pui_area_get_height(area)) / 2);
    const bool masks = pui_draw_mask_is_any(&part);
    if (!masks && !radius && !style->border_width && style->bg_grad.dir == PUI_GRAD_DIR_NONE) {
        const target_t out = pocket_target(draw);
        pocket_rgb565_rect(&out, part.x1 - draw->buf_area->x1, part.y1 - draw->buf_area->y1,
                           pui_area_get_width(&part), pui_area_get_height(&part),
                           pui_color_to32(style->bg_color), style->bg_opa);
        return;
    }
    if (!masks && style->bg_opa == 255 && style->bg_grad.dir == PUI_GRAD_DIR_NONE &&
        (!style->border_width || style->border_opa == 255)) {
        solid_box(draw, style, area, &part, radius);
        return;
    }
    draw_rect_layer(draw, style, area, &part, radius, masks, false);
    if (style->border_width > 0)
        draw_rect_layer(draw, style, area, &part, radius, masks, true);
}

static float cross(float ax, float ay, float bx, float by, float x, float y) {
    return (bx - ax) * (y - ay) - (by - ay) * (x - ax);
}

void pocket_scene_triangle(pui_draw_ctx_t *draw, const pui_draw_rect_dsc_t *style,
                           const pui_point_t points[3]) {
    pui_area_t area = {points[0].x, points[0].y, points[0].x, points[0].y}, part;
    for (unsigned i = 1; i < 3; i++) {
        area.x1 = PUI_MIN(area.x1, points[i].x);
        area.y1 = PUI_MIN(area.y1, points[i].y);
        area.x2 = PUI_MAX(area.x2, points[i].x);
        area.y2 = PUI_MAX(area.y2, points[i].y);
    }
    const pui_point_t a = points[0], b = points[1], c = points[2];
    const float signed_area = cross(a.x, a.y, b.x, b.y, c.x, c.y);
    if (!coverage || signed_area == 0 || !clipped(draw, &area, &part))
        return;
    const int w = pui_area_get_width(&part), h = pui_area_get_height(&part);
    const float sign = signed_area < 0 ? -1 : 1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float px = part.x1 + x + .5f, py = part.y1 + y + .5f;
            coverage[y * w + x] = sign * cross(a.x, a.y, b.x, b.y, px, py) >= 0 &&
                                          sign * cross(b.x, b.y, c.x, c.y, px, py) >= 0 &&
                                          sign * cross(c.x, c.y, a.x, a.y, px, py) >= 0
                                      ? 255
                                      : 0;
        }
    mask(draw, part.x1, part.y1, w, h, pui_color_to32(style->bg_color), style->bg_opa);
}

void pocket_scene_line(pui_draw_ctx_t *draw, const pui_draw_line_dsc_t *style, const pui_point_t *from,
                       const pui_point_t *to) {
    const int radius = (style->width + 1) / 2;
    const pui_area_t area = {PUI_MIN(from->x, to->x) - radius, PUI_MIN(from->y, to->y) - radius,
                             PUI_MAX(from->x, to->x) + radius, PUI_MAX(from->y, to->y) + radius};
    pui_area_t part;
    if (!coverage || style->width <= 0 || !clipped(draw, &area, &part))
        return;
    const int w = pui_area_get_width(&part), h = pui_area_get_height(&part);
    const float dx = to->x - from->x, dy = to->y - from->y, length = dx * dx + dy * dy;
    const float half = style->width * .5f;
    const bool masks = pui_draw_mask_is_any(&part);
    for (int y = 0; y < h; y++) {
        uint8_t *row = coverage + y * w;
        for (int x = 0; x < w; x++) {
            const float px = part.x1 + x - from->x, py = part.y1 + y - from->y;
            const float rate = length ? PUI_CLAMP(0.f, (px * dx + py * dy) / length, 1.f) : 0.f;
            const float rx = px - rate * dx, ry = py - rate * dy;
            row[x] = rx * rx + ry * ry <= half * half ? 255 : 0;
        }
        if (masks && pui_draw_mask_apply(row, part.x1, part.y1 + y, w) == PUI_DRAW_MASK_RES_TRANSP)
            memset(row, 0, w);
    }
    mask(draw, part.x1, part.y1, w, h, pui_color_to32(style->color), style->opa);
}

void pocket_scene_arc(pui_draw_ctx_t *draw, const pui_draw_arc_dsc_t *style, const pui_point_t *center,
                      uint16_t radius, uint16_t start, uint16_t end) {
    const pui_area_t area = {center->x - radius, center->y - radius, center->x + radius, center->y + radius};
    pui_area_t part;
    if (!coverage || !radius || start >= end || style->width <= 0 || !clipped(draw, &area, &part))
        return;
    const int inner = PUI_MAX(0, (int)radius - style->width);
    const int w = pui_area_get_width(&part), h = pui_area_get_height(&part);
    const unsigned sweep = end - start;
    const float rad = .01745329252f;
    const float ax = cosf(start * rad), ay = sinf(start * rad);
    const float bx = cosf(end * rad), by = sinf(end * rad);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const int px = part.x1 + x - center->x, py = part.y1 + y - center->y;
            const int d2 = px * px + py * py;
            const bool first = ax * py - ay * px >= 0, last = px * by - py * bx >= 0;
            const bool swept = sweep >= 360 || (sweep <= 180 ? first && last : first || last);
            coverage[y * w + x] = swept && d2 >= inner * inner && d2 <= radius * radius ? 255 : 0;
        }
    mask(draw, part.x1, part.y1, w, h, pui_color_to32(style->color), style->opa);
}

void pocket_scene_text(pui_draw_ctx_t *draw, const char *text, const pui_font_t *font, const pui_area_t *area,
                       bool left, uint32_t color, pui_opa_t opacity) {
    pocket_scene_spaced_text(draw, text, font, area, left, color, opacity, 0);
}

void pocket_scene_spaced_text(pui_draw_ctx_t *draw, const char *text, const pui_font_t *font,
                              const pui_area_t *area, bool left, uint32_t color, pui_opa_t opacity, int gap) {
    if (!coverage)
        return;
    pui_area_t clip;
    if (!clipped(draw, area, &clip))
        return;
    pui_draw_ctx_t clipped_draw = *draw;
    clipped_draw.clip_area = &clip;
    const int width = pui_txt_get_width(text, strlen(text), font, gap, PUI_TEXT_FLAG_NONE);
    int x = area->x1 + (left ? 0 : (pui_area_get_width(area) - width) / 2);
    const int baseline =
        (area->y1 + area->y2 + 1 - font->line_height) / 2 + font->line_height - font->base_line;
    uint32_t cursor = 0;
    while (text[cursor]) {
        const uint32_t letter = pui_txt_encoded_next(text, &cursor);
        pui_font_glyph_dsc_t glyph;
        if (!pui_font_get_glyph_dsc(font, &glyph, letter, pui_txt_encoded_next(text + cursor, NULL)))
            continue;
        const uint8_t *bitmap = pui_font_get_glyph_bitmap(glyph.resolved_font, letter);
        const int w = glyph.box_w, h = glyph.box_h;
        const unsigned bpp = glyph.bpp;
        if (bitmap && w > 0 && h > 0 && w * h <= PLAY_SIDE * PLAY_SIDE &&
            (bpp == 1 || bpp == 2 || bpp == 4 || bpp == 8)) {
            const unsigned max = (1u << bpp) - 1;
            for (unsigned i = 0; i < (unsigned)(w * h); i++) {
                const unsigned bit = i * bpp;
                coverage[i] = ((bitmap[bit / 8] >> (8 - bpp - bit % 8)) & max) * 255 / max;
            }
            mask(&clipped_draw, x + glyph.ofs_x, baseline - h - glyph.ofs_y, w, h, color, opacity);
        }
        x += glyph.adv_w + gap;
        if (x > clip.x2)
            break;
    }
}

static void image_layer(pui_draw_ctx_t *draw, const uint16_t *pixels, const pui_area_t *area,
                        bool panel_order) {
    const target_t out = pocket_target(draw);
    pocket_rgb565_image(&out, pixels, area->x1 - draw->buf_area->x1, area->y1 - draw->buf_area->y1,
                        pui_area_get_width(area), pui_area_get_height(area), panel_order);
}

void pocket_scene_pixels(pui_draw_ctx_t *draw, const uint16_t *pixels, const pui_area_t *area) {
    image_layer(draw, pixels, area, false);
}

void pocket_scene_panel_pixels(pui_draw_ctx_t *draw, const uint16_t *pixels, const pui_area_t *area) {
    image_layer(draw, pixels, area, true);
}

// Coordinates name the glyph center. Angles are in tenths of a degree.
void pocket_rotated_glyph(pui_draw_ctx_t *d,int x,int y,int angle,const uint8_t *bits,
                          int w,int h,uint32_t rgb,uint8_t opacity) {
    float theta=angle*0.001745329252f, c=cosf(theta), s=sinf(theta);
    int r=(w+h+1)/2, side=r*2;
    pui_area_t bounds={x-r,y-r,x+r-1,y+r-1}, part;
    if(side>PLAY_SIDE || !clipped(d,&bounds,&part)) return;
    for(int v=-r;v<r;v++) for(int u=-r;u<r;u++) {
        float fx=(u+0.5f)*c+(v+0.5f)*s+(w-1)*0.5f;
        float fy=(v+0.5f)*c-(u+0.5f)*s+(h-1)*0.5f;
        int ix=floorf(fx),iy=floorf(fy);
        float alpha=0;
        for(int j=iy;j<=iy+1;j++) for(int i=ix;i<=ix+1;i++) {
            if(i<0||j<0||i>=w||j>=h) continue;
            int k=j*w+i;
            int a=((bits[k/2]>>(k%2?0:4))&15)*17;
            alpha+=a*(1-fabsf(fx-i))*(1-fabsf(fy-j));
        }
        coverage[(v+r)*side+u+r]=(uint8_t)(alpha+0.5f);
    }
    mask(d,x-r,y-r,side,side,rgb,opacity);
}
