/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include "lvgl.h"
#include "reminders.h"

/** Attach the transparent face and dial above the conversation orb on the LVGL task. */
void saycraft_standby_init(lv_obj_t *screen);

/** Update the face and dial. When animate is false, let the current glance finish at center. */
void saycraft_standby_update(bool visible, bool with_dial, bool animate, const saycraft_reminder_clock_t *clock,
                             int radius, int64_t now_us);
