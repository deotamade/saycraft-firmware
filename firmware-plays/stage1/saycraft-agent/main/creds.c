/* SPDX-License-Identifier: Apache-2.0 */
#include "creds.h"

#include <string.h>
#include "nvs.h"

esp_err_t saycraft_creds_load(char *out)
{
    out[0] = 0;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(SAYCRAFT_CRED_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) return err;
    size_t size = SAYCRAFT_CRED_MAX;
    err = nvs_get_str(handle, SAYCRAFT_CRED_KEY, out, &size);
    nvs_close(handle);
    if (err == ESP_OK && !out[0]) err = ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) out[0] = 0;
    return err;
}

#if defined(SAYCRAFT_JS_FIRMWARE) || defined(SAYCRAFT_PRIVATE_TEST_KEY)
#include "minimax_private.h"
_Static_assert(sizeof("" SAYCRAFT_MINIMAX_KEY) > 1 &&
               sizeof("" SAYCRAFT_MINIMAX_KEY) <= SAYCRAFT_CRED_MAX,
               "SAYCRAFT_MINIMAX_KEY must contain 1 to 127 bytes");
#else
#define SAYCRAFT_MINIMAX_KEY ""
#endif

esp_err_t saycraft_minimax_load_key(char key[SAYCRAFT_CRED_MAX])
{
#ifndef SAYCRAFT_JS_FIRMWARE
    if (saycraft_creds_load(key) == ESP_OK) return ESP_OK;
    if (!SAYCRAFT_MINIMAX_KEY[0]) return ESP_ERR_NOT_FOUND;
#endif
    memcpy(key, SAYCRAFT_MINIMAX_KEY, sizeof(SAYCRAFT_MINIMAX_KEY));
    return ESP_OK;
}
