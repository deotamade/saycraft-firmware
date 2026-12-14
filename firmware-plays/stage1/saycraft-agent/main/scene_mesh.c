/* SPDX-License-Identifier: Apache-2.0 */
#include "scene_mesh.h"

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"

enum {
    PIXELS = JS_3D_SIDE * JS_3D_SIDE, SMALL_SIDE = 120, DISPLAY_SIDE = 240,
    DISPLAY_PIXELS = DISPLAY_SIDE * DISPLAY_SIDE,
};

bool scene_mesh_init(scene_mesh_t *mesh, lv_obj_t *parent)
{
    mesh->storage = heap_caps_malloc((2 * DISPLAY_PIXELS + 2 * PIXELS) * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    mesh->vertices = heap_caps_malloc(JS_3D_VERTICES * sizeof(*mesh->vertices), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mesh->storage || !mesh->vertices) return false;
    mesh->image = lv_img_create(parent);
    if (!mesh->image) return false;
    lv_obj_clear_flag(mesh->image, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(mesh->image, LV_OBJ_FLAG_HIDDEN);
    return true;
}

void scene_mesh_free(scene_mesh_t *mesh)
{
    if (mesh->storage) {
        lv_img_cache_invalidate_src(&mesh->source[0]);
        lv_img_cache_invalidate_src(&mesh->source[1]);
    }
    free(mesh->storage);
    free(mesh->vertices);
}

static void upscale(const uint16_t *pixels, uint16_t *output, unsigned side)
{
    unsigned previous = side;
    for (unsigned y = 0; y < DISPLAY_SIDE; y++) {
        const unsigned row = y * side / DISPLAY_SIDE;
        uint16_t *dst = output + y * DISPLAY_SIDE;
        if (row == previous) {
            memcpy(dst, dst - DISPLAY_SIDE, DISPLAY_SIDE * sizeof(*dst));
            continue;
        }
        const uint16_t *src = pixels + row * side;
        if (side == SMALL_SIDE) {
            for (unsigned x = 0; x < SMALL_SIDE; x++) dst[2*x] = dst[2*x+1] = src[x];
        } else {
            for (unsigned x = 0; x < JS_3D_SIDE; x += 3, dst += 4) {
                dst[0] = dst[1] = src[x];
                dst[2] = src[x+1];
                dst[3] = src[x+2];
            }
        }
        previous = row;
    }
}

unsigned scene_mesh_paint(scene_mesh_t *mesh, const js_3d_geometry_t *geometry, const js_3d_pose_t *pose)
{
    if (!mesh->image) return 0;
    if (!pose->visible) {
        lv_obj_add_flag(mesh->image, LV_OBJ_FLAG_HIDDEN);
        return 0;
    }
    const unsigned back = mesh->front ^ 1;
    uint16_t *output = mesh->storage + back * DISPLAY_PIXELS;
    uint16_t *pixels = mesh->storage + 2 * DISPLAY_PIXELS, *depth = pixels + PIXELS;
    unsigned side = JS_3D_SIDE;
    if (!js_3d_render(geometry, pose, side, LV_COLOR_16_SWAP, pixels, depth, mesh->vertices)) {
        side = SMALL_SIDE;
        if (!js_3d_render(geometry, pose, side, LV_COLOR_16_SWAP, pixels, depth, mesh->vertices))
            return 0;
    }
    upscale(pixels, output, side);
    lv_img_dsc_t *source = &mesh->source[back];
    *source = (lv_img_dsc_t){
        .header = {.cf = LV_IMG_CF_TRUE_COLOR, .w = DISPLAY_SIDE, .h = DISPLAY_SIDE},
        .data_size = DISPLAY_PIXELS * sizeof(*output), .data = (const uint8_t *)output,
    };
    lv_img_set_src(mesh->image, source);
    lv_obj_center(mesh->image);
    lv_obj_clear_flag(mesh->image, LV_OBJ_FLAG_HIDDEN);
    mesh->front = back;
    return side;
}
