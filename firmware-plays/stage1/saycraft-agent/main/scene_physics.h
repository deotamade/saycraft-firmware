/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "lvgl.h"
#include "js_physics.h"

typedef struct {
    lv_obj_t *object;
    js_physics_t model;
    uint32_t painted_ms;
    lv_area_t painted_bounds;
} scene_physics_t;

/** Adds the shared native physics layer below the standard UI components. */
bool scene_physics_init(scene_physics_t *scene, lv_obj_t *parent);

/** Advances the active material and schedules a display refresh at most 30 times per second. */
void scene_physics_update(scene_physics_t *scene, const js_physics_spec_t *spec,
                          uint32_t elapsed, const js_motion_t *motion);
