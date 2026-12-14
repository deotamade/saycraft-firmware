/*
 * Sugarat Agent orb: a glass ball of slowly drifting colour smoke that jets and swirls with speech.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Port of the approved HTML prototype (WebGL shader + stable-fluids solver) to the 360x360 badge.
 * The full shader warp is evaluated on a coarse control grid each frame; pixels interpolate it and
 * sample a pre-blurred colour texture, then add the rim light, the speech pulse and film grain.
 * Pure C without ESP-IDF dependencies; the host test renders the same frames as the device.
 *
 * Threading: orb_update(), orb_tap() and orb_prepare() must not overlap each other or
 * orb_fill_rows(); orb_fill_rows() calls for different rows may run concurrently.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ORB_SIZE 360
/** log2 of the pixel spacing of the warp control grid; 0 evaluates every pixel (host reference). */
#ifndef ORB_GRID_SHIFT
#define ORB_GRID_SHIFT 4
#endif
#define ORB_GRID_STEP (1 << ORB_GRID_SHIFT)
/** Control-grid nodes per side; the last node lies one step beyond the screen. */
#define ORB_GRID ((ORB_SIZE + ORB_GRID_STEP - 1) / ORB_GRID_STEP + 1)

typedef enum {
    ORB_IDLE = 0,
    ORB_LISTEN, /* the user talks: speech jets and pulses from the microphone level */
    ORB_THINK,  /* waiting for the reply: slow swirl */
    ORB_SPEAK,  /* the agent talks: jets and outward pulses from the speaker level */
} orb_mode_t;

/** The prototype's tuning sliders. */
typedef struct {
    float kick;    /* jet strength */
    float chaos;   /* turbulence while talking */
    float restore; /* how fast pushed smoke returns */
    float flow;    /* idle drift speed */
    float grain;   /* film grain amount */
    float radius;  /* ball radius as a fraction of the half screen */
} orb_params_t;

/** Allocator for the large buffers (texture, grain, fluid fields); NULL on failure. */
typedef void *(*orb_alloc_fn)(size_t bytes);

typedef struct orb orb_t;

/** Bytes of the baked colour texture (64x64 RGB888, canvas rows top first). */
#define ORB_TEX_BYTES (64 * 64 * 3)

/**
 * Paints the blurred colour texture. Takes about a second on the badge, so the firmware embeds the
 * host's output and passes it to orb_create().
 * @returns false when the work buffer cannot be allocated.
 */
bool orb_bake(uint8_t *tex_rgb, orb_alloc_fn alloc, void (*free_fn)(void *));

/**
 * Builds the orb from baked assets and starts the fluid solver.
 * @param params tuning; copied.
 * @param tex_rgb ORB_TEX_BYTES from orb_bake(); copied.
 * @param alloc allocator for about 120 KB of buffers (PSRAM on the device).
 * @param seed random seed for jets and drift.
 * @returns the orb, or NULL when an allocation failed (everything allocated is released through
 *          free_fn).
 */
orb_t *orb_create(const orb_params_t *params, const uint8_t *tex_rgb, orb_alloc_fn alloc, void (*free_fn)(void *),
                  uint32_t seed);

/**
 * Advances visual phases by up to 100 ms and limits each fluid step to 1/30 s.
 * @param level speech level 0..1 for ORB_LISTEN and ORB_SPEAK; a negative value synthesizes the
 *        prototype's speech envelope instead.
 * Listening and playback use identical speech dynamics for the same normalized level.
 */
void orb_update(orb_t *orb, float dt, orb_mode_t mode, float level);

/**
 * Lets orb_update() split the fluid solver over two calls of parallel(2, job, arg), which must run
 * job(0, arg) and job(1, arg), possibly concurrently, and return after both finished. Without it
 * the solver runs on the calling task.
 */
void orb_set_parallel(orb_t *orb, void (*parallel)(int count, void (*job)(int index, void *arg), void *arg));

/** Pushes the smoke away from a touch at screen pixel (x, y); ignored outside the ball. */
void orb_tap(orb_t *orb, int x, int y);

/** Evaluates the warp control grid of the current frame, on both cores when orb_set_parallel() was
 *  called. Call after orb_update() and before orb_fill_rows(). */
void orb_prepare(orb_t *orb);

/**
 * Renders screen rows [y, y + rows) and columns [x1, x2) as byte-swapped RGB565 into
 * out[r * (x2 - x1) + c]. Pixels outside the ball are black.
 */
void orb_fill_rows(const orb_t *orb, uint16_t *out, int x1, int y, int x2, int rows);

/**
 * Render a dirty strip into a framebuffer with a stride in pixels. The interior uses 2×2 blocks
 * and the rim and overlay retain full resolution. The destination starts at the strip origin.
 */
void orb_fill_rows_paired_stride(const orb_t *orb, uint16_t *out, int x1, int y, int x2, int rows,
                                 int stride);

/** Intersect [x1,x2) with the current and previous orb coverage, aligned to even columns.
 * Includes pixels that must be cleared after the orb shrinks.
 * @returns true when the strip contains orb pixels. */
bool orb_clip_strip(const orb_t *orb, int y, int rows, int *x1, int *x2);

/** Optional pairing-code overlay over the ball. */
typedef struct {
    int x, y, w, h;
    int radius;
    uint8_t card_opa;
    uint8_t opa;
    const uint8_t *mask;
} orb_overlay_t;

/** Set a target tint while retaining the texture's shading and grain.
 * @param rgb Tint as 0xRRGGBB.
 * @param amount Blend in [0,1]; zero restores the original palette. Updates ease toward the target. */
void orb_set_tint(orb_t *orb, uint32_t rgb, float amount);

/** Ease toward a size and heartbeat amplitude during orb_update().
 * @param radius Target radius relative to half the display, positive and no larger than params.radius.
 * @param heartbeat Nonnegative radius amplitude smaller than radius; zero removes the heartbeat.
 * The visible radius is limited to params.radius. Must not overlap updates or rendering. */
void orb_set_size(orb_t *orb, float radius, float heartbeat);

/** Opens the orb's eyes and starts one head turn sequence when enabled. */
void orb_set_idle_look(orb_t *orb, bool enabled);

/**
 * Set the initial radius without easing, before displaying a fresh framebuffer.
 * @param orb Renderer to initialize.
 * @param radius Target radius relative to half the display, no larger than params.radius.
 */
void orb_start_at_size(orb_t *orb, float radius);

/**
 * Tests whether the visible radius has settled to within about one display pixel of a target.
 * @param orb Renderer with prepared geometry.
 * @param radius Target radius relative to half the display.
 * @returns True when the visible radius is within the display tolerance.
 */
bool orb_at_size(const orb_t *orb, float radius);

/** Returns the visible radius as a fraction of the half display. */
float orb_radius(const orb_t *orb);

/** Sets the overlay used by later orb_fill_rows() calls; NULL or opa 0 hides it. The mask must
 *  stay valid and unchanged while fills run. */
void orb_set_overlay(orb_t *orb, const orb_overlay_t *overlay);

/** Set a text mask that can extend beyond the ball, or NULL to hide it.
 * Its mask must stay valid and unchanged while fills run. Replaced rectangles are refreshed
 * by orb_clip_strip() for one frame so fading or hidden text leaves no stale pixels. */
void orb_set_status(orb_t *orb, const orb_overlay_t *status);

#ifdef SAYCRAFT_ORB_BENCH
/** Draws the original full-screen frame for on-device benchmarking. */
void orb_fill_reference(const orb_t *orb, uint16_t *out);
/** Sets the aperture used by the original recording animation. */
void orb_set_aperture(orb_t *orb, float open);
#endif

/** Frees the orb and its buffers. */
void orb_destroy(orb_t *orb);

#ifdef __cplusplus
}
#endif
