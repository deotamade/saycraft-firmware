/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdint.h>
#include "lvgl.h"

/** Open an expiring local upload page for the connected station address. */
lv_obj_t *saycraft_cover_panel_open(const char *ip, lv_event_cb_t close_button);

/** Take ownership of the decoded upload, or NULL while waiting. */
uint16_t *saycraft_cover_panel_take(void);

/** Invalidate the page, stop HTTP and release any unclaimed upload. */
void saycraft_cover_panel_close(void);

/** Whether the upload session has passed its deadline. */
bool saycraft_cover_panel_expired(void);
