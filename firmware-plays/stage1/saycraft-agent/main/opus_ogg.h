/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

/* Encodes mono 16 kHz PCM. The caller owns the returned PSRAM buffer. */
esp_err_t opus_ogg_encode(const int16_t *pcm, size_t count, uint8_t **out, size_t *size);
