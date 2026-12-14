/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stddef.h>
#include "esp_err.h"

/** NVS namespace and key that hold this app's own MiniMax credential. */
#define SAYCRAFT_CRED_NAMESPACE "saycraft"
#define SAYCRAFT_CRED_KEY "minimax_key"
/** Credential buffer capacity, including the terminator. */
#define SAYCRAFT_CRED_MAX 128

/**
 * Reads the per-app credential without touching station credentials or any other namespace.
 * @param out Destination of SAYCRAFT_CRED_MAX bytes.
 * @returns ESP_OK with a non-empty key, ESP_ERR_NOT_FOUND when no key is provisioned, or the NVS
 *          error for a failed read.
 */
esp_err_t saycraft_creds_load(char *out);

/**
 * Loads the embedded QuickJS credential or the Lua credential from NVS.
 * Private Lua test images can supply a fallback.
 * @param key Destination of SAYCRAFT_CRED_MAX bytes.
 * @returns ESP_OK when a credential is available, or ESP_ERR_NOT_FOUND.
 */
esp_err_t saycraft_minimax_load_key(char key[SAYCRAFT_CRED_MAX]);
