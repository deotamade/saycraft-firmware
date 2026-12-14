/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "reply.h"

#define SAYCRAFT_REMINDER_TITLE_BYTES 49
#define SAYCRAFT_REMINDER_LIMIT 6

typedef struct {
    uint32_t id;
    uint8_t language;
    char title[SAYCRAFT_REMINDER_TITLE_BYTES];
} saycraft_reminder_alert_t;

typedef struct {
    saycraft_reminder_alert_t next;
    int minute, next_minute;
    unsigned count;
    uint16_t marks[SAYCRAFT_REMINDER_LIMIT];
} saycraft_reminder_clock_t;

/** Copy the wall-clock minute, reminder dial marks, and first due title without holding the store lock. */
bool saycraft_reminder_clock(saycraft_reminder_clock_t *clock, int64_t now_us);

/** Format the spoken reminder in the original request language. */
void saycraft_reminder_voice(const saycraft_reminder_alert_t *alert, char out[SAYCRAFT_TEXT_MAX]);

/** Load the reminder store and the last known badge timezone. Runs once before voice and UI polling. */
void saycraft_reminders_init(void);

/** Start SNTP on the first working Wi-Fi connection, with retry on initialization failure. */
void saycraft_reminders_online(void);

/** Prompt a new IP lookup when the next Wi-Fi connection reaches idle. */
void saycraft_reminders_disconnected(void);

/** Refresh the current network’s timezone in a bounded background task if due. */
bool saycraft_reminders_refresh(int64_t now_us);

/** Describe the synchronized device time and its UTC offset, or identify unavailable fields. */
void saycraft_clock_context(char *out, size_t size);

/** Apply one model command. A batch of creations is validated in full and saved together before confirmation. */
void saycraft_reminder_command(const char *arguments, const char *transcript, saycraft_reply_t *reply);

/** Recover missed reminders and return the earliest due reminder that still needs an alert. */
bool saycraft_reminder_due(int64_t now_us, saycraft_reminder_alert_t *alert);

/** Remove a reminder after the local audio service reports a completed alert. */
bool saycraft_reminder_delivered(uint32_t id);
