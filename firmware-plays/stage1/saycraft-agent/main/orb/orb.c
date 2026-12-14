/*
 * Sugarat Agent orb renderer and fluid solver.
 * SPDX-License-Identifier: Apache-2.0
 * The 3D simplex noise is a port of Ian McEwan's and Ashima Arts' webgl-noise (MIT).
 */
#include "orb.h"

#include <math.h>
#include <string.h>

#define TEX_LOG2 6
#define TEX (1 << TEX_LOG2)   /* colour texture side; mirrored on lookup like GL_MIRRORED_REPEAT */
#define FLUID_N 36
#define FLUID_S (FLUID_N * FLUID_N)
#define EXT 1.04f
#define WALL 0.98f
#define DISP_GAIN 0.32f
#define FIX 16               /* fractional bits of texel coordinates */
#define PI_F 3.14159265f
/* Placement of the per-pixel loop; the firmware puts it in IRAM. */
#ifndef ORB_HOT
#define ORB_HOT
#endif
#define COARSE (ORB_GRID / 2 + 1) /* coarse warp nodes per side: fine nodes 0, 2, 4, ... */
#define WARP_N 5                  /* ax, ay, fq, simplex u, simplex v */

/* Colour field: soft overlapping blobs in the green / sky palette, canvas coordinates (y down). */
static const struct { float x, y, r; uint32_t rgb; float a; } BLOBS[] = {
    { 0.22f, 0.14f, 0.36f, 0xd9f4f8, 0.95f }, { 0.56f, 0.08f, 0.30f, 0xc3e8f3, 0.85f },
    { 0.36f, 0.42f, 0.26f, 0x4a8a3a, 0.85f }, { 0.26f, 0.50f, 0.17f, 0x2f5e2a, 0.65f },
    { 0.62f, 0.30f, 0.27f, 0xa9c97a, 0.90f }, { 0.82f, 0.18f, 0.20f, 0x6f8f45, 0.75f },
    { 0.86f, 0.46f, 0.25f, 0xe3f7fb, 0.90f }, { 0.60f, 0.72f, 0.34f, 0x5aa8ec, 0.92f },
    { 0.30f, 0.86f, 0.30f, 0x7ab8ec, 0.88f }, { 0.08f, 0.60f, 0.24f, 0x5f9fbf, 0.75f },
    { 0.90f, 0.82f, 0.30f, 0x2f86d0, 0.85f }, { 0.14f, 0.30f, 0.20f, 0x8cc6d6, 0.60f },
    { 0.48f, 0.56f, 0.16f, 0x7fae4e, 0.65f }, { 0.74f, 0.58f, 0.18f, 0xbfe6f7, 0.70f },
};
#define BASE_RGB 0x8ec5ea
/* CSS blur(14px) on the 512-pixel canvas, at TEX resolution. The field is smooth enough that 64
 * texels with bilinear filtering match the 512-pixel original (mean difference 0.3/255), and the
 * 16 KB texture stays in the data cache. */
#define BLUR_SIGMA (14.0f * TEX / 512.0f)

typedef struct {
    float u[FLUID_S], v[FLUID_S], u0[FLUID_S], v0[FLUID_S];
    float mx[FLUID_S], my[FLUID_S], m0[FLUID_S], m1[FLUID_S];
    float p[FLUID_S], div[FLUID_S], curl[FLUID_S];
    uint8_t solid[FLUID_S], nf[FLUID_S];
    float qc[FLUID_N];
    uint16_t fluid[FLUID_S], rim[4 * FLUID_N];
    uint8_t fi[FLUID_S], fj[FLUID_S]; /* grid coordinates of fluid[n] */
    uint16_t color[2][FLUID_S / 2 + FLUID_N]; /* fluid cells with (i + j) even, odd */
    int ncolor[2];
    void (*par)(int count, void (*job)(int index, void *arg), void *arg);
    int nfluid, nrim;
    float cpq;
} fluid_t;

typedef struct {
    int32_t tx, ty; /* texel coordinates, FIX fractional bits */
    int32_t add;    /* rim light and pulse, 0..255 scaled by 256 */
} node_t;

/* Sample the blurred colour field at warp nodes on the badge, then interpolate to panel pixels. */
#define CSHIFT 4
#define CSTEP (1 << CSHIFT)
#define CGRID ((ORB_SIZE + CSTEP - 1) / CSTEP + 1)
#define CFRAC 5 /* fractional bits of colour-grid channels */
typedef struct {
    int16_t r, g, b, pad;
} cnode_t;

typedef struct { float t0, dur, amp; } syllable_t;
typedef struct { float x, y, z; } orb_vec_t;
typedef struct {
    float x, y, ux, uy, vx, vy, glint;
    int left, top, right, bottom;
} eye_t;

struct orb {
    orb_params_t prm;
    void (*free_fn)(void *);
    uint32_t *tex;     /* TEX^2 texels 0x00BBGGRR */
    uint8_t *grade;    /* GRAIN_LEVELS x 256 grading table */
    uint8_t *lut5;     /* GRAIN_LEVELS x 256: graded channel rounded to 5 bits */
    uint16_t *lutg;    /* GRAIN_LEVELS x 256: graded green rounded to 6 bits, in byte-swapped RGB565 position */
    void (*parallel)(int count, void (*job)(int index, void *arg), void *arg);
    fluid_t *fl;
    node_t *grid;      /* ORB_GRID^2 */
    cnode_t *cgrid;    /* CGRID^2 */
    float *base;       /* ORB_GRID^2 x (u, v): lens and fluid displacement */
    float *warp;       /* COARSE^2 x WARP_N: domain warp and simplex drift on every other node */
    float *lens;       /* ORB_GRID^2: glass lens factor of each node, fixed by the geometry */
    float *angle;      /* ORB_GRID^2: polar angle of each node for the rim light */
    uint8_t *state;    /* ORB_GRID^2: 0 unused, 1 base only, 2 drawn */
    uint32_t rng;
    /* animation state, as in the prototype's frame() */
    float now, idle_next;
    float audio, stir, swirl, ring, pulse;
    float flow_phase, warp_phase, ring_phase, pulse_phase;
    /* synthetic speech envelope */
    syllable_t syl[16];
    int nsyl;
    float next_syl, phrase_end, pause_until;
    /* jets from a real level */
    bool armed;
    float valley, peak, last_jet;
    /* rows of the disc */
    int16_t span_lo[ORB_SIZE], span_hi[ORB_SIZE];
    int16_t inner_lo[ORB_SIZE], inner_hi[ORB_SIZE]; /* columns where the edge mask is 1 */
    float radius, size, size_target, heartbeat, heartbeat_target;
#ifdef SAYCRAFT_ORB_BENCH
    float aperture, aperture_target;
#endif
    int16_t previous_lo[ORB_SIZE], previous_hi[ORB_SIZE];
    float scale;       /* 1 / (180 * radius) */
    float tint[3], tint_target[3], tint_amount, tint_amount_target;
    bool look_enabled, look_mirrored;
    float look_age, eye_opacity, yaw, pitch, roll, peek;
    orb_vec_t head_x, head_y, head_z;
    eye_t eyes[2];
    orb_overlay_t ov;
    orb_overlay_t status, previous_status;
};

/* ---- random ------------------------------------------------------------------------------------ */

static float rnd(orb_t *o)
{
    uint32_t x = o->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    o->rng = x;
    return (float)(x >> 8) * (1.0f / 16777216.0f);
}

/* ---- noise (shader port) ----------------------------------------------------------------------- */

static inline float ffloor(float x)
{
    const int i = (int)x;
    return (float)(x < (float)i ? i - 1 : i);
}

static inline float fract(float x) { return x - ffloor(x); }

static inline float hash12(float px, float py)
{
    float a = fract(px * 0.1031f), b = fract(py * 0.1031f), c = a;
    const float d = a * (b + 33.33f) + b * (c + 33.33f) + c * (a + 33.33f);
    a += d;
    b += d;
    c += d;
    return fract((a + b) * c);
}

/* Lattice values of the value noise: a permutation of 256 hash12 values, small enough to stay in
 * the data cache. Same distribution as the shader's per-lattice hash12, at a fraction of the cost. */
static float s_lattice[256];
static uint8_t s_perm[256];
static bool s_lattice_ready;

static void lattice_init(void)
{
    if (s_lattice_ready) return;
    for (int i = 0; i < 256; i++) {
        s_lattice[i] = hash12((float)i, 17.0f);
        s_perm[i] = (uint8_t)i;
    }
    uint32_t x = 0x9E3779B9u;
    for (int i = 255; i > 0; i--) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        const int j = (int)(x % (uint32_t)(i + 1));
        const uint8_t t = s_perm[i];
        s_perm[i] = s_perm[j];
        s_perm[j] = t;
    }
    s_lattice_ready = true;
}

static inline float lattice(int ix, int iy)
{
    return s_lattice[s_perm[(s_perm[ix & 255] + iy) & 255]];
}

static inline float vnoise(float px, float py)
{
    const int ix = (int)ffloor(px), iy = (int)ffloor(py);
    const float fx = px - (float)ix, fy = py - (float)iy;
    const float ux = fx * fx * (3.0f - 2.0f * fx), uy = fy * fy * (3.0f - 2.0f * fy);
    const float a = lattice(ix, iy), b = lattice(ix + 1, iy);
    const float c = lattice(ix, iy + 1), d = lattice(ix + 1, iy + 1);
    const float ab = a + (b - a) * ux, cd = c + (d - c) * ux;
    return ab + (cd - ab) * uy;
}

static float fbm(float px, float py)
{
    float v = 0.0f, a = 0.5f;
    for (int i = 0; i < 4; i++) {
        v += a * vnoise(px, py);
        const float nx = (0.8776f * px - 0.4794f * py) * 2.0f + 17.0f;
        const float ny = (0.4794f * px + 0.8776f * py) * 2.0f + 17.0f;
        px = nx;
        py = ny;
        a *= 0.5f;
    }
    return v;
}

static inline float mod289(float x) { return x - ffloor(x * (1.0f / 289.0f)) * 289.0f; }
static inline float permute(float x) { return mod289((x * 34.0f + 1.0f) * x); }

static float snoise(float vx, float vy, float vz)
{
    const float C1 = 1.0f / 6.0f, C2 = 1.0f / 3.0f;
    const float s = (vx + vy + vz) * C2;
    float ix = ffloor(vx + s), iy = ffloor(vy + s), iz = ffloor(vz + s);
    const float t = (ix + iy + iz) * C1;
    const float x0 = vx - ix + t, y0 = vy - iy + t, z0 = vz - iz + t;
    /* g = step(x0.yzx, x0.xyz) */
    const float gx = x0 >= y0, gy = y0 >= z0, gz = z0 >= x0;
    const float lx = 1.0f - gx, ly = 1.0f - gy, lz = 1.0f - gz;
    const float i1x = fminf(gx, lz), i1y = fminf(gy, lx), i1z = fminf(gz, ly);
    const float i2x = fmaxf(gx, lz), i2y = fmaxf(gy, lx), i2z = fmaxf(gz, ly);
    const float x1 = x0 - i1x + C1, y1 = y0 - i1y + C1, z1 = z0 - i1z + C1;
    const float x2 = x0 - i2x + C2, y2 = y0 - i2y + C2, z2 = z0 - i2z + C2;
    const float x3 = x0 - 0.5f, y3 = y0 - 0.5f, z3 = z0 - 0.5f;
    ix = mod289(ix);
    iy = mod289(iy);
    iz = mod289(iz);
    const float pz[4] = { iz, iz + i1z, iz + i2z, iz + 1.0f };
    const float py[4] = { iy, iy + i1y, iy + i2y, iy + 1.0f };
    const float px[4] = { ix, ix + i1x, ix + i2x, ix + 1.0f };
    const float n_ = 0.142857142857f;
    /* ns = n_ * D.wyz - D.xzx = (2n_, 0.5n_ - 1, n_) */
    const float nsx = 2.0f * n_, nsy = 0.5f * n_ - 1.0f, nsz = n_;
    float gxv[4], gyv[4], gzv[4];
    for (int k = 0; k < 4; k++) {
        const float p = permute(permute(permute(pz[k]) + py[k]) + px[k]);
        const float j = p - 49.0f * ffloor(p * nsz * nsz);
        const float x_ = ffloor(j * nsz);
        const float y_ = ffloor(j - 7.0f * x_);
        const float x = x_ * nsx + nsy, y = y_ * nsx + nsy;
        const float h = 1.0f - fabsf(x) - fabsf(y);
        const float sx = ffloor(x) * 2.0f + 1.0f, sy = ffloor(y) * 2.0f + 1.0f;
        const float sh = h <= 0.0f ? -1.0f : 0.0f;
        gxv[k] = x + sx * sh;
        gyv[k] = y + sy * sh;
        gzv[k] = h;
    }
    const float xs[4] = { x0, x1, x2, x3 }, ys[4] = { y0, y1, y2, y3 }, zs[4] = { z0, z1, z2, z3 };
    float sum = 0.0f;
    for (int k = 0; k < 4; k++) {
        const float nrm = 1.79284291400159f - 0.85373472095314f * (gxv[k] * gxv[k] + gyv[k] * gyv[k] + gzv[k] * gzv[k]);
        float m = 0.6f - (xs[k] * xs[k] + ys[k] * ys[k] + zs[k] * zs[k]);
        if (m <= 0.0f) continue;
        m *= m;
        sum += m * m * nrm * (gxv[k] * xs[k] + gyv[k] * ys[k] + gzv[k] * zs[k]);
    }
    return 42.0f * sum;
}

static inline float smoothstep(float e0, float e1, float x)
{
    float t = (x - e0) / (e1 - e0);
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return t * t * (3.0f - 2.0f * t);
}

/* ---- colour texture ---------------------------------------------------------------------------- */

static void paint_texture(uint8_t *out, float *work)
{
    float *rgb = work;                  /* TEX*TEX*3 */
    float *tmp = work + TEX * TEX * 3;  /* TEX*TEX*3 */
    for (int i = 0; i < TEX * TEX; i++) {
        rgb[3 * i] = (BASE_RGB >> 16) / 255.0f;
        rgb[3 * i + 1] = ((BASE_RGB >> 8) & 255) / 255.0f;
        rgb[3 * i + 2] = (BASE_RGB & 255) / 255.0f;
    }
    for (size_t b = 0; b < sizeof(BLOBS) / sizeof(BLOBS[0]); b++) {
        const float cx = BLOBS[b].x * TEX, cy = BLOBS[b].y * TEX, r = BLOBS[b].r * TEX;
        const float cr = (BLOBS[b].rgb >> 16) / 255.0f, cg = ((BLOBS[b].rgb >> 8) & 255) / 255.0f;
        const float cb = (BLOBS[b].rgb & 255) / 255.0f, a0 = BLOBS[b].a;
        for (int y = 0; y < TEX; y++) {
            for (int x = 0; x < TEX; x++) {
                const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
                const float t = sqrtf(dx * dx + dy * dy) / r;
                if (t >= 1.0f) continue;
                /* stops: 0 -> a, 0.55 -> 0.55a, 1 -> 0 */
                const float a = t < 0.55f ? a0 * (1.0f - t * (0.45f / 0.55f)) : a0 * 0.55f * (1.0f - t) / 0.45f;
                float *px = rgb + 3 * (y * TEX + x);
                px[0] += (cr - px[0]) * a;
                px[1] += (cg - px[1]) * a;
                px[2] += (cb - px[2]) * a;
            }
        }
    }
    /* Separable gaussian; samples beyond the canvas are transparent, and un-premultiplying on
     * upload renormalizes by the in-canvas weight. */
    const int rad = (int)ceilf(BLUR_SIGMA * 3.0f);
    float kern[64];
    for (int k = -rad; k <= rad; k++) kern[k + rad] = expf(-(float)(k * k) / (2.0f * BLUR_SIGMA * BLUR_SIGMA));
    for (int pass = 0; pass < 2; pass++) {
        const float *src = pass ? tmp : rgb;
        float *dst = pass ? rgb : tmp;
        for (int y = 0; y < TEX; y++) {
            for (int x = 0; x < TEX; x++) {
                float s0 = 0, s1 = 0, s2 = 0, w = 0;
                for (int k = -rad; k <= rad; k++) {
                    const int sx = pass ? x : x + k, sy = pass ? y + k : y;
                    if (sx < 0 || sy < 0 || sx >= TEX || sy >= TEX) continue;
                    const float kw = kern[k + rad];
                    const float *p = src + 3 * (sy * TEX + sx);
                    s0 += p[0] * kw;
                    s1 += p[1] * kw;
                    s2 += p[2] * kw;
                    w += kw;
                }
                float *d = dst + 3 * (y * TEX + x);
                d[0] = s0 / w;
                d[1] = s1 / w;
                d[2] = s2 / w;
            }
        }
    }
    for (int i = 0; i < TEX * TEX * 3; i++) out[i] = (uint8_t)(rgb[i] * 255.0f + 0.5f);
}

static void load_texture(uint32_t *tex, const uint8_t *rgb)
{
    for (int i = 0; i < TEX * TEX; i++) {
        const uint8_t *p = rgb + 3 * i;
        tex[i] = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
    }
}

/* ---- fluid ------------------------------------------------------------------------------------- */

static void fluid_init(fluid_t *f)
{
    memset(f, 0, sizeof(*f));
    const int N = FLUID_N;
    f->cpq = N / (2.0f * EXT);
    for (int i = 0; i < N; i++) f->qc[i] = ((i + 0.5f) / N * 2.0f - 1.0f) * EXT;
    for (int j = 0; j < N; j++) {
        for (int i = 0; i < N; i++) {
            f->solid[j * N + i] = i == 0 || j == 0 || i == N - 1 || j == N - 1 ||
                                  sqrtf(f->qc[i] * f->qc[i] + f->qc[j] * f->qc[j]) > WALL;
        }
    }
    for (int k = 0; k < FLUID_S; k++) {
        if (f->solid[k]) {
            const int i = k % N, j = k / N;
            if (i > 0 && j > 0 && i < N - 1 && j < N - 1 &&
                (!f->solid[k - 1] || !f->solid[k + 1] || !f->solid[k - N] || !f->solid[k + N])) {
                f->rim[f->nrim++] = (uint16_t)k;
            }
            continue;
        }
        f->fi[f->nfluid] = (uint8_t)(k % N);
        f->fj[f->nfluid] = (uint8_t)(k / N);
        f->fluid[f->nfluid++] = (uint16_t)k;
        f->nf[k] = !f->solid[k - 1] + !f->solid[k + 1] + !f->solid[k - N] + !f->solid[k + N];
        const int c = ((k % N) + (k / N)) & 1;
        f->color[c][f->ncolor[c]++] = (uint16_t)k;
    }
}

static inline float fl_sample(const float *g, float x, float y)
{
    const int N = FLUID_N;
    x = fminf(N - 1.501f, fmaxf(0.5f, x));
    y = fminf(N - 1.501f, fmaxf(0.5f, y));
    const int i = (int)x, j = (int)y, k = j * N + i;
    const float s = x - i, t = y - j;
    return (g[k] * (1 - s) + g[k + 1] * s) * (1 - t) + (g[k + N] * (1 - s) + g[k + N + 1] * s) * t;
}

/* Runs job(0) and job(1) on both cores when a parallel runner is set; each job takes half a list. */
static void run2(const fluid_t *f, void (*job)(int index, void *arg), void *arg)
{
    if (f->par) {
        f->par(2, job, arg);
    } else {
        job(0, arg);
        job(1, arg);
    }
}

static inline void half(int n, int index, int *a, int *b)
{
    *a = index ? n / 2 : 0;
    *b = index ? n : n / 2;
}

/* Semi-Lagrangian advection of dst from src over fluid cells [a, b), with backtraces kept inside the wall. */
static void fl_advect(fluid_t *f, float *dst, const float *src, float dt, int a, int b)
{
    const int N = FLUID_N;
    const float lim = WALL * f->cpq - 0.6f, c = N / 2.0f;
    for (int n = a; n < b; n++) {
        const int k = f->fluid[n];
        float x = f->fi[n] - dt * f->u0[k], y = f->fj[n] - dt * f->v0[k];
        const float dx = x + 0.5f - c, dy = y + 0.5f - c, r2 = dx * dx + dy * dy;
        if (r2 > lim * lim) {
            const float sc = lim / sqrtf(r2);
            x = c - 0.5f + dx * sc;
            y = c - 0.5f + dy * sc;
        }
        dst[k] = fl_sample(src, x, y);
    }
}

static void fl_fill_rim(const fluid_t *f, float *g)
{
    const int N = FLUID_N;
    for (int n = 0; n < f->nrim; n++) {
        const int k = f->rim[n];
        float s = 0;
        int c = 0;
        if (!f->solid[k - 1]) { s += g[k - 1]; c++; }
        if (!f->solid[k + 1]) { s += g[k + 1]; c++; }
        if (!f->solid[k - N]) { s += g[k - N]; c++; }
        if (!f->solid[k + N]) { s += g[k + N]; c++; }
        g[k] = s / c;
    }
}

typedef struct {
    fluid_t *f;
    int pass;  /* project: 0 divergence, 1 even cells, 2 odd cells, 3 gradient */
    float dt;
    const void *opts;
} fjob_t;

static const float INV_NF[5] = { 0.0f, 1.0f, 0.5f, 1.0f / 3, 0.25f };

static void project_job(int index, void *arg)
{
    const fjob_t *jb = arg;
    fluid_t *f = jb->f;
    const int N = FLUID_N;
    const uint8_t *sd = f->solid;
    float *u = f->u, *v = f->v, *p = f->p, *dv = f->div;
    int a, b;
    if (jb->pass == 1 || jb->pass == 2) {
        /* red-black Gauss-Seidel: neighbours have the other colour; solid cells keep p = 0 */
        const uint16_t *list = f->color[jb->pass - 1];
        half(f->ncolor[jb->pass - 1], index, &a, &b);
        for (int n = a; n < b; n++) {
            const int k = list[n];
            p[k] = (p[k - 1] + p[k + 1] + p[k - N] + p[k + N] - dv[k]) * INV_NF[f->nf[k]];
        }
        return;
    }
    half(f->nfluid, index, &a, &b);
    if (jb->pass == 0) {
        for (int n = a; n < b; n++) {
            const int k = f->fluid[n];
            dv[k] = 0.5f * ((sd[k + 1] ? 0 : u[k + 1]) - (sd[k - 1] ? 0 : u[k - 1]) +
                            (sd[k + N] ? 0 : v[k + N]) - (sd[k - N] ? 0 : v[k - N]));
            p[k] = 0;
        }
    } else {
        for (int n = a; n < b; n++) {
            const int k = f->fluid[n];
            const float pc = p[k];
            u[k] -= 0.5f * ((sd[k + 1] ? pc : p[k + 1]) - (sd[k - 1] ? pc : p[k - 1]));
            v[k] -= 0.5f * ((sd[k + N] ? pc : p[k + N]) - (sd[k - N] ? pc : p[k - N]));
        }
    }
}

static void fl_project(fluid_t *f, int iters)
{
    fjob_t jb = { .f = f, .pass = 0 };
    run2(f, project_job, &jb);
    for (int it = 0; it < iters; it++) {
        jb.pass = 1;
        run2(f, project_job, &jb);
        jb.pass = 2;
        run2(f, project_job, &jb);
    }
    jb.pass = 3;
    run2(f, project_job, &jb);
}

/* Adds a gaussian jet of velocity (q/s) centred at q position (x, y). */
static void fl_splat(fluid_t *f, float x, float y, float vx, float vy, float radius)
{
    const int N = FLUID_N;
    const float ci = (x / EXT * 0.5f + 0.5f) * N - 0.5f, cj = (y / EXT * 0.5f + 0.5f) * N - 0.5f;
    const float rc = radius * f->cpq, reach = ceilf(rc * 2.2f);
    const int j0 = (int)fmaxf(1, floorf(cj - reach)), j1 = (int)fminf(N - 2, ceilf(cj + reach));
    const int i0 = (int)fmaxf(1, floorf(ci - reach)), i1 = (int)fminf(N - 2, ceilf(ci + reach));
    for (int j = j0; j <= j1; j++) {
        for (int i = i0; i <= i1; i++) {
            const int k = j * N + i;
            if (f->solid[k]) continue;
            const float w = expf(-((i - ci) * (i - ci) + (j - cj) * (j - cj)) / (rc * rc));
            f->u[k] += vx * f->cpq * w;
            f->v[k] += vy * f->cpq * w;
        }
    }
}

typedef struct { float damping, vorticity, swirl, restore; int iters; } step_opts_t;

static void curl_job(int index, void *arg)
{
    fluid_t *f = ((const fjob_t *)arg)->f;
    const int N = FLUID_N;
    int a, b;
    half(f->nfluid, index, &a, &b);
    for (int n = a; n < b; n++) {
        const int k = f->fluid[n];
        f->curl[k] = 0.5f * ((f->v[k + 1] - f->v[k - 1]) - (f->u[k + N] - f->u[k - N]));
    }
}

static void force_job(int index, void *arg)
{
    const fjob_t *jb = arg;
    fluid_t *f = jb->f;
    const step_opts_t *o = jb->opts;
    const int N = FLUID_N;
    const float dt = jb->dt, maxV = 7 * f->cpq, damp = expf(-dt * o->damping), sw = o->swirl * f->cpq;
    float *u = f->u, *v = f->v, *cu = f->curl;
    int a, b;
    half(f->nfluid, index, &a, &b);
    for (int n = a; n < b; n++) {
        const int k = f->fluid[n], i = f->fi[n], j = f->fj[n];
        float fx = 0, fy = 0;
        if (o->vorticity > 0 && f->nf[k] == 4) {
            const float gx = 0.5f * (fabsf(cu[k + 1]) - fabsf(cu[k - 1]));
            const float gy = 0.5f * (fabsf(cu[k + N]) - fabsf(cu[k - N]));
            const float len = sqrtf(gx * gx + gy * gy) + 1e-5f;
            fx += o->vorticity * (gy / len) * cu[k];
            fy -= o->vorticity * (gx / len) * cu[k];
        }
        if (sw != 0) {
            fx -= f->qc[j] * sw;
            fy += f->qc[i] * sw;
        }
        float nu = (u[k] + fx * dt) * damp, nv = (v[k] + fy * dt) * damp;
        const float sp2 = nu * nu + nv * nv;
        if (sp2 > maxV * maxV) {
            const float sc = maxV / sqrtf(sp2);
            nu *= sc;
            nv *= sc;
        }
        u[k] = nu;
        v[k] = nv;
    }
}

static void advect_velocity_job(int index, void *arg)
{
    const fjob_t *jb = arg;
    fluid_t *f = jb->f;
    int a, b;
    half(f->nfluid, index, &a, &b);
    fl_advect(f, f->u, f->u0, jb->dt, a, b);
    fl_advect(f, f->v, f->v0, jb->dt, a, b);
}

/* displacement map D: the colour shown at x came from x + D(x); advect it and add this step's motion */
static void advect_displacement_job(int index, void *arg)
{
    const fjob_t *jb = arg;
    fluid_t *f = jb->f;
    const step_opts_t *o = jb->opts;
    const float relax = expf(-jb->dt * o->restore), toQ = jb->dt / f->cpq;
    int a, b;
    half(f->nfluid, index, &a, &b);
    fl_advect(f, f->mx, f->m0, jb->dt, a, b);
    fl_advect(f, f->my, f->m1, jb->dt, a, b);
    for (int n = a; n < b; n++) {
        const int k = f->fluid[n];
        f->mx[k] = fmaxf(-1.6f, fminf(1.6f, (f->mx[k] - f->u[k] * toQ) * relax));
        f->my[k] = fmaxf(-1.6f, fminf(1.6f, (f->my[k] - f->v[k] * toQ) * relax));
    }
}

static void fl_step(fluid_t *f, float dt, const step_opts_t *o)
{
    fjob_t jb = { .f = f, .dt = dt, .opts = o };
    if (o->vorticity > 0) run2(f, curl_job, &jb);
    run2(f, force_job, &jb);
    fl_project(f, o->iters);
    memcpy(f->u0, f->u, sizeof(f->u0));
    memcpy(f->v0, f->v, sizeof(f->v0));
    run2(f, advect_velocity_job, &jb);
    fl_project(f, o->iters);
    memcpy(f->u0, f->u, sizeof(f->u0));
    memcpy(f->v0, f->v, sizeof(f->v0));
    memcpy(f->m0, f->mx, sizeof(f->m0));
    memcpy(f->m1, f->my, sizeof(f->m1));
    fl_fill_rim(f, f->m0);
    fl_fill_rim(f, f->m1);
    run2(f, advect_displacement_job, &jb);
    fl_fill_rim(f, f->mx);
    fl_fill_rim(f, f->my);
}

/* Linear, clamp-to-edge lookup of the displacement texture at texture coordinate (s, t). */
static inline void disp_at(const fluid_t *f, float s, float t, float *dx, float *dy)
{
    const int N = FLUID_N;
    float x = s * N - 0.5f, y = t * N - 0.5f;
    x = fminf(N - 1.0f, fmaxf(0.0f, x));
    y = fminf(N - 1.0f, fmaxf(0.0f, y));
    int i = (int)x, j = (int)y;
    if (i > N - 2) i = N - 2;
    if (j > N - 2) j = N - 2;
    const float a = x - i, b = y - j;
    const int k = j * N + i;
    *dx = (f->mx[k] * (1 - a) + f->mx[k + 1] * a) * (1 - b) + (f->mx[k + N] * (1 - a) + f->mx[k + N + 1] * a) * b;
    *dy = (f->my[k] * (1 - a) + f->my[k + 1] * a) * (1 - b) + (f->my[k + N] * (1 - a) + f->my[k + N + 1] * a) * b;
}

/* ---- animation --------------------------------------------------------------------------------- */

static inline float ease(float v, float target, float dt, float tau)
{
    return v + (target - v) * (1.0f - expf(-dt / tau));
}

/* A jet enters from a random point on the wall and shoots across the ball. */
static void jet(orb_t *o, float strength)
{
    const float a = rnd(o) * 2 * PI_F;
    const float ox = cosf(a) * 0.8f, oy = sinf(a) * 0.8f;
    const float aim = a + PI_F + (rnd(o) - 0.5f) * 1.3f;
    const float sp = strength * o->prm.kick;
    fl_splat(o->fl, ox, oy, cosf(aim) * sp, sinf(aim) * sp, 0.2f);
}

static float speech_env(orb_t *o, float t, float kick_scale)
{
    if (t > o->pause_until) {
        o->phrase_end = t + 1.2f + rnd(o) * 2.2f;
        o->pause_until = o->phrase_end + 0.25f + rnd(o) * 0.6f;
        o->next_syl = t;
    }
    if (t < o->phrase_end && t >= o->next_syl) {
        const float amp = 0.4f + rnd(o) * 0.6f, dur = 0.1f + rnd(o) * 0.16f;
        if (o->nsyl < (int)(sizeof(o->syl) / sizeof(o->syl[0]))) o->syl[o->nsyl++] = (syllable_t){ t, dur, amp };
        o->next_syl = t + dur * (0.8f + rnd(o) * 0.7f);
        if (amp > 0.5f) jet(o, (2.2f + 3.0f * amp) * kick_scale);
    }
    float e = 0;
    int keep = 0;
    for (int i = 0; i < o->nsyl; i++) {
        const syllable_t s = o->syl[i];
        if (t - s.t0 >= s.dur) continue;
        o->syl[keep++] = s;
        e = fmaxf(e, s.amp * sinf(PI_F * (t - s.t0) / s.dur));
    }
    o->nsyl = keep;
    return e;
}

/* Fires a jet at each syllable-like rise of a measured level, like the synthetic envelope does. */
static void level_jets(orb_t *o, float level, float kick_scale)
{
    if (o->armed) {
        if (level > 0.30f && level - o->valley > 0.14f && o->now - o->last_jet > 0.1f) {
            jet(o, (2.2f + 3.0f * level) * kick_scale);
            o->armed = false;
            o->peak = level;
            o->last_jet = o->now;
        }
        o->valley = fminf(o->valley, level);
    } else {
        o->peak = fmaxf(o->peak, level);
        if (level < o->peak - 0.14f) {
            o->armed = true;
            o->valley = level;
        }
    }
}

static void geometry_prepare(orb_t *o, float radius);

static const struct {
    float time, yaw, pitch, roll, peek;
} IDLE_LOOK[] = {
    {0.00f,  0.00f,  0.00f,  0.00f, 0},
    {0.40f,  0.00f,  0.00f,  0.00f, 0},
    {1.00f, -0.40f,  0.04f,  0.05f, 0},
    {1.30f, -0.36f,  0.02f,  0.03f, 0},
    {1.98f,  0.45f,  0.00f, -0.05f, 0},
    {2.30f,  0.40f,  0.02f, -0.04f, 0},
    {2.94f,  0.06f,  0.28f,  0.03f, 0},
    {3.18f,  0.03f,  0.24f,  0.02f, 0},
    {3.70f, -0.09f, -0.23f, -0.02f, 0},
    {3.88f, -0.05f, -0.19f, -0.01f, 0},
    {4.24f,  0.20f,  0.05f,  0.16f, 1},
    {4.62f,  0.18f,  0.04f,  0.14f, 1},
    {4.96f,  0.00f,  0.00f,  0.00f, 0},
};

static void update_idle_look(orb_t *o, float dt, orb_mode_t mode)
{
    const bool looking = o->look_enabled && mode == ORB_IDLE;
    o->eye_opacity = ease(o->eye_opacity, looking ? 1 : 0, dt, looking ? 0.13f : 0.08f);
    if (!looking) {
        o->yaw = ease(o->yaw, 0, dt, 0.13f);
        o->pitch = ease(o->pitch, 0, dt, 0.13f);
        o->roll = ease(o->roll, 0, dt, 0.13f);
        o->peek = ease(o->peek, 0, dt, 0.13f);
        return;
    }
    const unsigned end = sizeof(IDLE_LOOK) / sizeof(*IDLE_LOOK) - 1;
    o->look_age = fminf(o->look_age + dt, IDLE_LOOK[end].time);
    unsigned i = 1;
    while (i < end && o->look_age > IDLE_LOOK[i].time) i++;
    const float t = smoothstep(IDLE_LOOK[i-1].time, IDLE_LOOK[i].time, o->look_age);
    const float mirror = o->look_mirrored ? -1.0f : 1.0f;
    o->yaw = mirror * (IDLE_LOOK[i-1].yaw * (1-t) + IDLE_LOOK[i].yaw * t);
    o->pitch = IDLE_LOOK[i-1].pitch * (1-t) + IDLE_LOOK[i].pitch * t;
    o->roll = mirror * (IDLE_LOOK[i-1].roll * (1-t) + IDLE_LOOK[i].roll * t);
    o->peek = IDLE_LOOK[i-1].peek * (1-t) + IDLE_LOOK[i].peek * t;
}

static orb_vec_t turn_head(orb_vec_t n, float sy, float cy, float sp, float cp, float sr, float cr)
{
    const float x = cy*n.x + sy*n.z, z = -sy*n.x + cy*n.z;
    const float y = cp*n.y + sp*z;
    return (orb_vec_t){cr*x - sr*y, sr*x + cr*y, -sp*n.y + cp*z};
}

static orb_vec_t head_point(const orb_t *o, orb_vec_t n)
{
    return (orb_vec_t){o->head_x.x*n.x + o->head_y.x*n.y + o->head_z.x*n.z,
                       o->head_x.y*n.x + o->head_y.y*n.y + o->head_z.y*n.z,
                       o->head_x.z*n.x + o->head_y.z*n.y + o->head_z.z*n.z};
}

static void prepare_idle_look(orb_t *o)
{
    if (o->eye_opacity < 0.004f) return;
    const float sy = sinf(o->yaw), cy = cosf(o->yaw);
    const float sp = sinf(o->pitch), cp = cosf(o->pitch);
    const float sr = sinf(o->roll), cr = cosf(o->roll);
    o->head_x = turn_head((orb_vec_t){1,0,0}, sy,cy,sp,cp,sr,cr);
    o->head_y = turn_head((orb_vec_t){0,1,0}, sy,cy,sp,cp,sr,cr);
    o->head_z = turn_head((orb_vec_t){0,0,1}, sy,cy,sp,cp,sr,cr);
    const float radius = 1 / o->scale;
    const float open = smoothstep(0.00f, 0.32f, o->look_age);
    for (int i = 0; i < 2; i++) {
        const bool squints = i == (o->look_mirrored ? 0 : 1);
        const float widen = squints ? 0 : o->peek;
        const float openness = open * (squints ? 1 - 0.86f*o->peek : 1 + 0.24f*o->peek);
        const float width = 0.134f * (1 + 0.12f*widen) * radius;
        const float height = (0.023f + 0.152f*openness) * radius;
        const float x = i ? 0.252f : -0.252f, y = 0.152f;
        const float z = sqrtf(1 - x*x - y*y);
        const float horizontal = sqrtf(x*x + z*z);
        const orb_vec_t center = head_point(o, (orb_vec_t){x,y,z});
        const orb_vec_t u = head_point(o, (orb_vec_t){z/horizontal,0,-x/horizontal});
        const orb_vec_t v = head_point(o, (orb_vec_t){-x*y/horizontal,horizontal,-y*z/horizontal});
        eye_t *eye = &o->eyes[i];
        eye->x = ORB_SIZE * 0.5f + radius*center.x;
        eye->y = ORB_SIZE * 0.5f - radius*center.y;
        const float ax = width*u.x, ay = -width*u.y;
        const float bx = height*v.x, by = -height*v.y;
        const float determinant = ax*by - ay*bx;
        eye->ux = by/determinant;
        eye->uy = -bx/determinant;
        eye->glint = smoothstep(0.23f, 0.72f, openness);
        eye->vx = -ay/determinant;
        eye->vy = ax/determinant;
        const float reach_x = fabsf(ax) + fabsf(bx) + 2;
        const float reach_y = fabsf(ay) + fabsf(by) + 2;
        eye->left = (int)floorf(eye->x - reach_x);
        eye->right = (int)ceilf(eye->x + reach_x);
        eye->top = (int)floorf(eye->y - reach_y);
        eye->bottom = (int)ceilf(eye->y + reach_y);
    }
}

void orb_update(orb_t *o, float dt, orb_mode_t mode, float level)
{
    dt = fminf(dt, 0.10f);
    update_idle_look(o, dt, mode);
    const float tint_blend = 1-expf(-dt/0.22f);
    for (int i=0; i<3; i++) o->tint[i] += (o->tint_target[i]-o->tint[i])*tint_blend;
    o->tint_amount += (o->tint_amount_target-o->tint_amount)*tint_blend;
    memcpy(o->previous_lo, o->span_lo, sizeof o->span_lo);
    memcpy(o->previous_hi, o->span_hi, sizeof o->span_hi);
    o->now += dt;
    o->size += (o->size_target-o->size)*tint_blend;
    o->heartbeat += (o->heartbeat_target-o->heartbeat)*tint_blend;
#ifdef SAYCRAFT_ORB_BENCH
    o->aperture += (o->aperture_target-o->aperture)*(1-expf(-dt/0.12f));
#endif
    const float phase = o->now*2*PI_F*1.05f;
    const float beat = o->heartbeat*(0.7f*sinf(phase)+0.3f*sinf(2*phase));
    const float radius = fminf(o->prm.radius, o->size+beat);
    if (fabsf(radius-o->radius) > 0.0001f) geometry_prepare(o, radius);
    const bool talking = mode == ORB_LISTEN || mode == ORB_SPEAK;
    const float kick_scale = 0.85f;
    float target = 0;
    if (talking) {
        if (level < 0) {
            target = speech_env(o, o->now, kick_scale);
        } else {
            target = fminf(level, 1.0f);
            level_jets(o, target, kick_scale);
        }
        target *= 0.9f;
    } else {
        o->armed = true;
        o->valley = 0;
        o->peak = 0;
        if (mode == ORB_THINK) target = 0.1f;
    }
    o->audio = ease(o->audio, target, dt, target > o->audio ? 0.05f : 0.22f);
    o->stir = ease(o->stir, talking ? 1 : 0, dt, talking ? 0.3f : 1.2f);
    o->swirl = ease(o->swirl, mode == ORB_THINK ? 1 : 0, dt, 0.45f);
    o->ring = ease(o->ring, talking ? 0.35f + o->audio : 0, dt, 0.14f);
    o->pulse = ease(o->pulse, talking ? o->audio : 0, dt, 0.09f);
    const float flow = o->prm.flow, chaos = o->prm.chaos;
    o->flow_phase += dt * (0.1f * flow + 0.45f * o->audio + 0.12f * o->swirl);
    o->warp_phase += dt * (0.3f * flow + 2.2f * o->audio + 0.4f * o->swirl);
    o->ring_phase += dt * (0.8f + 3.0f * o->audio + 1.2f * o->swirl);
    o->pulse_phase += dt * (0.2f + 0.9f * o->audio);
    /* faint convection keeps the colour moving even in silence */
    if (o->now > o->idle_next) {
        o->idle_next = o->now + 0.6f + rnd(o) * 0.7f;
        const float a = rnd(o) * 2 * PI_F, r0 = rnd(o) * 0.6f, sp = 0.35f * flow;
        const float vx = (rnd(o) - 0.5f) * 2 * sp, vy = (rnd(o) - 0.5f) * 2 * sp;
        fl_splat(o->fl, cosf(a) * r0, sinf(a) * r0, vx, vy, 0.32f);
    }
    if (o->stir > 0.05f && rnd(o) < dt * 10 * chaos * o->stir) {
        const float a = rnd(o) * 2 * PI_F, r0 = rnd(o) * 0.7f, sp = (0.6f + o->audio * 1.6f) * chaos;
        const float vx = (rnd(o) - 0.5f) * 2 * sp, vy = (rnd(o) - 0.5f) * 2 * sp;
        fl_splat(o->fl, cosf(a) * r0, sinf(a) * r0, vx, vy, 0.12f);
    }
    const step_opts_t opts = {
        .damping = 0.4f + (1 - o->stir) * 1.3f,
        .vorticity = (3 + 26 * o->stir) * chaos,
        .swirl = 1.2f * o->swirl,
        .restore = (0.2f + (1 - o->stir) * 0.9f) * o->prm.restore,
        .iters = 8,
    };
    fl_step(o->fl, fminf(dt, 1.0f / 30.0f), &opts);
}

void orb_set_parallel(orb_t *o, void (*parallel)(int count, void (*job)(int index, void *arg), void *arg))
{
    o->parallel = parallel;
    o->fl->par = parallel;
}

void orb_tap(orb_t *o, int x, int y)
{
    const float cx = (x + 0.5f - ORB_SIZE / 2) * o->scale, cy = (ORB_SIZE / 2 - (y + 0.5f)) * o->scale;
    const float l = sqrtf(cx * cx + cy * cy);
    if (l >= 1 || l < 1e-3f) return;
    const float sp = 3.2f * o->prm.kick;
    fl_splat(o->fl, cx, cy, -cx / l * sp, -cy / l * sp, 0.22f);
}

/* ---- control grid ------------------------------------------------------------------------------ */

static inline float node_cx(const orb_t *o, int gx) { return (gx * ORB_GRID_STEP + 0.5f - ORB_SIZE / 2) * o->scale; }
static inline float node_cy(const orb_t *o, int gy) { return (ORB_SIZE / 2 - (gy * ORB_GRID_STEP + 0.5f)) * o->scale; }

/* Pass 1: the glass lens and the fluid displacement of each node in use. */
static void base_job(int gy, void *arg)
{
    orb_t *o = arg;
    const float cy = node_cy(o, gy);
    const float turn = o->swirl * (0.12f + 0.10f * sinf(o->ring_phase));
    for (int gx = 0; gx < ORB_GRID; gx++) {
        const int n = gy * ORB_GRID + gx;
        if (!o->state[n]) continue;
        const float cx = node_cx(o, gx), lens = o->lens[n];
        float x = cx, y = cy;
        if (o->eye_opacity >= 0.004f) {
            const float z = sqrtf(fmaxf(0, 1 - x*x - y*y));
            x = cx*o->head_x.x + cy*o->head_x.y + z*o->head_x.z;
            y = cx*o->head_y.x + cy*o->head_y.y + z*o->head_y.z;
        }
        float dx, dy;
        disp_at(o->fl, x / (2 * EXT) + 0.5f, y / (2 * EXT) + 0.5f, &dx, &dy);
        o->base[2 * n] = (x - y * turn) * lens + 0.5f + dx * DISP_GAIN;
        o->base[2 * n + 1] = (y + x * turn) * lens + 0.5f + dy * DISP_GAIN;
    }
}

/* Pass 2: the slow domain-warped drift, on every other node; it varies over tens of pixels. */
static void warp_job(int cj, void *arg)
{
    orb_t *o = arg;
    const float w = o->warp_phase;
    const int gy = 2 * cj < ORB_GRID ? 2 * cj : ORB_GRID - 1;
    for (int ci = 0; ci < COARSE; ci++) {
        const int gx = 2 * ci < ORB_GRID ? 2 * ci : ORB_GRID - 1, n = gy * ORB_GRID + gx;
        float *out = o->warp + WARP_N * (cj * COARSE + ci);
        if (!o->state[n]) {
            memset(out, 0, sizeof(float) * WARP_N);
            continue;
        }
        /* the simplex drift spans about one period across the ball, so it interpolates exactly enough */
        const float cx = node_cx(o, gx) * 0.65f, cy = node_cy(o, gy) * 0.65f;
        out[3] = snoise(cx, cy, o->flow_phase);
        out[4] = snoise(cx + 54, cy + 54, o->flow_phase * 1.3f);
        const float f0x = o->base[2 * n] * 3, f0y = o->base[2 * n + 1] * 3;
        const float qx = fbm(f0x, f0y + w * 0.05f), qy = fbm(f0x + 5.2f, f0y + 1.3f);
        const float rx = fbm(f0x + 1.7f * qx + 1.7f + 0.15f * w, f0y + 1.7f * qy + 9.2f + 0.15f * w);
        const float ry = fbm(f0x + 1.7f * qx + 8.3f - 0.12f * w, f0y + 1.7f * qy + 2.8f - 0.12f * w);
        const float fv = fbm(f0x + 2 * rx, f0y + 2 * ry);
        out[0] = (rx - 0.5f) * 0.28f;
        out[1] = (ry - 0.5f) * 0.28f;
        out[2] = (fv - 0.5f) * 0.45f;
    }
}

/* Pass 3: interpolated warp, the flowing simplex drift and the rim light of each drawn node. */
static void node_job(int gy, void *arg)
{
    orb_t *o = arg;
    const float cy = node_cy(o, gy);
    const int cj0 = gy / 2, cj1 = (gy + 1) / 2 < COARSE ? (gy + 1) / 2 : COARSE - 1;
    const float amp = 0.11f + 0.05f * o->audio;
    for (int gx = 0; gx < ORB_GRID; gx++) {
        const int n = gy * ORB_GRID + gx;
        node_t *out = &o->grid[n];
        if (o->state[n] != 2) {
            *out = (node_t){ 0 };
            continue;
        }
        const int ci0 = gx / 2, ci1 = (gx + 1) / 2 < COARSE ? (gx + 1) / 2 : COARSE - 1;
        const float *w00 = o->warp + WARP_N * (cj0 * COARSE + ci0), *w01 = o->warp + WARP_N * (cj0 * COARSE + ci1);
        const float *w10 = o->warp + WARP_N * (cj1 * COARSE + ci0), *w11 = o->warp + WARP_N * (cj1 * COARSE + ci1);
        const float ax = 0.25f * (w00[0] + w01[0] + w10[0] + w11[0]);
        const float ay = 0.25f * (w00[1] + w01[1] + w10[1] + w11[1]);
        const float fq = 0.25f * (w00[2] + w01[2] + w10[2] + w11[2]);
        const float cx = node_cx(o, gx);
        float u = o->base[2 * n] + ax + cx * fq;
        float v = o->base[2 * n + 1] + ay + cy * fq;
        u += 0.25f * (w00[3] + w01[3] + w10[3] + w11[3]) * amp;
        v += 0.25f * (w00[4] + w01[4] + w10[4] + w11[4]) * amp;
        out->tx = (int32_t)((u * TEX - 0.5f) * (1 << FIX));
        out->ty = (int32_t)(((1 - v) * TEX - 0.5f) * (1 << FIX));
        /* light that sweeps around the rim and ripples outward while someone talks */
        float add = 0;
        if (o->ring > 1e-3f) {
            const float rr = sqrtf(cx * cx + cy * cy);
            const float c = cosf(o->angle[n] - o->ring_phase) * 0.5f + 0.5f, c2 = c * c;
            const float sweep = c2 * c2 * c;
            const float band = smoothstep(0.35f, 0.92f, rr) * (1 - smoothstep(0.92f, 1, rr));
            add += sweep * band * o->ring * 0.42f;
        }
        if (o->pulse > 1e-3f) {
            const float rr = sqrtf(cx * cx + cy * cy);
            const float pd = fract(rr * 1.1f - o->pulse_phase);
            const float pl = smoothstep(0, 0.7f, pd) - smoothstep(0.7f, 1, pd);
            add += pl * pl * o->pulse * 0.24f;
        }
        out->add = (int32_t)(add * 255 * 256);
    }
}

static void run_rows(orb_t *o, int count, void (*job)(int index, void *arg))
{
    if (o->parallel) {
        o->parallel(count, job, o);
    } else {
        for (int i = 0; i < count; i++) job(i, o);
    }
}

static inline uint32_t lerp_px(uint32_t a, uint32_t b, uint32_t f)
{
    const uint32_t rb = ((a & 0xFF00FF) * (256 - f) + (b & 0xFF00FF) * f) >> 8;
    const uint32_t g = ((a & 0x00FF00) * (256 - f) + (b & 0x00FF00) * f) >> 8;
    return (rb & 0xFF00FF) | (g & 0x00FF00);
}

/* Index into the mirrored texture: period 2*TEX, the second half reversed. */
#define MIRROR(i) ((i) ^ (((i) >> TEX_LOG2) * (2 * TEX - 1)))

/* Bilinear lookup of the mirrored texture at texel coordinates (FIX fractional bits). */
static inline uint32_t sample(const uint32_t *tex, int32_t tx, int32_t ty)
{
    const int ux = (tx >> FIX) & (2 * TEX - 1), uy = (ty >> FIX) & (2 * TEX - 1);
    const uint32_t fxw = (uint32_t)(tx >> (FIX - 8)) & 255, fyw = (uint32_t)(ty >> (FIX - 8)) & 255;
    const int ix = MIRROR(ux), ix1 = MIRROR((ux + 1) & (2 * TEX - 1));
    const uint32_t *row0 = tex + (MIRROR(uy) << TEX_LOG2);
    const uint32_t *row1 = tex + (MIRROR((uy + 1) & (2 * TEX - 1)) << TEX_LOG2);
    return lerp_px(lerp_px(row0[ix], row0[ix1], fxw), lerp_px(row1[ix], row1[ix1], fxw), fyw);
}

/* Pass 4: the shaded colour of each colour-grid node near the ball, from the interpolated warp. */
static void color_job(int cj, void *arg)
{
    orb_t *o = arg;
    cnode_t *out = o->cgrid + cj * CGRID;
    const int y = cj << CSHIFT;
#if CSHIFT == ORB_GRID_SHIFT
    const node_t *row = o->grid + cj * ORB_GRID;
#else
    int gy = y >> ORB_GRID_SHIFT, fy = y & (ORB_GRID_STEP - 1);
    if (gy >= ORB_GRID - 1) {
        gy = ORB_GRID - 2;
        fy = ORB_GRID_STEP;
    }
    const node_t *r0 = o->grid + gy * ORB_GRID, *r1 = r0 + ORB_GRID;
#endif
    const float reach = ORB_SIZE / 2 * o->radius + 2 * CSTEP, dy = y - ORB_SIZE / 2;
    for (int ci = 0; ci < CGRID; ci++) {
        const int x = ci << CSHIFT;
        const float dx = x - ORB_SIZE / 2;
        if (dx * dx + dy * dy > reach * reach) {
            out[ci] = (cnode_t){ 0 };
            continue;
        }
#if CSHIFT == ORB_GRID_SHIFT
        const int32_t tx = row[ci].tx, ty = row[ci].ty, ad = row[ci].add;
#else
        int gx = x >> ORB_GRID_SHIFT, fx = x & (ORB_GRID_STEP - 1);
        if (gx >= ORB_GRID - 1) {
            gx = ORB_GRID - 2;
            fx = ORB_GRID_STEP;
        }
        const node_t *a = r0 + gx, *b = r1 + gx;
        const int w00 = (ORB_GRID_STEP - fx) * (ORB_GRID_STEP - fy), w10 = fx * (ORB_GRID_STEP - fy);
        const int w01 = (ORB_GRID_STEP - fx) * fy, w11 = fx * fy;
        const int sh = 2 * ORB_GRID_SHIFT;
        const int32_t tx = (int32_t)(((int64_t)a->tx * w00 + (int64_t)a[1].tx * w10 + (int64_t)b->tx * w01 + (int64_t)b[1].tx * w11) >> sh);
        const int32_t ty = (int32_t)(((int64_t)a->ty * w00 + (int64_t)a[1].ty * w10 + (int64_t)b->ty * w01 + (int64_t)b[1].ty * w11) >> sh);
        const int32_t ad = (a->add * w00 + a[1].add * w10 + b->add * w01 + b[1].add * w11) >> sh;
#endif
        const uint32_t c = sample(o->tex, tx, ty);
        const int add = ad > 0 ? ad : 0; /* 0..255 scaled by 256 */
        int r = (int)(c & 255) << 8, g = (int)((c >> 8) & 255) << 8, bl = (int)((c >> 16) & 255) << 8;
        r = r + add > (255 << 8) ? 255 << 8 : r + add;
        g = g + add > (255 << 8) ? 255 << 8 : g + add;
        bl = bl + add > (255 << 8) ? 255 << 8 : bl + add;
        if (o->tint_amount > 0.001f) {
            const float light = (r+g+bl)/3.0f;
            const float keep = 1-o->tint_amount;
            r = (int)fminf(255<<8, r*keep+light*o->tint[0]*o->tint_amount);
            g = (int)fminf(255<<8, g*keep+light*o->tint[1]*o->tint_amount);
            bl = (int)fminf(255<<8, bl*keep+light*o->tint[2]*o->tint_amount);
        }
        out[ci] = (cnode_t){ (int16_t)(r >> (8 - CFRAC)), (int16_t)(g >> (8 - CFRAC)), (int16_t)(bl >> (8 - CFRAC)), 0 };
    }
}

void orb_prepare(orb_t *o)
{
    prepare_idle_look(o);
    run_rows(o, ORB_GRID, base_job);
    run_rows(o, COARSE, warp_job);
    run_rows(o, ORB_GRID, node_job);
    run_rows(o, CGRID, color_job);
}

/* ---- pixels ------------------------------------------------------------------------------------ */


/* Static film grain level 0..GRAIN_LEVELS-1 of a pixel. */
#define GRAIN_LEVELS 8
static inline int grain_level(int x, int y)
{
    uint32_t h = (uint32_t)x * 0x9E3779B1u + (uint32_t)y * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 13;
    return (int)(h >> 29);
}

/* Film grain (overlay blend toward g = 0.5 + (hash - 0.5) * 0.7), the final 1.06 gain and clamping,
 * tabulated per grain level and 0..255 channel value. */
static void build_grade(uint8_t *lut, float grain)
{
    for (int q = 0; q < GRAIN_LEVELS; q++) {
        const float g = 0.5f + (((float)q + 0.5f) / GRAIN_LEVELS - 0.5f) * 0.7f;
        for (int c = 0; c < 256; c++) {
            const float v = c / 255.0f;
            const float ov = v < 0.5f ? 2 * v * g : 1 - 2 * (1 - v) * (1 - g);
            float o = (v + (ov - v) * grain) * 1.06f;
            o = o < 0 ? 0 : (o > 1 ? 1 : o);
            lut[q * 256 + c] = (uint8_t)(o * 255 + 0.5f);
        }
    }
}

/* Byte-swapped RGB565 is GGGBBBBB RRRRRGGG: red at bits 3-7, blue at 8-12, green split. */
static void build_pack(uint8_t *lut5, uint16_t *lutg, const uint8_t *grade)
{
    for (int i = 0; i < GRAIN_LEVELS * 256; i++) {
        const int v = grade[i];
        lut5[i] = (uint8_t)((v * 31 + 127) / 255);
        const int g6 = (v * 63 + 127) / 255;
        lutg[i] = (uint16_t)((g6 >> 3) | (g6 & 7) << 13);
    }
}

static inline uint16_t pack565(int r, int g, int b)
{
    r = r + 4 > 255 ? 255 : r + 4;
    g = g + 2 > 255 ? 255 : g + 2;
    b = b + 4 > 255 ? 255 : b + 4;
    const uint16_t c = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
    return (uint16_t)(c >> 8 | c << 8);
}

static inline int overlay_card_alpha(const orb_overlay_t *ov, int x, int y)
{
    /* rounded rectangle coverage with a one-pixel edge */
    const int lx = x - ov->x, ly = y - ov->y;
    if (lx >= ov->radius && lx < ov->w - ov->radius) return 256;
    if (ly >= ov->radius && ly < ov->h - ov->radius) return 256;
    const float hx = ov->w * 0.5f, hy = ov->h * 0.5f, r = (float)ov->radius;
    const float px = fabsf(x + 0.5f - ov->x - hx) - (hx - r), py = fabsf(y + 0.5f - ov->y - hy) - (hy - r);
    const float ox = fmaxf(px, 0), oy = fmaxf(py, 0);
    const float d = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(px, py), 0) - r;
    const float a = 0.5f - d;
    return a <= 0 ? 0 : (a >= 1 ? 256 : (int)(a * 256));
}

ORB_HOT static void fill_row(const orb_t *o, uint16_t *restrict out, int x1, int y, int x2,
                             uint16_t *restrict paired)
{
    const int lo = o->span_lo[y] > x1 ? o->span_lo[y] : x1;
    const int hi = o->span_hi[y] < x2 ? o->span_hi[y] : x2;
    if (hi <= lo) {
        memset(out, 0, (size_t)(x2 - x1) * 2);
        return;
    }
    if (lo > x1) memset(out, 0, (size_t)(lo - x1) * 2);
    if (hi < x2) memset(out + (hi - x1), 0, (size_t)(x2 - hi) * 2);
    const int cj = y >> CSHIFT, fy = y & (CSTEP - 1);
    const cnode_t *c0 = o->cgrid + cj * CGRID, *c1 = c0 + CGRID;
    const uint8_t *restrict grade = o->grade;
    const uint8_t *restrict lut5 = o->lut5;
    const uint16_t *restrict lutg = o->lutg;
    const int in_lo = o->inner_lo[y], in_hi = o->inner_hi[y];
    const float scale = o->scale, aa = 2.0f * scale, inner = 1 - aa;
    const float cy = (ORB_SIZE / 2 - (y + 0.5f)) * scale;
    const orb_overlay_t ov = o->ov;
    const bool ov_row = ov.opa && y >= ov.y && y < ov.y + ov.h;
    /* channels carry CFRAC + 2 * CSHIFT fractional bits while stepping across a cell */
    const int sh = CFRAC + 2 * CSHIFT;
    int x = lo;
    while (x < hi) {
        const int ci = x >> CSHIFT;
        const int cell_end = (ci + 1) << CSHIFT;
        const int end = cell_end < hi ? cell_end : hi;
        const cnode_t *a0 = c0 + ci, *a1 = c1 + ci;
        const int lr = (a0->r * (CSTEP - fy) + a1->r * fy) << CSHIFT, rr = (a0[1].r * (CSTEP - fy) + a1[1].r * fy) << CSHIFT;
        const int lg = (a0->g * (CSTEP - fy) + a1->g * fy) << CSHIFT, rg = (a0[1].g * (CSTEP - fy) + a1[1].g * fy) << CSHIFT;
        const int lb = (a0->b * (CSTEP - fy) + a1->b * fy) << CSHIFT, rb = (a0[1].b * (CSTEP - fy) + a1[1].b * fy) << CSHIFT;
        const int dr = (rr - lr) >> CSHIFT, dg = (rg - lg) >> CSHIFT, db = (rb - lb) >> CSHIFT;
        const int fx0 = x - (ci << CSHIFT);
        int ar = lr + dr * fx0, ag = lg + dg * fx0, ab = lb + db * fx0;
        const bool fast = x >= in_lo && end <= in_hi && !(ov_row && end > ov.x && x < ov.x + ov.w);
        if (paired) {
            for (; x < end; x += 2, ar += 2 * dr, ag += 2 * dg, ab += 2 * db) {
                const int gq = grain_level(x, y) << 8;
                const uint16_t pixel = (uint16_t)(lut5[gq + ((ar + dr / 2) >> sh)] << 3 |
                                                  lutg[gq + ((ag + dg / 2) >> sh)] |
                                                  lut5[gq + ((ab + db / 2) >> sh)] << 8);
                const int offset = x - x1;
                out[offset] = out[offset + 1] = pixel;
                paired[offset] = paired[offset + 1] = pixel;
            }
            continue;
        }
        if (fast) {
            for (; x < end; x++, ar += dr, ag += dg, ab += db) {
                const int gq = grain_level(x, y) << 8;
                out[x - x1] = (uint16_t)(lut5[gq + (ar >> sh)] << 3 | lutg[gq + (ag >> sh)] | lut5[gq + (ab >> sh)] << 8);
            }
            continue;
        }
        for (; x < end; x++, ar += dr, ag += dg, ab += db) {
            const uint8_t *gl = grade + (grain_level(x, y) << 8);
            int r = gl[ar >> sh], g = gl[ag >> sh], b = gl[ab >> sh];
            if (ov_row && x >= ov.x && x < ov.x + ov.w) {
                int ca = ov.card_opa ? overlay_card_alpha(&ov, x, y) * ov.card_opa >> 8 : 0;
                ca = ca * ov.opa >> 8;
                r -= r * ca >> 8;
                g -= g * ca >> 8;
                b -= b * ca >> 8;
                if (ov.mask) {
                    const int ta = ov.mask[(y - ov.y) * ov.w + (x - ov.x)] * ov.opa >> 8;
                    r += (255 - r) * ta >> 8;
                    g += (255 - g) * ta >> 8;
                    b += (255 - b) * ta >> 8;
                }
            }
            if (x < in_lo || x >= in_hi) {
                const float cx = (x + 0.5f - ORB_SIZE / 2) * scale;
                const float r2 = cx * cx + cy * cy;
                if (r2 > inner * inner) {
                    const int m = (int)((1 - smoothstep(inner, 1, sqrtf(r2))) * 256);
                    r = r * m >> 8;
                    g = g * m >> 8;
                    b = b * m >> 8;
                }
            }
            out[x - x1] = pack565(r, g, b);
        }
    }
}

static void eye_rows(const orb_t *o, uint16_t *out, int x1, int y, int x2, int rows, int stride)
{
    if (o->eye_opacity < 0.004f) return;
    for (int i = 0; i < 2; i++) {
        const eye_t *eye = &o->eyes[i];
        const int top = eye->top > y ? eye->top : y;
        const int bottom = eye->bottom < y+rows ? eye->bottom : y+rows;
        const int left = eye->left > x1 ? eye->left : x1;
        const int right = eye->right < x2 ? eye->right : x2;
        for (int row = top; row < bottom; row++) {
            const float dy = row + 0.5f - eye->y;
            for (int x = left; x < right; x++) {
                const float dx = x + 0.5f - eye->x;
                const float u = dx*eye->ux + dy*eye->uy, v = dx*eye->vx + dy*eye->vy;
                const float u2 = u*u, v2 = v*v;
                const float dome = smoothstep(-0.32f, 0.58f, v);
                const float d = (1-dome)*(u2*u2 + v2*v2) + dome*(u2 + v2);
                if (d >= 1.10f) continue;
                const float rim = smoothstep(0.70f, 1, d);
                const float glint_x = (u+0.30f)/0.22f, glint_y = (v-0.45f)/0.19f;
                const float gx2 = glint_x*glint_x, gy2 = glint_y*glint_y;
                const float shine = eye->glint * (1 - smoothstep(0.68f, 1.35f, gx2*gx2 + gy2*gy2));
                const float alpha = o->eye_opacity * (1 - smoothstep(0.94f, 1.10f, d));
                const int r = 7 + (int)(rim*36 + shine*216);
                const int g = 22 + (int)(rim*78 + shine*216);
                const int b = 31 + (int)(rim*103 + shine*219);
                uint16_t *pixel = out + (row-y)*stride + x-x1;
                const uint16_t c = (uint16_t)(*pixel>>8 | *pixel<<8);
                const float keep = 1 - alpha;
                *pixel = pack565((int)(((c>>11)*255/31)*keep + r*alpha),
                                 (int)((((c>>5)&63)*255/63)*keep + g*alpha),
                                 (int)(((c&31)*255/31)*keep + b*alpha));
            }
        }
    }
}

static void status_rows(const orb_t *o, uint16_t *out, int x1, int y, int x2, int rows, int stride)
{
    const orb_overlay_t *s = &o->status;
    if (!s->opa || !s->mask) return;
    const int red = 127+(int)(o->tint[0]*90);
    const int green = 127+(int)(o->tint[1]*90);
    const int blue = 127+(int)(o->tint[2]*90);
    for (int row = y; row < y+rows; row++) {
        if (row < s->y || row >= s->y+s->h) continue;
        const int lo = x1 > s->x ? x1 : s->x;
        const int hi = x2 < s->x+s->w ? x2 : s->x+s->w;
        for (int x = lo; x < hi; x++) {
            const int alpha = s->mask[(row-s->y)*s->w+x-s->x]*s->opa/255;
            if (!alpha) continue;
            uint16_t *pixel = out+(row-y)*stride+x-x1;
            const uint16_t c = (uint16_t)(*pixel>>8 | *pixel<<8);
            const int r = (((c>>11)*255/31)*(255-alpha)+red*alpha)/255;
            const int g = ((((c>>5)&63)*255/63)*(255-alpha)+green*alpha)/255;
            const int b = (((c&31)*255/31)*(255-alpha)+blue*alpha)/255;
            const uint16_t packed = (uint16_t)((r*31/255)<<11 | (g*63/255)<<5 | b*31/255);
            *pixel = (uint16_t)(packed>>8 | packed<<8);
        }
    }
}

#ifdef SAYCRAFT_ORB_BENCH
/* Reference mask for the original on-device comparison. */
#define APERTURE_RADIUS 0.62f
#define APERTURE_EDGE 0.03f

static void aperture_rows(const orb_t *o, uint16_t *out, int x1, int y, int x2, int rows)
{
    if (o->aperture <= 0.001f) return;
    const float hole = o->aperture * APERTURE_RADIUS;
    const float scale = o->scale;
    const float lo = hole - APERTURE_EDGE, hi = hole + APERTURE_EDGE;
    for (int r = 0; r < rows; r++) {
        const float cy = (ORB_SIZE / 2 - (y + r + 0.5f)) * scale;
        uint16_t *row = out + r * (x2 - x1);
        for (int x = x1; x < x2; x++) {
            const float cx = (x + 0.5f - ORB_SIZE / 2) * scale;
            const float d = sqrtf(cx * cx + cy * cy);
            if (d >= hi) continue;
            const int keep = d <= lo ? 0 : (int)(smoothstep(lo, hi, d) * 256);
            if (!keep) {
                row[x - x1] = 0;
                continue;
            }
            const uint16_t p = row[x - x1];
            const uint16_t swapped = (uint16_t)(p >> 8 | p << 8);
            const int rr = ((swapped >> 11) * 31 * keep) >> 8, gg = (((swapped >> 5) & 63) * 63 * keep) >> 8;
            const int bb = ((swapped & 31) * 31 * keep) >> 8;
            const uint16_t packed = (uint16_t)((rr / 31) << 11 | (gg / 63) << 5 | bb / 31);
            row[x - x1] = (uint16_t)(packed >> 8 | packed << 8);
        }
    }
}

void orb_set_aperture(orb_t *o, float open)
{
    o->aperture_target = open < 0 ? 0 : (open > 1 ? 1 : open);
}
#endif

void orb_fill_rows(const orb_t *o, uint16_t *out, int x1, int y, int x2, int rows)
{
    for (int r = 0; r < rows; r++) fill_row(o, out + r * (x2 - x1), x1, y + r, x2, NULL);
#ifdef SAYCRAFT_ORB_BENCH
    aperture_rows(o, out, x1, y, x2, rows);
#endif
    eye_rows(o, out, x1, y, x2, rows, x2 - x1);
    status_rows(o, out, x1, y, x2, rows, x2 - x1);
}

void orb_fill_rows_paired_stride(const orb_t *o, uint16_t *out, int x1, int y, int x2, int rows,
                                 int stride)
{
    uint16_t *const start = out;
    for (int row = y; row < y + rows;) {
        const bool overlay = o->ov.opa && row + 1 >= o->ov.y && row < o->ov.y + o->ov.h;
        if (row % 2 || row + 1 == y + rows || overlay) {
            fill_row(o, out, x1, row++, x2, NULL);
            out += stride;
            continue;
        }
        const int inner_lo = o->inner_lo[row] > o->inner_lo[row + 1] ? o->inner_lo[row] : o->inner_lo[row + 1];
        const int inner_hi = o->inner_hi[row] < o->inner_hi[row + 1] ? o->inner_hi[row] : o->inner_hi[row + 1];
        const int lo = ((inner_lo > x1 ? inner_lo : x1) + 1) & ~1;
        const int hi = (inner_hi < x2 ? inner_hi : x2) & ~1;
        uint16_t *next = out + stride;
        if (lo >= hi) {
            fill_row(o, out, x1, row, x2, NULL);
            fill_row(o, next, x1, row + 1, x2, NULL);
        } else {
            if (x1 < lo) {
                fill_row(o, out, x1, row, lo, NULL);
                fill_row(o, next, x1, row + 1, lo, NULL);
            }
            const int offset = lo - x1;
            fill_row(o, out + offset, lo, row, hi, next + offset);
            if (hi < x2) {
                const int end = hi - x1;
                fill_row(o, out + end, hi, row, x2, NULL);
                fill_row(o, next + end, hi, row + 1, x2, NULL);
            }
        }
        row += 2;
        out += 2 * stride;
    }
    eye_rows(o, start, x1, y, x2, rows, stride);
    status_rows(o, start, x1, y, x2, rows, stride);
}

#ifdef SAYCRAFT_ORB_BENCH
void orb_fill_reference(const orb_t *o, uint16_t *out)
{
    orb_fill_rows_paired_stride(o, out, 0, 0, ORB_SIZE, ORB_SIZE, ORB_SIZE);
    aperture_rows(o, out, 0, 0, ORB_SIZE, ORB_SIZE);
}
#endif

bool orb_clip_strip(const orb_t *o, int y, int rows, int *x1, int *x2)
{
    int lo = ORB_SIZE, hi = 0;
    for (int row = y; row < y + rows; row++) {
        const orb_overlay_t *labels[2] = { &o->status, &o->previous_status };
        for (int i = 0; i < 2; i++) {
            const orb_overlay_t *label = labels[i];
            if (label->opa && row >= label->y && row < label->y+label->h) {
                if (label->x < lo) lo = label->x;
                if (label->x+label->w > hi) hi = label->x+label->w;
            }
        }
        if (o->span_lo[row] < o->span_hi[row]) {
            if (o->span_lo[row] < lo) lo = o->span_lo[row];
            if (o->span_hi[row] > hi) hi = o->span_hi[row];
        }
        if (o->previous_lo[row] < o->previous_hi[row]) {
            if (o->previous_lo[row] < lo) lo = o->previous_lo[row];
            if (o->previous_hi[row] > hi) hi = o->previous_hi[row];
        }
    }
    lo &= ~1;
    hi = (hi + 1) & ~1;
    if (lo > *x1) *x1 = lo;
    if (hi < *x2) *x2 = hi;
    return *x1 < *x2;
}

void orb_set_tint(orb_t *o, uint32_t rgb, float amount)
{
    if (amount > 0) {
        o->tint_target[0] = ((rgb>>16)&255)/180.0f;
        o->tint_target[1] = ((rgb>>8)&255)/180.0f;
        o->tint_target[2] = (rgb&255)/180.0f;
    }
    o->tint_amount_target = amount;
}

void orb_set_size(orb_t *o, float radius, float heartbeat)
{
    o->size_target = radius;
    o->heartbeat_target = heartbeat;
}

void orb_set_idle_look(orb_t *o, bool enabled)
{
    if (enabled && !o->look_enabled) {
        o->look_age = 0;
        o->look_mirrored = !o->look_mirrored;
    }
    o->look_enabled = enabled;
}

void orb_start_at_size(orb_t *o, float radius)
{
    o->size = o->size_target = radius;
    o->heartbeat = o->heartbeat_target = 0;
    geometry_prepare(o, radius);
}

float orb_radius(const orb_t *o)
{
    return o->radius;
}

bool orb_at_size(const orb_t *o, float radius)
{
    return fabsf(o->radius - radius) < 0.008f;
}

void orb_set_overlay(orb_t *o, const orb_overlay_t *ov)
{
    if (ov && ov->opa) o->ov = *ov;
    else memset(&o->ov, 0, sizeof(o->ov));
}

void orb_set_status(orb_t *o, const orb_overlay_t *status)
{
    o->previous_status = o->status;
    if (status && status->opa) o->status = *status;
    else memset(&o->status, 0, sizeof(o->status));
}

/* ---- lifetime ---------------------------------------------------------------------------------- */

bool orb_bake(uint8_t *tex_rgb, orb_alloc_fn alloc, void (*free_fn)(void *))
{
    float *work = alloc(sizeof(float) * TEX * TEX * 6);
    if (!work) return false;
    paint_texture(tex_rgb, work);
    free_fn(work);
    return true;
}

static void geometry_prepare(orb_t *o, float radius)
{
    const bool first = o->scale == 0;
    o->radius = radius;
    o->scale = 1.0f / (ORB_SIZE / 2 * radius);
    /* drawn nodes touch a cell with a pixel inside the ball; the warp also needs nodes one coarse
     * cell further out */
    for (int gy = 0; gy < ORB_GRID; gy++) {
        for (int gx = 0; gx < ORB_GRID; gx++) {
            const float cx = node_cx(o, gx), cy = node_cy(o, gy), r = sqrtf(cx * cx + cy * cy);
            const float cell = ORB_GRID_STEP * o->scale;
            o->state[gy * ORB_GRID + gx] = r <= 1 + 2.5f * cell ? 2 : (r <= 1 + 4.5f * cell ? 1 : 0);
            /* glass lens: the centre magnifies the colour field, the rim compresses it */
            const float depth = r < 1 ? powf(sqrtf(1 - r * r), 1.1f) : 0;
            o->lens[gy * ORB_GRID + gx] = 0.9f / (1 + depth) * 0.5f;
            if (first) o->angle[gy * ORB_GRID + gx] = atan2f(cy, cx);
        }
    }
    for (int y = 0; y < ORB_SIZE; y++) {
        const float cy = (ORB_SIZE / 2 - (y + 0.5f)) * o->scale;
        const float half = cy * cy < 1 ? sqrtf(1 - cy * cy) / o->scale : -1;
        int lo = (int)floorf(ORB_SIZE / 2 - half), hi = (int)ceilf(ORB_SIZE / 2 + half);
        if (half < 0) lo = hi = 0;
        o->span_lo[y] = (int16_t)(lo < 0 ? 0 : lo);
        o->span_hi[y] = (int16_t)(hi > ORB_SIZE ? ORB_SIZE : hi);
        /* conservative: one pixel inside the anti-aliased band on each side */
        const float in = 1 - 2.0f * o->scale;
        const float ihalf = cy * cy < in * in ? sqrtf(in * in - cy * cy) / o->scale - 1 : -1;
        o->inner_lo[y] = (int16_t)(ihalf > 0 ? (int)ceilf(ORB_SIZE / 2 - ihalf) : ORB_SIZE);
        o->inner_hi[y] = (int16_t)(ihalf > 0 ? (int)floorf(ORB_SIZE / 2 + ihalf) : 0);
    }
}

orb_t *orb_create(const orb_params_t *params, const uint8_t *tex_rgb, orb_alloc_fn alloc, void (*free_fn)(void *),
                  uint32_t seed)
{
    orb_t *o = alloc(sizeof(*o));
    if (!o) return NULL;
    memset(o, 0, sizeof(*o));
    o->prm = *params;
    o->free_fn = free_fn;
    o->rng = seed ? seed : 1;
    o->armed = true;
    o->tex = alloc(sizeof(uint32_t) * TEX * TEX);
    o->grade = alloc(GRAIN_LEVELS * 256);
    o->fl = alloc(sizeof(fluid_t));
    o->grid = alloc(sizeof(node_t) * ORB_GRID * ORB_GRID);
    o->cgrid = alloc(sizeof(cnode_t) * CGRID * CGRID);
    o->base = alloc(sizeof(float) * 2 * ORB_GRID * ORB_GRID);
    o->warp = alloc(sizeof(float) * WARP_N * COARSE * COARSE);
    o->lens = alloc(sizeof(float) * ORB_GRID * ORB_GRID);
    o->angle = alloc(sizeof(float) * ORB_GRID * ORB_GRID);
    o->state = alloc(ORB_GRID * ORB_GRID);
    o->lut5 = alloc(GRAIN_LEVELS * 256);
    o->lutg = alloc(sizeof(uint16_t) * GRAIN_LEVELS * 256);
    if (!o->tex || !o->grade || !o->fl || !o->grid || !o->cgrid || !o->base || !o->warp || !o->lens || !o->angle || !o->state || !o->lut5 || !o->lutg) {
        orb_destroy(o);
        return NULL;
    }
    load_texture(o->tex, tex_rgb);
    build_grade(o->grade, o->prm.grain);
    build_pack(o->lut5, o->lutg, o->grade);
    lattice_init();
    fluid_init(o->fl);
    o->size = o->size_target = o->prm.radius;
    geometry_prepare(o, o->prm.radius);
    memcpy(o->previous_lo, o->span_lo, sizeof o->span_lo);
    memcpy(o->previous_hi, o->span_hi, sizeof o->span_hi);
    return o;
}

void orb_destroy(orb_t *o)
{
    if (!o) return;
    void (*free_fn)(void *) = o->free_fn;
    if (o->tex) free_fn(o->tex);
    if (o->grade) free_fn(o->grade);
    if (o->fl) free_fn(o->fl);
    if (o->grid) free_fn(o->grid);
    if (o->cgrid) free_fn(o->cgrid);
    if (o->base) free_fn(o->base);
    if (o->warp) free_fn(o->warp);
    if (o->lens) free_fn(o->lens);
    if (o->angle) free_fn(o->angle);
    if (o->state) free_fn(o->state);
    if (o->lut5) free_fn(o->lut5);
    if (o->lutg) free_fn(o->lutg);
    free_fn(o);
}
