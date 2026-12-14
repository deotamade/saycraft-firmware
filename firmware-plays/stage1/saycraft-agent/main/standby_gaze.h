/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t start_ms;
    unsigned remaining, direction, hold_ms, rest_ms;
    bool moving;
} saycraft_gaze_t;

/** A signed offset as a fraction of the visible orb radius. */
typedef struct {
    float x, y;
} saycraft_gaze_offset_t;

/** Start a standby session centered at now_ms, with a delay chosen from entropy. */
void saycraft_gaze_reset(saycraft_gaze_t *gaze, int64_t now_ms, uint32_t entropy);

/** Read the offset at a monotonic time. Draw entropy only when a new glance starts. */
saycraft_gaze_offset_t saycraft_gaze_step(saycraft_gaze_t *gaze, int64_t now_ms, uint32_t (*random)(void));
