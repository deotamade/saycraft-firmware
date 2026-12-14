/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "reply.h"
#include "scene.h"

/** Turns of plain conversation replayed to the model after the system prompt. */
#define SAYCRAFT_HISTORY_TURNS 4

/** Recognition and app creation milestones for the current turn. */
typedef enum {
    SAYCRAFT_ENCODING,
    SAYCRAFT_RECOGNIZING,
    SAYCRAFT_INPUT_FINISHED,
    SAYCRAFT_MAKING_APP,
    SAYCRAFT_CREATING_IMAGE,
    SAYCRAFT_CHECKING_WEATHER,
    SAYCRAFT_OPENING_IMAGE,
#ifdef SAYCRAFT_JS_FIRMWARE
    SAYCRAFT_SEARCHING_WEB,
#endif
} saycraft_turn_stage_t;

#define SAYCRAFT_TRANSCRIPT_MAX 2048

/** Callbacks invoked on the worker task; they must not touch LVGL. */
typedef struct {
    /** Milestones for voice preparation and the conversation orb. */
    void (*turn_stage)(saycraft_turn_stage_t stage, void *user);
    /** Current UTF-8 transcription accumulated from provider fragments. */
    void (*transcript)(const char *text, void *user);
    /** One complete action acknowledgment to synthesize immediately. */
    void (*acknowledge)(const char *text, void *user);
    /** One UTF-8 fragment to send to the synthesizer. */
    void (*speech)(const char *text, void *user);
    /** Reports whether the user interrupted this turn. */
    bool (*canceled)(void *user);
    void *user;
    /** Reuse this transcript to retry a rejected app with a simpler model request. NULL runs speech recognition. */
    const char *retry_transcript;
    /** Static diagnostic from the failed attempt. Optional for a retry. */
    const char *retry_diagnostic;
    /** Stable source of the rejected app, when the model returned a complete candidate. */
    const char *retry_source;
#ifdef SAYCRAFT_JS_FIRMWARE
    bool current_bottle; /* The active creation used a visible bottle. */
#endif
} saycraft_sink_t;

/**
 * Runs one voice turn: encode, transcribe, then ask the model for a typed decision.
 * Runs on the worker task and owns the HTTP client for the whole call.
 * @param samples Recorded mono 16 kHz PCM; must stay valid for the call.
 * @param count Number of samples.
 * @param current_lua Lua of the app on screen, or NULL/empty when none is installed. It is sent as
 *        context so an explicit revision request can edit it.
 * @param reply Receives the decision; the caller owns the storage, which must not sit on a small
 *        task stack.
 * @param sink Callbacks for turn milestones and speech fragments.
 * @returns ESP_OK with a reply, app, or no-speech outcome, ESP_ERR_NOT_FOUND without a credential,
 *          ESP_ERR_INVALID_SIZE for an empty recording, ESP_ERR_INVALID_RESPONSE for a malformed
 *          or truncated reply, or the transport error.
 */
esp_err_t saycraft_minimax_turn(const int16_t *samples, size_t count, const char *current_lua,
                                saycraft_reply_t *reply, const saycraft_sink_t *sink);

/** Appends one plain-text exchange to the bounded conversation replay. */
void saycraft_minimax_remember(const char *user_text, const char *assistant_text);
