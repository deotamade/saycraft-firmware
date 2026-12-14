/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "js_3d.h"
#include "lvgl.h"

typedef struct {
    lv_obj_t *image;
    lv_img_dsc_t source[2];
    uint16_t *storage;
    js_3d_vec_t *vertices;
    unsigned front;
} scene_mesh_t;

/** Allocates the image and scratch buffers for a 3D app. Its parent owns the image object. */
bool scene_mesh_init(scene_mesh_t *mesh, lv_obj_t *parent);

/** Releases storage after the parent deletes the image. */
void scene_mesh_free(scene_mesh_t *mesh);

/** Publishes a completed 180 or 120 px image. Returns zero when hidden or over budget at both sizes. */
unsigned scene_mesh_paint(scene_mesh_t *mesh, const js_3d_geometry_t *geometry, const js_3d_pose_t *pose);
