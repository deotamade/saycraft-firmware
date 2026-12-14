/* SPDX-License-Identifier: Apache-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "reminder_time.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static int digits(const char *value, unsigned count)
{
    int number = 0;
    for (unsigned i = 0; i < count; i++) {
        if (value[i] < '0' || value[i] > '9') return -1;
        number = number * 10 + value[i] - '0';
    }
    return number;
}

static int days_before_year(int year)
{
    const int previous = year - 1;
    return previous * 365 + previous / 4 - previous / 100 + previous / 400;
}

bool saycraft_reminder_epoch(const char *local, int offset_minutes, int64_t *epoch)
{
    if (!local || strlen(local) != 16 || local[4] != '-' || local[7] != '-' ||
        local[10] != ' ' || local[13] != ':' || offset_minutes < -720 || offset_minutes > 840) return false;
    const int year = digits(local, 4);
    const int month = digits(local + 5, 2);
    const int day = digits(local + 8, 2);
    const int hour = digits(local + 11, 2);
    const int minute = digits(local + 14, 2);
    if (year < 2024 || year > 2099 || month < 1 || month > 12 || day < 1 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;
    const bool leap = days_before_year(year + 1) - days_before_year(year) == 366;
    const int days_in_month[] = {31, leap ? 29 : 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day > days_in_month[month - 1]) return false;
    int days = days_before_year(year) - days_before_year(1970) + day - 1;
    for (int i = 0; i < month - 1; i++) days += days_in_month[i];
    *epoch = ((int64_t)days * 1440 + hour * 60 + minute - offset_minutes) * 60;
    return true;
}

bool saycraft_reminder_elapsed(int64_t epoch, int64_t monotonic_us, int64_t wall, int64_t now_us)
{
    return monotonic_us ? now_us >= monotonic_us : wall >= SAYCRAFT_CLOCK_MIN_EPOCH && wall >= epoch;
}

void saycraft_reminder_spoken_time(char *out, size_t size, saycraft_reminder_language_t language,
                                  int64_t epoch, int64_t wall, int minutes, bool relative)
{
    const bool zh = language == SAYCRAFT_REMINDER_MANDARIN;
    const bool ja = language == SAYCRAFT_REMINDER_JAPANESE;
    const int64_t delay = epoch - wall;
    if (relative && delay > 0 && delay < 60) {
        snprintf(out, size, "%s", zh ? "一会儿" : ja ? "もうすぐ" : "in a moment");
        return;
    }
    if (relative && delay >= 60 && delay < 3600 && delay % 60 == 0) {
        const int count = delay / 60;
        if (zh || ja) snprintf(out, size, "%d分%s", count, zh ? "钟后" : "後に");
        else snprintf(out, size, "in %d minute%s", count, count == 1 ? "" : "s");
        return;
    }

    const time_t local = epoch + minutes * 60;
    struct tm stamp;
    if (minutes == SAYCRAFT_OFFSET_UNKNOWN || !gmtime_r(&local, &stamp)) {
        snprintf(out, size, "%s", zh ? "到时候" : ja ? "予定の時刻に" : "at the scheduled time");
        return;
    }

    const int days = local / 86400 - (wall + minutes * 60) / 86400;
    char day[32] = "";
    if (days == 1) {
        snprintf(day, sizeof(day), "%s", zh ? "明天" : ja ? "明日" : "tomorrow ");
    } else if (days != 0) {
        if (zh || ja) snprintf(day, sizeof(day), "%d月%d%s", stamp.tm_mon + 1, stamp.tm_mday, zh ? "号" : "日");
        else strftime(day, sizeof(day), "on %b %e ", &stamp);
    }

    const int hour = stamp.tm_hour;
    const int minute = stamp.tm_min;
    const int hour12 = (hour + 11) % 12 + 1;
    if (zh) {
        const char *period = hour < 6 ? "凌晨" : hour < 12 ? "上午" : hour == 12 ? "中午" : hour < 18 ? "下午" : "晚上";
        char part[16] = "";
        if (minute == 30) snprintf(part, sizeof(part), "半");
        else if (minute != 0) snprintf(part, sizeof(part), "%s%d分", minute < 10 ? "零" : "", minute);
        snprintf(out, size, "%s%s%d点%s", day, period, hour12, part);
    } else if (ja) {
        char part[16] = "";
        if (minute != 0) snprintf(part, sizeof(part), "%d分", minute);
        snprintf(out, size, "%s%d時%sに", day, hour, part);
    } else {
        snprintf(out, size, "%sat %d:%02d %s", day, hour12, minute, hour < 12 ? "AM" : "PM");
    }
}
