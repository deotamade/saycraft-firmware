/* SPDX-License-Identifier: Apache-2.0 */
#include "js_3d.h"

#include <math.h>
#include <string.h>

#define DEGREES 0.01745329252f
#define NEAR 0.5f

bool js_3d_add_primitive(js_3d_geometry_t *g, js_3d_primitive_t kind)
{
    enum { SIDES = 8 };
    static const js_3d_vec_t box_vertices[] = {
        {-.5f,-.5f,-.5f}, {.5f,-.5f,-.5f}, {.5f,.5f,-.5f}, {-.5f,.5f,-.5f},
        {-.5f,-.5f,.5f}, {.5f,-.5f,.5f}, {.5f,.5f,.5f}, {-.5f,.5f,.5f},
    };
    static const js_3d_face_t box_faces[] = {
        {0,2,1},{0,3,2},{4,5,6},{4,6,7},{0,1,5},{0,5,4},
        {3,7,6},{3,6,2},{0,4,7},{0,7,3},{1,2,6},{1,6,5},
    };
    static const js_3d_vec_t petal_vertices[] = {
        {0,-.5f,0}, {-.42f,.05f,0}, {0,.5f,0}, {.42f,.05f,0},
        {0,.03f,.18f}, {0,.03f,-.18f},
    };
    static const js_3d_face_t petal_faces[] = {
        {0,4,1}, {1,4,2}, {2,4,3}, {3,4,0},
        {0,1,5}, {1,2,5}, {2,3,5}, {3,0,5},
    };
    const unsigned rings = kind == JS_3D_SPHERE ? 3 : 2;
    const unsigned vertices = kind == JS_3D_PETAL ? 6 : kind == JS_3D_BOX ? 8 : rings * SIDES + 2;
    const unsigned faces = kind == JS_3D_PETAL ? 8 : kind == JS_3D_BOX ? 12 : rings * SIDES * 2;
    if (g->count >= JS_3D_OBJECTS || g->vertices + vertices > JS_3D_VERTICES ||
        g->faces + faces > JS_3D_TRIANGLES) return false;
    js_3d_vec_t *v = &g->vertex[g->vertices];
    js_3d_face_t *f = &g->face[g->faces];
    if (kind == JS_3D_PETAL) {
        memcpy(v, petal_vertices, sizeof(petal_vertices));
        memcpy(f, petal_faces, sizeof(petal_faces));
    } else if (kind == JS_3D_BOX) {
        memcpy(v, box_vertices, sizeof(box_vertices));
        memcpy(f, box_faces, sizeof(box_faces));
    } else {
        unsigned n = 0;
        for (unsigned r = 0; r < rings; r++) {
            const float latitude = (float)(r + 1) * 3.14159265f / (rings + 1);
            const float radius = kind == JS_3D_SPHERE ? .5f * sinf(latitude) : .5f;
            const float y = kind == JS_3D_SPHERE ? -.5f * cosf(latitude) : (float)r - .5f;
            for (unsigned j = 0; j < SIDES; j++) {
                const float angle = j * 6.28318531f / SIDES;
                v[r * SIDES + j] = (js_3d_vec_t){cosf(angle) * radius, y, sinf(angle) * radius};
                const unsigned next = (j + 1) % SIDES;
                if (!r) f[n++] = (js_3d_face_t){rings * SIDES, j, next};
                if (r + 1 == rings) f[n++] = (js_3d_face_t){rings * SIDES + 1, r * SIDES + next, r * SIDES + j};
                if (r + 1 < rings) {
                    const unsigned a = r * SIDES + j, b = r * SIDES + next;
                    f[n++] = (js_3d_face_t){a, a + SIDES, b};
                    f[n++] = (js_3d_face_t){b, a + SIDES, b + SIDES};
                }
            }
        }
        v[rings * SIDES] = (js_3d_vec_t){0,-.5f,0};
        v[rings * SIDES + 1] = (js_3d_vec_t){0,.5f,0};
    }
    g->meshes[g->count++] = (js_3d_mesh_t){g->vertices, vertices, g->faces, faces, true};
    g->vertices += vertices;
    g->faces += faces;
    return true;
}

typedef struct { js_3d_vec_t sine, cosine; } rotation_t;

static rotation_t rotation(js_3d_vec_t degrees)
{
    const float x = degrees.x * DEGREES, y = degrees.y * DEGREES, z = degrees.z * DEGREES;
    return (rotation_t){{sinf(x), sinf(y), sinf(z)}, {cosf(x), cosf(y), cosf(z)}};
}

static js_3d_vec_t rotate(js_3d_vec_t v, rotation_t r)
{
    js_3d_vec_t p = {v.x, v.y * r.cosine.x - v.z * r.sine.x, v.y * r.sine.x + v.z * r.cosine.x};
    v = (js_3d_vec_t){p.x * r.cosine.y + p.z * r.sine.y, p.y, p.z * r.cosine.y - p.x * r.sine.y};
    return (js_3d_vec_t){v.x * r.cosine.z - v.y * r.sine.z, v.x * r.sine.z + v.y * r.cosine.z, v.z};
}

static uint16_t ink(uint32_t rgb, float shade, bool swap)
{
    const unsigned r = ((rgb >> 16) * shade) / 8;
    const unsigned g = (((rgb >> 8) & 255) * shade) / 4;
    const unsigned b = ((rgb & 255) * shade) / 8;
    const uint16_t color = (r << 11) | (g << 5) | b;
    return swap ? (color >> 8) | (color << 8) : color;
}

typedef struct { float x, y, q; } pixel_t;
typedef struct { float x, y; } edge_t;

static float edge(edge_t e, pixel_t a, float x, float y)
{
    return e.x * (x - a.x) + e.y * (y - a.y);
}

static bool triangle(pixel_t a, pixel_t b, pixel_t c, unsigned size,
                     uint16_t color, uint16_t *pixels, uint16_t *depth, unsigned *work)
{
    edge_t ab = {a.y - b.y, b.x - a.x}, bc = {b.y - c.y, c.x - b.x}, ca = {c.y - a.y, a.x - c.x};
    const float area = edge(ab, a, c.x, c.y);
    if (fabsf(area) < .01f) return true;
    const int minx = (int)fmaxf(0, floorf(fminf(a.x, fminf(b.x, c.x))));
    const int maxx = (int)fminf(size - 1, floorf(fmaxf(a.x, fmaxf(b.x, c.x))));
    const int miny = (int)fmaxf(0, floorf(fminf(a.y, fminf(b.y, c.y))));
    const int maxy = (int)fminf(size - 1, floorf(fmaxf(a.y, fmaxf(b.y, c.y))));
    if (minx > maxx || miny > maxy) return true;
    const unsigned cost = (maxx-minx+1) * (maxy-miny+1);
    if (cost > *work) return false;
    *work -= cost;

    if (area < 0) {
        ab = (edge_t){-ab.x,-ab.y};
        bc = (edge_t){-bc.x,-bc.y};
        ca = (edge_t){-ca.x,-ca.y};
    }
    const float scale = 30000.0f / fabsf(area);
    const float qx = (a.q * bc.x + b.q * ca.x + c.q * ab.x) * scale;
    float row_a = edge(bc, b, minx + .5f, miny + .5f);
    float row_b = edge(ca, c, minx + .5f, miny + .5f);
    float row_c = edge(ab, a, minx + .5f, miny + .5f);
    for (int y = miny; y <= maxy; y++) {
        float ea = row_a, eb = row_b, ec = row_c;
        float q = (a.q * ea + b.q * eb + c.q * ec) * scale;
        unsigned at = y * size + minx;
        for (int x = minx; x <= maxx; x++, at++) {
            if (ea >= 0 && eb >= 0 && ec >= 0 && q > depth[at]) {
                depth[at] = (uint16_t)fminf(q, 65535);
                pixels[at] = color;
            }
            ea += bc.x;
            eb += ca.x;
            ec += ab.x;
            q += qx;
        }
        row_a += bc.y;
        row_b += ca.y;
        row_c += ab.y;
    }
    return true;
}

static pixel_t project(js_3d_vec_t v, unsigned size)
{
    const float q = 1 / v.z;
    return (pixel_t){size * (.5f + .89f * v.x * q), size * (.5f - .89f * v.y * q), q};
}

static bool face(js_3d_vec_t a, js_3d_vec_t b, js_3d_vec_t c, unsigned size, uint32_t rgb,
                 bool swap, bool cull, uint16_t *pixels, uint16_t *depth, unsigned *work)
{
    const js_3d_vec_t edges[] = {{b.x-a.x, b.y-a.y, b.z-a.z}, {c.x-a.x, c.y-a.y, c.z-a.z}};
    const js_3d_vec_t u = edges[0], v = edges[1];
    const js_3d_vec_t n = {u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
    if (cull && n.x*a.x + n.y*a.y + n.z*a.z >= 0) return true;
    const float length = sqrtf(n.x*n.x + n.y*n.y + n.z*n.z);
    if (length < .000001f) return true;
    const float shade = .48f + .52f * fabsf((-.45f*n.x + .7f*n.y - .55f*n.z) / length);
    const uint16_t color = ink(rgb, shade, swap);

    const js_3d_vec_t contour[] = {a,b,c,a};
    js_3d_vec_t clipped[4];
    unsigned count = 0;
    for (unsigned i = 0; i < 3; i++) {
        const js_3d_vec_t p = contour[i], q = contour[i+1];
        if (p.z >= NEAR) clipped[count++] = p;
        if ((p.z < NEAR) != (q.z < NEAR)) {
            const float t = (NEAR - p.z) / (q.z - p.z);
            clipped[count++] = (js_3d_vec_t){p.x + (q.x-p.x)*t,p.y + (q.y-p.y)*t,NEAR};
        }
    }
    if (count < 3) return true;
    const pixel_t origin = project(clipped[0], size);
    for (unsigned i = 1; i + 1 < count; i++)
        if (!triangle(origin, project(clipped[i], size), project(clipped[i+1], size),
                      size, color, pixels, depth, work)) return false;
    return true;
}

bool js_3d_render(const js_3d_geometry_t *g, const js_3d_pose_t *pose, unsigned size,
                  bool swap, uint16_t *pixels, uint16_t *depth, js_3d_vec_t *scratch)
{
    unsigned work = 180000;
    const uint16_t background = ink(g->background, 1, swap);
    for (unsigned i = 0; i < size * size; i++) pixels[i] = background;
    memset(depth, 0, size * size * sizeof(*depth));
    const rotation_t yaw = rotation((js_3d_vec_t){0,pose->yaw,0});
    const rotation_t pitch = rotation((js_3d_vec_t){-pose->pitch,0,0});
    for (unsigned i = 0; i < pose->count; i++) {
        const js_3d_object_t *item = &pose->objects[i];
        const js_3d_mesh_t mesh = g->meshes[item->mesh];
        const rotation_t transform = rotation(item->rotation);
        for (unsigned j = 0; j < mesh.vertices; j++) {
            const js_3d_vec_t vertex = g->vertex[mesh.first_vertex + j];
            js_3d_vec_t v = rotate((js_3d_vec_t){
                vertex.x * item->scale.x, vertex.y * item->scale.y, vertex.z * item->scale.z,
            }, transform);
            v.x += item->position.x;
            v.y += item->position.y;
            v.z += item->position.z;
            v = rotate(rotate(v,yaw),pitch);
            v.z += pose->distance;
            scratch[j] = v;
        }
        for (unsigned j = 0; j < mesh.faces; j++) {
            const js_3d_face_t f = g->face[mesh.first_face + j];
            if (!face(scratch[f.a], scratch[f.b], scratch[f.c], size, item->color, swap, mesh.cull, pixels, depth, &work))
                return false;
        }
    }
    return true;
}
