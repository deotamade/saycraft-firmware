/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum { JS_PHYSICS_MAX_MARBLES = 16, JS_PHYSICS_WAVE_SEGMENTS = 64 };

typedef enum { JS_PHYSICS_NONE, JS_PHYSICS_LIQUID, JS_PHYSICS_MARBLES } js_physics_kind_t;
typedef enum { JS_VESSEL_SCREEN, JS_VESSEL_BOTTLE } js_vessel_t;

typedef struct {
    float gravity_x, gravity_y, gravity_z;
    float gyro_x, gyro_y, gyro_z;
} js_motion_t;

typedef struct {
    js_physics_kind_t kind;
    js_vessel_t vessel;
    uint32_t rgb;
    unsigned fill, count, radius;
} js_physics_spec_t;

typedef struct {
    int radius, half_axis, screen_y;
} js_physics_vessel_t;

typedef struct {
    float x, y, vx, vy;
} js_marble_t;

typedef struct {
    js_physics_spec_t spec;
    uint32_t elapsed;
    unsigned step_credit;
    float angle, angular_speed, phase, ripple[2], ripple_speed[2];
    js_marble_t marbles[JS_PHYSICS_MAX_MARBLES];
} js_physics_t;

/** Returns the collision and clipping geometry in screen pixels. */
js_physics_vessel_t js_physics_vessel(js_vessel_t vessel);

/** Advances the simulation in 120 Hz steps with bounded work after a display stall. */
bool js_physics_update(js_physics_t *physics, const js_physics_spec_t *spec,
                       uint32_t elapsed, const js_motion_t *motion);

/** Returns the plane offset that encloses the specified liquid volume. */
float js_physics_liquid_level(const js_physics_t *physics, float nx, float ny);

/** Samples the liquid surface across the given half-width in vessel coordinates. */
void js_physics_wave(const js_physics_t *physics, float width,
                     float heights[JS_PHYSICS_WAVE_SEGMENTS + 1]);
