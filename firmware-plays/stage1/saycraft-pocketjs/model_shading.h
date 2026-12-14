/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

/* Indexed solids stay in flash. Only transformed vertices use frame scratch. */
typedef struct {
    const char *name;
    const js_3d_vec_t *vertices;
    const js_3d_face_t *faces;
    const uint32_t *colors;
    unsigned vertex_count, face_count;
} model_t;

#include "models.h"

bool js_3d_add_model(js_3d_geometry_t *g, const char *name)
{
    if (g->count >= JS_3D_OBJECTS) return false;
    for (unsigned i = 0; i < sizeof(models)/sizeof(models[0]); i++) {
        const model_t *m = &models[i];
        if (strcmp(m->name, name)) continue;
        g->model[g->count] = i + 1;
        g->meshes[g->count++] = (js_3d_mesh_t){0,m->vertex_count,0,m->face_count,true};
        return true;
    }
    return false;
}

static unsigned channel(unsigned value, float gain, float highlight)
{
    return (unsigned)fminf(255.f, value * gain + highlight);
}

/* One lighting evaluation per visible face. Palette entries above RGB select
 * the instance paint or its lighter accent. */
static uint32_t studio_color(uint32_t palette, uint32_t paint, js_3d_vec_t n, float inv)
{
    const uint32_t rgb = palette > 0xffffff ? paint : palette;
    const float key = fmaxf(0, (-.48f*n.x + .74f*n.y - .47f*n.z)*inv);
    const float rim = fmaxf(0, (.86f*n.x + .47f*n.y + .18f*n.z)*inv);
    const float h = fmaxf(0, (-.28f*n.x + .43f*n.y - .858f*n.z)*inv);
    const float h2 = h*h, h4 = h2*h2, h8 = h4*h4;
    const float gloss = palette == 0x26557a ? 110 : palette > 0xffffff ? 52 : 16;
    const float light = .52f + .53f*key + .17f*n.y*inv;
    const float coat = palette > 0xffffff ? 22*h4 : 0;
    const float fresnel = 1.f - fminf(1.f, fabsf(n.z)*inv);
    const float shine = coat + gloss*h8*h8 + 28*rim*rim*rim +
                        (palette == 0x26557a ? 62.f : 11.f)*fresnel*fresnel + (palette == 0x2000000 ? 32 : 0);
    return (channel(rgb >> 16, light, shine) << 16) |
           (channel((rgb >> 8) & 255, light, shine + 3) << 8) |
           channel(rgb & 255, light, shine + 10*(1-key));
}
