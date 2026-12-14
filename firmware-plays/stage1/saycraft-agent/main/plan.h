/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "key.h"

/** What one gesture decision asks the application to do. */
typedef struct {
    bool start_capture;   /* begin recording on the debounced down edge */
    bool show_listening;  /* switch to the listening conversation view */
    bool send;            /* hand the finished recording to the model */
    bool discard;         /* drop the capture and send nothing */
    bool prompt_repeat;   /* a short tap in conversation asks the user to hold and speak */
    bool back_to_conv;    /* leave the generated app for the conversation */
} saycraft_plan_t;

/**
 * Maps one key decision to application actions.
 * @param event Decision from saycraft_key_step().
 * @param on_app True while a generated app owns the screen.
 * @param capture_active True while a capture is owned and not yet finished.
 * @param recording_ready True once the recording finished on its own (for example at the 8 s cap).
 * @returns The actions to apply. A down edge never changes the screen; only a committed hold, a
 *          double click or an explicit return affordance does.
 */
saycraft_plan_t saycraft_plan(saycraft_key_event_t event, bool on_app, bool capture_active,
                              bool recording_ready);

/**
 * Decides whether a press has been held long enough to show the listening view.
 * @param pressed True while the capture-owning press is down.
 * @param held_ms Milliseconds since the debounced down edge.
 * @param already_listening True once the listening view is already shown.
 * @returns True when the listening view should be shown now.
 */
bool saycraft_should_show_listening(bool pressed, uint32_t held_ms, bool already_listening);

typedef enum {
    SAYCRAFT_IDLE_NONE,
    SAYCRAFT_IDLE_WELCOME,
    SAYCRAFT_IDLE_TALK,
    SAYCRAFT_IDLE_TIMER,
    SAYCRAFT_IDLE_MAZE,
    SAYCRAFT_IDLE_BATTERY,
} saycraft_idle_message_t;

typedef struct {
    bool welcomed;
    int64_t next_tip_us, tip_until_us;
    saycraft_idle_message_t tip;
} saycraft_idle_t;

/** Schedules the boot welcome and periodic tips while the connected conversation is idle. */
saycraft_idle_message_t saycraft_idle_update(saycraft_idle_t *state, int64_t now_us, bool eligible);
