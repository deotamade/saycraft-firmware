/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "minimax.h"

/** Decode a bounded JPEG to a 360x360 PSRAM buffer. The caller owns the result. */
uint16_t *saycraft_decode_cover(const uint8_t *bytes, size_t size);

#ifndef SAYCRAFT_JS_FIRMWARE
/** Fetch the forecast for a complete weather tool call. */
void saycraft_lookup_weather(const char *arguments, saycraft_reply_t *reply);
#endif

/** Generate and open one cover on the worker. The reply distinguishes generation and opening failures.
 * A successful cover transfers PSRAM ownership to the caller. */
void saycraft_generate_image(const char *endpoint, const char *key, const char *arguments,
                             saycraft_reply_t *reply, const saycraft_sink_t *sink);

#ifdef SAYCRAFT_JS_FIRMWARE
/** Resolve the current public network’s UTC offset over HTTPS. */
bool saycraft_lookup_ip_offset(int *minutes);

/** Speakable answer from a completed MiniMax search, or a localized failure when verification fails. */
bool saycraft_search_web(const char *key, const char *arguments, const char *transcript,
                         saycraft_reply_t *reply, const saycraft_sink_t *sink);
#endif
