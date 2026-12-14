/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { JS_3D_SIDE = 180, JS_3D_OBJECTS = 12, JS_3D_VERTICES = 384, JS_3D_TRIANGLES = 256 };
typedef struct { float x, y, z; } js_3d_vec_t;
typedef struct { uint16_t first_vertex, vertices, first_face, faces; bool cull; } js_3d_mesh_t;
typedef struct { uint16_t a, b, c; } js_3d_face_t;
typedef enum { JS_3D_BOX, JS_3D_SPHERE, JS_3D_CYLINDER, JS_3D_PETAL } js_3d_primitive_t;

typedef struct {
    unsigned count, vertices, faces;
    uint32_t background;
    js_3d_mesh_t meshes[JS_3D_OBJECTS];
    js_3d_vec_t vertex[JS_3D_VERTICES];
    js_3d_face_t face[JS_3D_TRIANGLES];
} js_3d_geometry_t;

typedef struct {
    unsigned mesh;
    js_3d_vec_t position, rotation, scale;
    uint32_t color;
} js_3d_object_t;

typedef struct {
    bool visible;
    unsigned count;
    float yaw, pitch, distance;
    js_3d_object_t objects[JS_3D_OBJECTS];
} js_3d_pose_t;

/** Appends a unit primitive if it fits the geometry limits. */
bool js_3d_add_primitive(js_3d_geometry_t *geometry, js_3d_primitive_t kind);

/** Draws a validated pose into a square RGB565 buffer with separate 16-bit depth and transform scratch. */
bool js_3d_render(const js_3d_geometry_t *geometry, const js_3d_pose_t *pose, unsigned size,
                  bool swap, uint16_t *pixels, uint16_t *depth, js_3d_vec_t *scratch);
