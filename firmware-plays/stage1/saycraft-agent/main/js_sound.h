/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdint.h>

enum {
    JS_SOUND_RATE = 16000,
    JS_SOUND_MIN_HZ = 120,
    JS_SOUND_MAX_HZ = 4000,
    JS_SOUND_MIN_MS = 20,
    JS_SOUND_MAX_MS = 300,
    JS_SOUND_MAX_SAMPLES = JS_SOUND_MAX_MS * JS_SOUND_RATE / 1000,
};

typedef enum {
    JS_SOUND_NONE, JS_SOUND_TICK, JS_SOUND_ACCENT, JS_SOUND_CHIME, JS_SOUND_COUNTDOWN,
    JS_SOUND_ERROR, JS_SOUND_KNOCK, JS_SOUND_TONE,
} js_sound_kind_t;

typedef struct {
    js_sound_kind_t kind;
    unsigned hz, ms; /* JS_SOUND_TONE only; already clamped to the supported range. */
    uint32_t seq;    /* The app changes this value to request one new playback. */
} js_sound_t;

/**
 * Renders one sound as 16 kHz mono PCM.
 * @param sound Sound to render; JS_SOUND_NONE renders nothing.
 * @param out Receives the samples.
 * @param capacity Number of samples available in out.
 * @returns The number of samples written, or 0 when there is nothing to play or the capacity is too small.
 */
unsigned js_sound_render(const js_sound_t *sound, int16_t *out, unsigned capacity);

/** Mutable synthesis state for local rain. Preserve between audio blocks. */
typedef struct { uint32_t seed; int32_t filtered; } js_rain_t;

/** Write the next block of quiet, filtered rain at 16 kHz mono. */
void js_rain_render(js_rain_t *rain, int16_t *out, unsigned count);
