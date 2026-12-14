/* SPDX-License-Identifier: Apache-2.0 */
#include "plan.h"

saycraft_plan_t saycraft_plan(saycraft_key_event_t event, bool on_app, bool capture_active,
                              bool recording_ready)
{
    saycraft_plan_t plan = { 0 };
    switch (event) {
    case SAYCRAFT_KEY_DOWN:
        /* Recording starts immediately so the first word is kept; the screen stays as it is. */
        plan.start_capture = true;
        break;
    case SAYCRAFT_KEY_SEND:
        plan.send = capture_active || recording_ready;
        break;
    case SAYCRAFT_KEY_DISCARD:
        plan.discard = true;
        plan.prompt_repeat = !on_app && (capture_active || recording_ready);
        break;
    case SAYCRAFT_KEY_BACK:
        plan.discard = true;
        plan.back_to_conv = on_app;
        break;
    default:
        break;
    }
    return plan;
}

bool saycraft_should_show_listening(bool pressed, uint32_t held_ms, bool already_listening)
{
    return pressed && !already_listening && held_ms >= SAYCRAFT_KEY_HOLD_MS;
}

saycraft_idle_message_t saycraft_idle_update(saycraft_idle_t *state, int64_t now_us, bool eligible)
{
    enum { TIP_INTERVAL_US = 20000000, TIP_DURATION_US = 5000000 };
    if (!eligible) {
        state->next_tip_us = 0;
        state->tip_until_us = 0;
        return SAYCRAFT_IDLE_NONE;
    }
    if (!state->welcomed) {
        state->welcomed = true;
        state->next_tip_us = now_us + TIP_INTERVAL_US;
        return SAYCRAFT_IDLE_WELCOME;
    }
    if (!state->next_tip_us) state->next_tip_us = now_us + TIP_INTERVAL_US;
    if (now_us >= state->next_tip_us) {
        state->tip = state->tip < SAYCRAFT_IDLE_TALK || state->tip >= SAYCRAFT_IDLE_BATTERY
            ? SAYCRAFT_IDLE_TALK : state->tip + 1;
        state->tip_until_us = now_us + TIP_DURATION_US;
        state->next_tip_us = now_us + TIP_INTERVAL_US;
    }
    return now_us < state->tip_until_us ? state->tip : SAYCRAFT_IDLE_NONE;
}
