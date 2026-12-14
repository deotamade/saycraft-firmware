/* SPDX-License-Identifier: Apache-2.0 */
#include "key.h"

#include <string.h>

void saycraft_key_reset(saycraft_key_t *key)
{
    memset(key, 0, sizeof(*key));
}

bool saycraft_key_is_pressed(const saycraft_key_t *key)
{
    return key->pressed;
}

saycraft_key_event_t saycraft_key_step(saycraft_key_t *key, bool down, uint32_t now_ms,
                                       bool app_screen, bool blocked)
{
    if (blocked) {
        key->pressed = false;
        key->have_tap = false;
    }
    if (down != key->raw_down) {
        key->raw_down = down;
        key->raw_since_ms = now_ms;
        return SAYCRAFT_KEY_NONE;
    }
    if (now_ms - key->raw_since_ms < SAYCRAFT_KEY_DEBOUNCE_MS) return SAYCRAFT_KEY_NONE;
    if (!key->primed) {
        /* The first stable level after reset decides whether a press may follow immediately. */
        key->primed = true;
        key->stable_down = down;
        key->armed = !down;
        return SAYCRAFT_KEY_NONE;
    }
    if (down == key->stable_down) return SAYCRAFT_KEY_NONE;
    key->stable_down = down;

    if (down) {
        if (blocked || !key->armed) return SAYCRAFT_KEY_NONE;
        key->pressed = true;
        key->press_ms = now_ms;
        /* A pending first tap survives this press so the pair can still be a double click. */
        return SAYCRAFT_KEY_DOWN;
    }

    /* Stable release. */
    key->armed = true;
    if (!key->pressed) return SAYCRAFT_KEY_NONE;
    key->pressed = false;
    const uint32_t held_ms = now_ms - key->press_ms;
    if (held_ms >= SAYCRAFT_KEY_HOLD_MS) {
        key->have_tap = false;
        return SAYCRAFT_KEY_SEND;
    }
    if (app_screen && key->have_tap && now_ms - key->last_tap_ms <= SAYCRAFT_KEY_DOUBLE_MS) {
        key->have_tap = false;
        return SAYCRAFT_KEY_BACK;
    }
    key->have_tap = true;
    key->last_tap_ms = now_ms;
    return SAYCRAFT_KEY_DISCARD;
}
