// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "lvgl.h"

/** Opens the local MiniMax International key editor and returns to back when closed. */
void pocket_key_panel_open(lv_obj_t *back);

/** Reports whether the key editor owns the screen. */
bool pocket_key_panel_active(void);
