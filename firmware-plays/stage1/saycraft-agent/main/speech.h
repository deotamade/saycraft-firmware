/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct saycraft_speech saycraft_speech_t;

/** Consumes a block of mono 16 kHz PCM on the WebSocket task before returning. */
typedef esp_err_t (*saycraft_audio_sink_t)(const int16_t *samples, size_t count, void *context);

/**
 * Starts connecting to MiniMax in the background. One voice task owns the session and its send operations.
 * @param session Receives the owned handle on success.
 * @param voice_id MiniMax system voice identifier, valid until close.
 * @param canceled Tests whether the owner canceled playback. May be NULL.
 * @param output Receives each PCM block in order. It must use bounded waits.
 * @param context Passed to output. It must remain valid until close returns.
 * @returns ESP_OK when the connection task starts, or a credential, allocation, or startup error.
 */
esp_err_t saycraft_speech_open(saycraft_speech_t **session, const char *voice_id, bool (*canceled)(void *),
                              saycraft_audio_sink_t output, void *context);

/**
 * Sends one UTF-8 fragment. The first send waits for synthesis to become ready. After a failure,
 * close the session without replaying partial speech.
 * @param session Open synthesis session.
 * @param fragment Non-empty text, including any model punctuation.
 * @returns ESP_OK on send, or a transport, allocation, or output error.
 */
esp_err_t saycraft_speech_send(saycraft_speech_t *session, const char *fragment);

/**
 * Finishes synthesis and waits for any buffered text to produce its audio.
 * @param session Open session with at least one fragment sent.
 * @returns ESP_OK after audio was delivered, or an error if synthesis or delivery failed.
 */
esp_err_t saycraft_speech_finish(saycraft_speech_t *session);

/**
 * Stops the connection and waits for its output callback to return.
 * @param session Owned session, or NULL.
 */
void saycraft_speech_close(saycraft_speech_t *session);
