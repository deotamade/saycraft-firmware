/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "reply.h"

/** Actions available to the badge voice model. */
typedef enum {
    SAYCRAFT_ACTION_NONE,
    SAYCRAFT_ACTION_APP,
    SAYCRAFT_ACTION_IMAGE,
    SAYCRAFT_ACTION_WEATHER,
    SAYCRAFT_ACTION_PANEL,
    SAYCRAFT_ACTION_BATTERY,
#ifdef SAYCRAFT_JS_FIRMWARE
    SAYCRAFT_ACTION_SEARCH,
    SAYCRAFT_ACTION_REMINDERS,
#endif
} saycraft_action_t;

#define SAYCRAFT_TASK_ACK "Got it. I'll make that."

#ifdef SAYCRAFT_JS_FIRMWARE
/** Reports whether the transcript explicitly asks to create a tap-to-fly bird game. */
bool saycraft_tap_flight_request(const char *transcript);
#endif

/** Returns the action matching a complete provider tool name. */
saycraft_action_t saycraft_action_from_tool(const char *name);

/** Claims the turn's first acknowledgment and returns its localized text, or NULL after speech. */
const char *saycraft_claim_action_ack(saycraft_action_t action, const char *transcript,
                                    bool already_spoke, bool *claimed);

/** Writes a localized battery reply using a 0–100 percent reading or an unavailable value. */
void saycraft_battery_reply(const char *transcript, int percent, saycraft_reply_t *reply);

/**
 * Reads one chat completion body and classifies the model's decision.
 * @param body Complete JSON response text; must be NUL terminated.
 * @param reply Receives the decision; cleared first.
 * @returns true for a plain text answer or a single complete show_app tool call, false for a
 *          malformed, truncated, multi-call or unknown-tool response. Nothing is logged.
 */
bool saycraft_parse_decision(const char *body, saycraft_reply_t *reply);

/**
 * Reads bounded application source from a complete show_app argument object.
 * @param args Complete JSON tool arguments.
 * @param reply Receives the app after validation.
 * @returns True when the selected runtime’s source is present and within the application limit.
 */
bool saycraft_parse_tool_args(const char *args, saycraft_reply_t *reply);

/**
 * Recognizes explicit creation or edit requests that can receive an immediate acknowledgment.
 * @param transcript Complete ASR text.
 * @returns True for an explicit request; the model still decides whether to make an app.
 */
bool saycraft_early_ack(const char *transcript);

/**
 * Checks whether an ASR transcript contains more than whitespace and punctuation.
 * @param transcript Complete UTF-8 ASR result.
 * @returns True when there is content to submit to the model.
 */
bool saycraft_has_transcript(const char *transcript);

/** Choose a local spoken prompt for English, Chinese, or Japanese from the latest UTF-8 transcript. */
const char *saycraft_pick_language(const char *transcript, const char *english,
                                  const char *chinese, const char *japanese);

#ifdef SAYCRAFT_JS_FIRMWARE
/** Standard plays that a plain voice request can open without model generation. */
typedef enum {
    SAYCRAFT_STANDARD_NONE, SAYCRAFT_STANDARD_POMODORO, SAYCRAFT_STANDARD_RABBIT,
    SAYCRAFT_STANDARD_LANTERN_FLIGHT,
} saycraft_standard_play_t;

/** Matches a request to open or create a standard play, leaving customized requests to the model. */
saycraft_standard_play_t saycraft_standard_play(const char *transcript);

/** Recognizes explicit reminder or timezone requests whose confirmation must come from the badge. */
bool saycraft_reminder_request(const char *transcript);

/** Recognizes requests for recent news that must go through the web search service. */
bool saycraft_recent_news_request(const char *transcript);

typedef enum { SAYCRAFT_VESSEL_DEFAULT, SAYCRAFT_VESSEL_SCREEN, SAYCRAFT_VESSEL_BOTTLE } saycraft_vessel_choice_t;

/** Classifies the latest spoken request's explicit container choice. */
saycraft_vessel_choice_t saycraft_requested_vessel(const char *transcript);
#endif
