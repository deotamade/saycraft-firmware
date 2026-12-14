/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Contact debounce applied to the raw power-key level before any edge is believed. */
#define SAYCRAFT_KEY_DEBOUNCE_MS 30u
/** A press shorter than this is a tap: the capture started on the down edge is discarded. */
#define SAYCRAFT_KEY_HOLD_MS 280u
/**
 * Two taps whose releases are at most this far apart count as a double click. The window covers a
 * pair clicked about 350 ms apart, whose contacts each last up to the hold threshold.
 */
#define SAYCRAFT_KEY_DOUBLE_MS 600u

/** What the gesture machine decided about one step of sampled key levels. */
typedef enum {
    SAYCRAFT_KEY_NONE = 0,
    SAYCRAFT_KEY_DOWN,     /* debounced press edge: start capture now so the first word is kept */
    SAYCRAFT_KEY_SEND,     /* release after a hold long enough to keep */
    SAYCRAFT_KEY_DISCARD,  /* release of a tap: drop the capture, send nothing */
    SAYCRAFT_KEY_BACK,     /* second short click on a generated app: return to the conversation */
} saycraft_key_event_t;

/** Gesture machine state; owns no hardware and no clock. */
typedef struct {
    bool raw_down;
    uint32_t raw_since_ms;
    bool stable_down;
    bool primed;         /* the first stable level after reset has been observed */
    bool armed;          /* a release has been seen since the last blocked or reset step */
    bool pressed;        /* a capture-owning press is in progress */
    uint32_t press_ms;
    uint32_t last_tap_ms;
    bool have_tap;
} saycraft_key_t;

/** Clears every field; the machine then waits for a release before it accepts a press. */
void saycraft_key_reset(saycraft_key_t *key);

/**
 * Advances the machine by one sampled key level.
 * @param key Machine state.
 * @param down Raw active-level reading of the power key.
 * @param now_ms Monotonic milliseconds; only differences are used, so wraparound is safe.
 * @param app_screen True while a generated app owns the screen, which enables the double click.
 * @param blocked True while a menu, the control center, a suspended screen or a setup page owns
 *        input; any press in progress is abandoned without an event.
 * @returns The decision for this step.
 */
saycraft_key_event_t saycraft_key_step(saycraft_key_t *key, bool down, uint32_t now_ms,
                                       bool app_screen, bool blocked);

/** True while a capture-owning press is in progress. */
bool saycraft_key_is_pressed(const saycraft_key_t *key);
