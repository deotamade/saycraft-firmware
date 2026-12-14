// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "surface.h"
#include "orb.h"

typedef struct saycraft_play pocket_play_t;

typedef struct {
    int16_t x, y;
    uint16_t width, height;
    uint32_t fill, border; /* ARGB */
    uint8_t radius, border_width;
    bool hit;
} pocket_play_box_t;

pocket_play_t *saycraft_play_new(size_t count);
void saycraft_play_free(pocket_play_t *play);
void saycraft_play_box(pocket_play_t *play, size_t index, const pocket_play_box_t *box);
void saycraft_play_ring(pocket_play_t *play, int32_t progress, uint32_t track, uint32_t ink);
int32_t saycraft_play_hit(pocket_play_t *play, int16_t x, int16_t y);
bool saycraft_play_arcade(pocket_play_t *play, uint8_t mode);
bool saycraft_play_arcade_tick(pocket_play_t *play, uint32_t elapsed, const float gravity[3], bool ready,
                               bool held, int16_t x, int16_t y);
bool saycraft_play_arcade_readout(const pocket_play_t *play, uint32_t out[3]);
bool saycraft_play_arcade_feedback(pocket_play_t *play);

typedef bool (*pocket_scene_band_fn)(pui_draw_ctx_t *draw, void *context);
bool pocket_scene_present_view(const pui_area_t *area, pocket_scene_band_fn paint, void *context);
void pocket_scene_damage_region(pui_area_t *damage, pui_obj_t *object, const pui_area_t *area);
bool pocket_scene_present_arcade(pocket_play_t *play);
void pocket_scene_arcade_score(const pocket_play_t *play, pui_draw_ctx_t *draw);
void pocket_scene_invalidate_arcade(const pocket_play_t *play, pui_obj_t *surface);
void pocket_scene_paint(pocket_play_t *play, pui_draw_ctx_t *draw);
void pocket_scene_orb(pui_draw_ctx_t *draw, const orb_t *orb, const pui_area_t *area);
