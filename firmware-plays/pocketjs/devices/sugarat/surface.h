// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "pocket_ui.h"
typedef struct {
    uint8_t *pixels;
    uint16_t width, height;
    int16_t clip[4];
    bool byte_swap;
} target_t;

extern bool pocket_rgb565_rect(const target_t *target, int16_t x, int16_t y, uint16_t width, uint16_t height,
                               uint32_t rgb, uint8_t alpha);
extern bool pocket_rgb565_mask(const target_t *target, const uint8_t *coverage, int16_t x, int16_t y,
                               uint16_t width, uint16_t height, uint32_t rgb, uint8_t alpha);
extern bool pocket_rgb565_image(const target_t *target, const uint16_t *pixels, int16_t x, int16_t y,
                                uint16_t width, uint16_t height, bool panel_order);
bool pocket_scene_prepare(void);
target_t pocket_target(const pui_draw_ctx_t *draw);
void pocket_scene_text(pui_draw_ctx_t *draw, const char *text, const pui_font_t *font, const pui_area_t *area,
                       bool left, uint32_t color, pui_opa_t opacity);
void pocket_scene_rect(pui_draw_ctx_t *draw, const pui_draw_rect_dsc_t *style, const pui_area_t *area);
void pocket_scene_line(pui_draw_ctx_t *draw, const pui_draw_line_dsc_t *style, const pui_point_t *from,
                       const pui_point_t *to);
void pocket_scene_arc(pui_draw_ctx_t *draw, const pui_draw_arc_dsc_t *style, const pui_point_t *center,
                      uint16_t radius, uint16_t start, uint16_t end);
void pocket_scene_triangle(pui_draw_ctx_t *draw, const pui_draw_rect_dsc_t *style,
                           const pui_point_t points[3]);
void pocket_scene_pixels(pui_draw_ctx_t *draw, const uint16_t *pixels, const pui_area_t *area);
void pocket_scene_panel_pixels(pui_draw_ctx_t *draw, const uint16_t *pixels, const pui_area_t *area);
void pocket_scene_spaced_text(pui_draw_ctx_t *draw, const char *text, const pui_font_t *font,
                              const pui_area_t *area, bool left, uint32_t color, pui_opa_t opacity, int gap);
