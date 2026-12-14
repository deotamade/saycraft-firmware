/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SAYCRAFT_CLOCK_MIN_EPOCH INT64_C(1704067200)
#define SAYCRAFT_OFFSET_UNKNOWN 1440

/** Convert an exact YYYY-MM-DD HH:MM wall time and signed UTC offset in minutes to Unix seconds. */
bool saycraft_reminder_epoch(const char *local, int offset_minutes, int64_t *epoch);

/** Use the boot-local monotonic deadline for a relative reminder, or its persisted UTC deadline. */
bool saycraft_reminder_elapsed(int64_t epoch, int64_t monotonic_us, int64_t wall, int64_t now_us);

typedef enum {
    SAYCRAFT_REMINDER_ENGLISH = 1,
    SAYCRAFT_REMINDER_MANDARIN,
    SAYCRAFT_REMINDER_JAPANESE,
} saycraft_reminder_language_t;

/** Format the spoken time for a saved reminder. Short relative delays use conversational wording. */
void saycraft_reminder_spoken_time(char *out, size_t size, saycraft_reminder_language_t language,
                                  int64_t epoch, int64_t wall, int minutes, bool relative);
