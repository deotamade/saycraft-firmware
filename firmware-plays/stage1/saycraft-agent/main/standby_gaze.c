/* SPDX-License-Identifier: Apache-2.0 */
#include "standby_gaze.h"

enum { DIRECTIONS = 8, ALL_DIRECTIONS = (1 << DIRECTIONS) - 1, SETTLE_MS = 570, RETURN_MS = 780 };

static const saycraft_gaze_offset_t directions[DIRECTIONS] = {
    {1, 0}, {.7071f, .7071f}, {0, 1}, {-.7071f, .7071f},
    {-1, 0}, {-.7071f, -.7071f}, {0, -1}, {.7071f, -.7071f},
};

static float ramp(float progress)
{
    return progress * progress * (3 - 2 * progress);
}

void saycraft_gaze_reset(saycraft_gaze_t *gaze, int64_t now_ms, uint32_t entropy)
{
    *gaze = (saycraft_gaze_t){.start_ms = now_ms + 450 + entropy % 651, .direction = DIRECTIONS};
}

saycraft_gaze_offset_t saycraft_gaze_step(saycraft_gaze_t *gaze, int64_t now_ms, uint32_t (*random)(void))
{
    if (now_ms < gaze->start_ms) return (saycraft_gaze_offset_t){0};
    if (!gaze->moving) {
        const uint32_t sample = random();
        if (!gaze->remaining) gaze->remaining = ALL_DIRECTIONS;
        unsigned choices = gaze->remaining & ~(1u << gaze->direction);
        unsigned rank = (sample & 0xff) % (unsigned)__builtin_popcount(choices);
        while (rank > 0) {
            choices &= choices - 1;
            rank--;
        }
        gaze->direction = (unsigned)__builtin_ctz(choices);
        gaze->remaining &= ~(1u << gaze->direction);
        gaze->hold_ms = 300 + ((sample >> 8) & 0xff) * 2;
        gaze->rest_ms = 550 + (sample >> 16) % 1551;
        gaze->start_ms = now_ms;
        gaze->moving = true;
    }

    const int64_t elapsed = now_ms - gaze->start_ms;
    const int64_t return_start = SETTLE_MS + gaze->hold_ms;
    if (elapsed >= return_start + RETURN_MS) {
        gaze->moving = false;
        gaze->start_ms = now_ms + gaze->rest_ms;
        return (saycraft_gaze_offset_t){0};
    }

    float distance = 1;
    if (elapsed < 220) distance = .84f * ramp((float)elapsed / 220);
    else if (elapsed < SETTLE_MS) distance = .84f + .16f * ramp((float)(elapsed - 220) / (SETTLE_MS - 220));
    else if (elapsed > return_start) distance = 1 - ramp((float)(elapsed - return_start) / RETURN_MS);
    const saycraft_gaze_offset_t target = directions[gaze->direction];
    return (saycraft_gaze_offset_t){.x = .20f * target.x * distance, .y = .15f * target.y * distance};
}
