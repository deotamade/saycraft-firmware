/* SPDX-License-Identifier: Apache-2.0 */
#include "js_physics.h"

#include <math.h>

static const float pi = 3.14159265358979323846f;
static const float dt = 1.0f / 120.0f;

static float limit(float value, float low, float high)
{
    return fmaxf(low, fminf(value, high));
}

js_physics_vessel_t js_physics_vessel(js_vessel_t vessel)
{
    return vessel == JS_VESSEL_BOTTLE ? (js_physics_vessel_t){103, 43, 194}
                                    : (js_physics_vessel_t){180, 0, 180};
}

static void seed_marbles(js_physics_t *physics)
{
    const float gap = 2.0f * physics->spec.radius + 3;
    for (unsigned i = 0; i < physics->spec.count; i++) {
        const float x = ((float)(i % 4) - 1.5f) * gap;
        const float y = ((float)(i / 4) - 1.5f) * gap;
        physics->marbles[i] = (js_marble_t){x, y, (i % 2 ? -1 : 1) * 8.0f, 0};
    }
}

static void constrain(js_marble_t *ball, float radius, float half_axis)
{
    const float anchor = limit(ball->y, -half_axis, half_axis);
    const float dy = ball->y - anchor;
    const float d2 = ball->x * ball->x + dy * dy;
    if (d2 <= radius * radius) return;
    const float d = sqrtf(d2);
    const float nx = ball->x / d, ny = dy / d;
    ball->x = nx * radius;
    ball->y = anchor + ny * radius;
    const float speed = ball->vx * nx + ball->vy * ny;
    if (speed > 0) {
        const float bounce = speed > 32 ? 1.58f : 1.0f;
        ball->vx = (ball->vx - bounce * speed * nx) * .94f;
        ball->vy = (ball->vy - bounce * speed * ny) * .94f;
    }
}

static void collide(js_marble_t *a, js_marble_t *b, float diameter)
{
    const float dx = b->x - a->x, dy = b->y - a->y;
    const float d2 = dx * dx + dy * dy;
    if (d2 >= diameter * diameter) return;
    const float d = sqrtf(d2);
    const float nx = d > .01f ? dx / d : 1.0f;
    const float ny = d > .01f ? dy / d : 0;
    const float push = (diameter - d) * .5f;
    a->x -= push * nx;
    a->y -= push * ny;
    b->x += push * nx;
    b->y += push * ny;

    const float speed = (b->vx - a->vx) * nx + (b->vy - a->vy) * ny;
    if (speed >= 0) return;
    const float impulse = -speed * (speed < -32 ? .78f : .5f);
    a->vx -= impulse * nx;
    a->vy -= impulse * ny;
    b->vx += impulse * nx;
    b->vy += impulse * ny;
}

static void step_marbles(js_physics_t *physics, const js_motion_t *motion)
{
    const js_physics_vessel_t vessel = js_physics_vessel(physics->spec.vessel);
    const float r = physics->spec.radius;
    const float gx = motion ? limit(motion->gravity_x, -2, 2) * 900.0f : 0;
    const float gy = motion ? limit(motion->gravity_y, -2, 2) * 900.0f : 0;
    const float damping = motion ? .987f : .955f;
    for (unsigned i = 0; i < physics->spec.count; i++) {
        js_marble_t *ball = &physics->marbles[i];
        ball->vx = limit((ball->vx + gx * dt) * damping, -580, 580);
        ball->vy = limit((ball->vy + gy * dt) * damping, -580, 580);
        ball->x += ball->vx * dt;
        ball->y += ball->vy * dt;
        constrain(ball, vessel.radius - r, vessel.half_axis);
    }
    for (int pass = 0; pass < 3; pass++) {
        for (unsigned i = 0; i < physics->spec.count; i++) {
            for (unsigned j = i + 1; j < physics->spec.count; j++)
                collide(&physics->marbles[i], &physics->marbles[j], 2 * r);
        }
        for (unsigned i = 0; i < physics->spec.count; i++)
            constrain(&physics->marbles[i], vessel.radius - r, vessel.half_axis);
    }
}

static void step_liquid(js_physics_t *physics, const js_motion_t *motion)
{
    float delta = 0, gyro = 0;
    if (motion) {
        const float planar = hypotf(motion->gravity_x, motion->gravity_y);
        const float blend = limit((planar - .10f) / .45f, 0, 1);
        const float target = atan2f(motion->gravity_x * blend, motion->gravity_y * blend + 1.0f - blend);
        delta = remainderf(target - physics->angle, 2.0f * pi);
        gyro = limit(motion->gyro_z * .017453293f, -5, 5);
    }
    physics->angular_speed += (60.0f * delta - 9.0f * physics->angular_speed) * dt;
    physics->angle = remainderf(physics->angle + physics->angular_speed * dt, 2.0f * pi);

    const float drive[] = {limit(delta * 200 + gyro * 55, -540, 540),
                           limit(physics->angular_speed * 48 - gyro * 60, -460, 460)};
    const float stiffness[] = {33, 91};
    for (unsigned i = 0; i < 2; i++) {
        physics->ripple_speed[i] += (drive[i] - stiffness[i] * physics->ripple[i] -
                                     3.7f * physics->ripple_speed[i]) * dt;
        physics->ripple[i] += physics->ripple_speed[i] * dt;
    }
    physics->phase = remainderf(physics->phase + 2.1f * dt, 2.0f * pi);
}

bool js_physics_update(js_physics_t *physics, const js_physics_spec_t *spec,
                       uint32_t elapsed, const js_motion_t *motion)
{
    const uint32_t gap = elapsed - physics->elapsed;
    const bool replace = physics->spec.kind != spec->kind || physics->spec.vessel != spec->vessel ||
        physics->spec.count != spec->count || physics->spec.radius != spec->radius;
    const bool changed = replace || physics->spec.fill != spec->fill || physics->spec.rgb != spec->rgb;
    if (replace) {
        *physics = (js_physics_t){.spec = *spec, .elapsed = elapsed};
        if (spec->kind == JS_PHYSICS_MARBLES) seed_marbles(physics);
        return true;
    }
    physics->spec = *spec;
    physics->elapsed = elapsed;
    if (spec->kind == JS_PHYSICS_NONE) return changed;
    physics->step_credit += (gap < 50 ? gap : 50) * 120;
    const bool stepped = physics->step_credit >= 1000;
    while (physics->step_credit >= 1000) {
        physics->step_credit -= 1000;
        if (spec->kind == JS_PHYSICS_LIQUID) step_liquid(physics, motion);
        else step_marbles(physics, motion);
    }
    return changed || stepped;
}

/* Integrate the capsule along chords chosen to cross the liquid plane reliably. */
static float capsule_fraction(const float *width, int slices, float extent,
                              float along, float across, float offset)
{
    float total = 0, filled = 0;
    for (int i = 0; i < slices; i++) {
        const float w = width[i];
        const float projected = along * ((i + .5f) * (2 * extent / slices) - extent);
        total += 2 * w;
        filled += limit(w - (offset - projected) / across, 0, 2 * w);
    }
    return filled / total;
}

float js_physics_liquid_level(const js_physics_t *physics, float nx, float ny)
{
    if (physics->spec.fill == 500) return 0;
    const float fraction = physics->spec.fill * .001f;
    const js_physics_vessel_t vessel = js_physics_vessel(physics->spec.vessel);
    const float extent = vessel.radius + fabsf(ny) * vessel.half_axis;
    enum { SLICES = 32 };
    float halfwidth[SLICES];
    const bool vertical = fabsf(ny) >= fabsf(nx);
    const float along = vertical ? nx : ny, across = fabsf(vertical ? ny : nx);
    const float sample_extent = vessel.radius + (vertical ? 0 : vessel.half_axis);
    if (vessel.half_axis) {
        for (int i = 0; i < SLICES; i++) {
            const float coordinate = fabsf((i + .5f) * (2 * sample_extent / SLICES) - sample_extent);
            const float cap = fmaxf(coordinate - (vertical ? 0 : vessel.half_axis), 0);
            halfwidth[i] = sqrtf(vessel.radius * vessel.radius - cap * cap) +
                           (vertical ? vessel.half_axis : 0);
        }
    }
    float low = -extent, high = extent;
    for (int i = 0; i < 12; i++) {
        const float mid = (low + high) * .5f;
        float below;
        if (vessel.half_axis) {
            below = capsule_fraction(halfwidth, SLICES, sample_extent, along, across, mid);
        } else {
            const float unit = mid / vessel.radius;
            below = (acosf(unit) - unit * sqrtf(1 - unit * unit)) / pi;
        }
        if (below > fraction) low = mid;
        else high = mid;
    }
    return (low + high) * .5f;
}

void js_physics_wave(const js_physics_t *physics, float width,
                     float heights[JS_PHYSICS_WAVE_SEGMENTS + 1])
{
    const float a = limit(physics->ripple[0], -11, 11), b = limit(physics->ripple[1], -7, 7);
    for (int i = 0; i <= JS_PHYSICS_WAVE_SEGMENTS; i++) {
        const float x = (2.0f * i / JS_PHYSICS_WAVE_SEGMENTS - 1) * width;
        const float u = x * .027f;
        heights[i] = a * sinf(u) + b * sinf(1.8f * u + physics->phase) +
                     1.8f * sinf(2.3f * u - physics->phase);
    }
}
