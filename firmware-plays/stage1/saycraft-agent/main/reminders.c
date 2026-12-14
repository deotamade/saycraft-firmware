/* SPDX-License-Identifier: Apache-2.0 */
#include "reminders.h"

#include "decide.h"
#include "lookup.h"
#include "reminder_time.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#define REMINDER_NS "saycraft_tasks"
#define REMINDER_KEY "oneshot_v1"
#define REMINDER_COUNT SAYCRAFT_REMINDER_LIMIT
#define REMINDER_ZONE_KEY "ip_offset"
#define REMINDER_MAX_EPOCH INT64_C(4102444800)

typedef struct {
    int64_t due_epoch;
    uint32_t id;
    uint8_t missed;
    char title[SAYCRAFT_REMINDER_TITLE_BYTES];
    uint8_t language, reserved;
} reminder_t;

typedef struct {
    uint32_t last_id;
    int32_t offset_minutes;
    reminder_t records[REMINDER_COUNT];
} reminder_store_t;

_Static_assert(sizeof(reminder_t) == 64 && sizeof(reminder_store_t) == 392,
               "oneshot_v1 fields must keep their persisted sizes");

static reminder_store_t store = { .offset_minutes = SAYCRAFT_OFFSET_UNKNOWN };
static int64_t relative_deadlines_us[REMINDER_COUNT];
static nvs_handle_t handle;
static SemaphoreHandle_t lock;
static atomic_int offset = SAYCRAFT_OFFSET_UNKNOWN;
static bool ready, recovered, clock_started;
static atomic_bool zone_busy;
static atomic_uint zone_epoch, zone_retry_at;

static bool valid_offset(int minutes)
{
    return minutes >= -720 && minutes <= 840;
}

static bool valid_title(const char *title)
{
    if (!title || !title[strspn(title, " ")] || strlen(title) >= SAYCRAFT_REMINDER_TITLE_BYTES) return false;
    for (const unsigned char *p = (const unsigned char *)title; *p; p++) {
        if (*p < ' ' || *p == 127) return false;
    }
    return true;
}

static bool valid_store(const reminder_store_t *record)
{
    if (record->offset_minutes != SAYCRAFT_OFFSET_UNKNOWN && !valid_offset(record->offset_minutes)) return false;
    for (unsigned i = 0; i < REMINDER_COUNT; i++) {
        const reminder_t *entry = &record->records[i];
        if (!entry->id) continue;
        if (entry->id > record->last_id || entry->missed > 1 || entry->language > 3 ||
            entry->due_epoch < SAYCRAFT_CLOCK_MIN_EPOCH || entry->due_epoch > REMINDER_MAX_EPOCH ||
            !memchr(entry->title, 0, sizeof(entry->title)) || !valid_title(entry->title)) return false;
        for (unsigned j = 0; j < i; j++) if (record->records[j].id == entry->id) return false;
    }
    return true;
}

void saycraft_reminders_init(void)
{
    lock = xSemaphoreCreateMutex();
    if (!lock) {
        ESP_LOGE("saycraft", "Reminder lock unavailable");
        return;
    }
    esp_err_t err = nvs_open(REMINDER_NS, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        size_t size = sizeof(store);
        err = nvs_get_blob(handle, REMINDER_KEY, &store, &size);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        else if (err == ESP_OK && (size != sizeof(store) || !valid_store(&store))) err = ESP_ERR_INVALID_RESPONSE;
        if (err != ESP_OK) nvs_close(handle);
    }
    if (err != ESP_OK) {
        ESP_LOGE("saycraft", "Reminders unavailable: %s", esp_err_to_name(err));
        return;
    }
    ready = true;
    int32_t minutes = store.offset_minutes;
    int32_t cached;
    if (nvs_get_i32(handle, REMINDER_ZONE_KEY, &cached) == ESP_OK && valid_offset(cached))
        minutes = cached;
    nvs_handle_t launcher;
    if (minutes == SAYCRAFT_OFFSET_UNKNOWN && nvs_open("launcher_clock", NVS_READONLY, &launcher) == ESP_OK) {
        int32_t seconds;
        if (nvs_get_i32(launcher, "utc_off", &seconds) == ESP_OK &&
            seconds % 60 == 0 && valid_offset(seconds / 60)) minutes = seconds / 60;
        nvs_close(launcher);
    }
    atomic_store(&offset, minutes);
}

void saycraft_reminders_online(void)
{
    if (clock_started) return;
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("cn.pool.ntp.org");
    const esp_err_t err = esp_netif_sntp_init(&config);
    clock_started = err == ESP_OK || err == ESP_ERR_INVALID_STATE;
    if (!clock_started) ESP_LOGW("saycraft", "Reminder clock could not start: %s", esp_err_to_name(err));
}

static void lookup_zone(void *generation)
{
    const unsigned epoch = (unsigned)(uintptr_t)generation;
    int minutes;
    const bool found = saycraft_lookup_ip_offset(&minutes);
    if (epoch == atomic_load(&zone_epoch)) {
        if (found) {
            const int previous = atomic_exchange(&offset, minutes);
            nvs_handle_t zone;
            if (previous != minutes && nvs_open(REMINDER_NS, NVS_READWRITE, &zone) == ESP_OK) {
                if (nvs_set_i32(zone, REMINDER_ZONE_KEY, minutes) == ESP_OK) (void)nvs_commit(zone);
                nvs_close(zone);
            }
            ESP_LOGI("saycraft", "IP timezone offset=%d minutes", minutes);
        } else {
            ESP_LOGW("saycraft", "IP timezone lookup unavailable; using last known offset");
        }
        const unsigned interval = found ? 6 * 3600 : 120;
        atomic_store(&zone_retry_at, esp_timer_get_time() / 1000000 + interval);
    }
    atomic_store(&zone_busy, false);
    vTaskDelete(NULL);
}

void saycraft_reminders_disconnected(void)
{
    atomic_fetch_add(&zone_epoch, 1);
    atomic_store(&zone_retry_at, 0);
}

bool saycraft_reminders_refresh(int64_t now_us)
{
    if (atomic_load(&zone_busy)) return true;
    if ((uint64_t)now_us / 1000000 < atomic_load(&zone_retry_at)) return false;
    atomic_store(&zone_busy, true);
    const unsigned epoch = atomic_load(&zone_epoch);
    if (xTaskCreate(lookup_zone, "saycraft_zone", 6144, (void *)(uintptr_t)epoch, 2, NULL) == pdPASS)
        return true;
    atomic_store(&zone_busy, false);
    atomic_store(&zone_retry_at, now_us / 1000000 + 120);
    return false;
}

static void copy_alert(saycraft_reminder_alert_t *alert, const reminder_t *entry)
{
    alert->id = entry->id;
    alert->language = entry->language;
    memcpy(alert->title, entry->title, sizeof(alert->title));
}

bool saycraft_reminder_clock(saycraft_reminder_clock_t *clock, int64_t now_us)
{
    if (!lock || xSemaphoreTake(lock, 0) != pdTRUE) return false;
    *clock = (saycraft_reminder_clock_t){ .minute = -1, .next_minute = -1 };
    const int offset_minutes = atomic_load(&offset);
    const time_t wall = time(NULL);
    const bool known = wall >= SAYCRAFT_CLOCK_MIN_EPOCH && valid_offset(offset_minutes);
    if (known) clock->minute = (wall / 60 + offset_minutes) % 1440;
    const reminder_t *next = NULL;
    int64_t next_epoch = INT64_MAX;
    if (ready) for (unsigned i = 0; i < REMINDER_COUNT; i++) {
        const reminder_t *entry = &store.records[i];
        if (!entry->id || entry->missed) continue;
        const int64_t remaining_us = relative_deadlines_us[i] - now_us;
        const int64_t epoch = relative_deadlines_us[i]
            ? wall + (remaining_us > 0 ? (remaining_us + 999999) / 1000000 : 0) : entry->due_epoch;
        if (epoch < next_epoch) {
            next = entry;
            next_epoch = epoch;
        }
        clock->marks[clock->count++] = known ? (epoch / 60 + offset_minutes) % 1440 : UINT16_MAX;
    }
    if (next) {
        copy_alert(&clock->next, next);
        if (known) clock->next_minute = (next_epoch / 60 + offset_minutes) % 1440;
    }
    xSemaphoreGive(lock);
    return true;
}

void saycraft_reminder_voice(const saycraft_reminder_alert_t *alert, char out[SAYCRAFT_TEXT_MAX])
{
    unsigned language = alert->language;
    if (!language) language = (unsigned)(*saycraft_pick_language(alert->title, "1", "2", "3") - '0');
    static const char *const formats[] = {
        "It's time for your reminder. %s.", "时间到了，记得%s。", "リマインダーです。%sの時間です。",
    };
    if (language == 2 && !strcmp(alert->title, "喝水"))
        snprintf(out, SAYCRAFT_TEXT_MAX, "该喝水了，喝两口水，休息一下吧。");
    else
        snprintf(out, SAYCRAFT_TEXT_MAX, formats[language - 1], alert->title);
}

static void format_time(int64_t epoch, int minutes, char *out, size_t size)
{
    const time_t local = epoch + (valid_offset(minutes) ? minutes * 60 : 0);
    struct tm stamp;
    const size_t bytes = gmtime_r(&local, &stamp) ? strftime(out, size, "%Y-%m-%d %H:%M", &stamp) : 0;
    if (bytes < size)
        snprintf(out + bytes, size - bytes, " UTC%c%02d:%02d", minutes < 0 ? '-' : '+',
                 valid_offset(minutes) ? abs(minutes) / 60 : 0, valid_offset(minutes) ? abs(minutes) % 60 : 0);
}

void saycraft_clock_context(char *out, size_t size)
{
    const time_t wall = time(NULL);
    const int minutes = atomic_load(&offset);
    if (wall < SAYCRAFT_CLOCK_MIN_EPOCH) {
        snprintf(out, size, "unsynchronized");
        return;
    }
    format_time(wall, minutes, out, size);
    if (!valid_offset(minutes)) {
        const size_t used = strlen(out);
        snprintf(out + used, size - used, " (device local timezone unset)");
    }
}

/* Access to the store and its boot-local deadlines is serialized by lock. */
static bool save(const reminder_store_t *next)
{
    esp_err_t err = nvs_set_blob(handle, REMINDER_KEY, next, sizeof(*next));
    if (err == ESP_OK) err = nvs_commit(handle);
    if (err != ESP_OK) {
        ready = false;
        ESP_LOGE("saycraft", "Reminder storage state uncertain; stopped until restart: %s", esp_err_to_name(err));
        return false;
    }
    store = *next;
    return true;
}

static bool recover(int64_t wall, int64_t now_us)
{
    if (recovered) return true;
    if (wall < SAYCRAFT_CLOCK_MIN_EPOCH) return false;
    const int64_t boot_epoch = wall - now_us / 1000000;
    reminder_store_t next = store;
    bool changed = false;
    for (unsigned i = 0; i < REMINDER_COUNT; i++) {
        reminder_t *entry = &next.records[i];
        if (entry->id && !entry->missed && entry->due_epoch < boot_epoch) {
            entry->missed = 1;
            changed = true;
        }
    }
    recovered = !changed || save(&next);
    return recovered;
}

bool saycraft_reminder_due(int64_t now_us, saycraft_reminder_alert_t *alert)
{
    if (!lock || xSemaphoreTake(lock, 0) != pdTRUE) return false;
    const time_t wall = time(NULL);
    const reminder_t *due = NULL;
    if (ready && recover(wall, now_us)) {
        for (unsigned i = 0; i < REMINDER_COUNT; i++) {
            const reminder_t *entry = &store.records[i];
            if (entry->id && !entry->missed &&
                saycraft_reminder_elapsed(entry->due_epoch, relative_deadlines_us[i], wall, now_us) &&
                (!due || entry->due_epoch < due->due_epoch)) due = entry;
        }
        if (due) copy_alert(alert, due);
    }
    xSemaphoreGive(lock);
    return due != NULL;
}

bool saycraft_reminder_delivered(uint32_t id)
{
    if (!lock || xSemaphoreTake(lock, portMAX_DELAY) != pdTRUE) return false;
    bool ok = ready;
    if (ready) {
        reminder_store_t next = store;
        for (unsigned i = 0; i < REMINDER_COUNT; i++) {
            if (next.records[i].id != id) continue;
            next.records[i] = (reminder_t){0};
            ok = save(&next);
            if (ok) relative_deadlines_us[i] = 0;
            break;
        }
    }
    xSemaphoreGive(lock);
    return ok;
}

typedef enum {
    REMINDER_INVALID, REMINDER_STORAGE, REMINDER_CLOCK, REMINDER_ZONE, REMINDER_PAST,
    REMINDER_MISSING, REMINDER_AMBIGUOUS, REMINDER_FULL, REMINDER_OK,
} command_status_t;

static const char *text_field(const cJSON *args, const char *name)
{
    return cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(args, name));
}

static bool integer_field(const cJSON *value, int min, int max, int *out)
{
    if (!cJSON_IsNumber(value) || value->valuedouble < min || value->valuedouble > max ||
        value->valuedouble != value->valueint) return false;
    *out = value->valueint;
    return true;
}

static bool make_list(char *out, const char *language)
{
    size_t used = 0;
    const int minutes = atomic_load(&offset);
    for (unsigned i = 0; i < REMINDER_COUNT; i++) {
        const reminder_t *entry = &store.records[i];
        if (!entry->id) continue;
        char when[48];
        format_time(entry->due_epoch, minutes, when, sizeof(when));
        const char *missed = !entry->missed ? "" :
            saycraft_pick_language(language, " (missed)", "（已错过）", "（未通知）");
        const int bytes = snprintf(out + used, SAYCRAFT_TEXT_MAX - used,
                                   "%s%s, %s%s", used ? ". " : "", entry->title, when, missed);
        if (bytes < 0 || (size_t)bytes >= SAYCRAFT_TEXT_MAX - used) {
            out[used] = 0;
            const char *more = saycraft_pick_language(language, ". There are more reminders.",
                                                      "。还有其他提醒。", "。ほかにもリマインダーがあります。");
            if (strlen(more) < SAYCRAFT_TEXT_MAX - used) strcpy(out + used, more);
            break;
        }
        used += bytes;
    }
    return used > 0;
}

static size_t title_stem(const char *title)
{
    const size_t length = strlen(title);
    static const char *const suffixes[] = {"提醒", " reminder", "のリマインダー"};
    for (unsigned i = 0; i < sizeof(suffixes) / sizeof(*suffixes); i++) {
        const size_t suffix = strlen(suffixes[i]);
        if (length > suffix && !strcasecmp(title + length - suffix, suffixes[i])) return length - suffix;
    }
    return length;
}

typedef struct {
    int64_t wall, now_us;
    int minutes;
    saycraft_reminder_language_t spoken;
} reminder_clock_t;

static command_status_t read_schedule(const cJSON *args, const reminder_clock_t *clock,
                                      bool allow_unchanged, int64_t *epoch, int64_t *deadline)
{
    if (clock->wall < SAYCRAFT_CLOCK_MIN_EPOCH) return REMINDER_CLOCK;
    const cJSON *delay_field = cJSON_GetObjectItemCaseSensitive(args, "delay_seconds");
    const cJSON *date_field = cJSON_GetObjectItemCaseSensitive(args, "local_time");
    if (delay_field && date_field) return REMINDER_INVALID;
    if (delay_field) {
        int delay;
        if (!integer_field(delay_field, 1, 365 * 86400, &delay)) return REMINDER_INVALID;
        *deadline = clock->now_us + INT64_C(1000000) * delay;
        *epoch = clock->wall + delay;
    } else if (date_field) {
        if (!valid_offset(clock->minutes)) return REMINDER_ZONE;
        if (!saycraft_reminder_epoch(cJSON_GetStringValue(date_field), clock->minutes, epoch))
            return REMINDER_INVALID;
        if (*epoch <= clock->wall) return REMINDER_PAST;
        *deadline = 0;
    } else if (!allow_unchanged) {
        return REMINDER_INVALID;
    }
    return REMINDER_OK;
}

static void confirm_one(char *out, const char *language, const reminder_clock_t *clock,
                        const reminder_t *entry, int64_t deadline)
{
    char when[64];
    saycraft_reminder_spoken_time(when, sizeof(when), clock->spoken, entry->due_epoch, clock->wall,
                                  clock->minutes, deadline != 0);
    const char *format = saycraft_pick_language(language, "Sure, I'll remind you %s about %.*s.",
                                               "好，%s提醒你%.*s。", "わかりました。%s「%.*s」のことをお知らせします。");
    snprintf(out, SAYCRAFT_TEXT_MAX, format, when, (int)title_stem(entry->title), entry->title);
}

static command_status_t stage_create(const cJSON *args, const reminder_clock_t *clock,
                                     reminder_store_t *next, int64_t deadlines[], int *created_slot)
{
    if (!cJSON_IsObject(args)) return REMINDER_INVALID;
    const char *title = text_field(args, "title");
    if (!valid_title(title)) return REMINDER_INVALID;

    int slot = -1, available = -1;
    for (int i = 0; i < REMINDER_COUNT; i++) {
        const reminder_t *other = &next->records[i];
        if ((!other->id || other->missed) &&
            (available < 0 || (!other->id && next->records[available].id))) available = i;
        if (!other->id || strcasecmp(title, other->title)) continue;
        if (!other->missed) return REMINDER_AMBIGUOUS;
        slot = i;
    }
    if (slot < 0) slot = available;
    if (slot < 0 || next->last_id == UINT32_MAX) return REMINDER_FULL;

    int64_t epoch = 0, deadline = 0;
    const command_status_t status = read_schedule(args, clock, false, &epoch, &deadline);
    if (status != REMINDER_OK) return status;
    reminder_t *entry = &next->records[slot];
    *entry = (reminder_t){.id = ++next->last_id, .due_epoch = epoch, .language = clock->spoken};
    snprintf(entry->title, sizeof(entry->title), "%s", title);
    deadlines[slot] = deadline;
    *created_slot = slot;
    return REMINDER_OK;
}

static command_status_t create_reminders(const cJSON *args, const cJSON *batch, const reminder_clock_t *clock,
                                         const char *language, char *out)
{
    if (batch && (!cJSON_IsArray(batch) || cJSON_GetObjectItemCaseSensitive(args, "title") ||
                  cJSON_GetObjectItemCaseSensitive(args, "delay_seconds") ||
                  cJSON_GetObjectItemCaseSensitive(args, "local_time"))) return REMINDER_INVALID;
    const int count = batch ? cJSON_GetArraySize(batch) : 1;
    if (count < 1) return REMINDER_INVALID;
    if (count > REMINDER_COUNT) return REMINDER_FULL;

    reminder_store_t next = store;
    int64_t deadlines[REMINDER_COUNT];
    memcpy(deadlines, relative_deadlines_us, sizeof(deadlines));
    int slot = -1;
    for (int i = 0; i < count; i++) {
        const cJSON *entry = batch ? cJSON_GetArrayItem(batch, i) : args;
        if (batch && cJSON_GetObjectItemCaseSensitive(entry, "operation")) return REMINDER_INVALID;
        const command_status_t status = stage_create(entry, clock, &next, deadlines, &slot);
        if (status != REMINDER_OK) return status;
    }

    if (!save(&next)) return REMINDER_STORAGE;
    memcpy(relative_deadlines_us, deadlines, sizeof(deadlines));
    if (count == 1) {
        confirm_one(out, language, clock, &next.records[slot], deadlines[slot]);
    } else {
        const char *format = saycraft_pick_language(language, "I saved %d reminders. You can ask me to list them.",
            "已保存%d条提醒。你可以问我有哪些提醒。", "%d件のリマインダーを保存しました。一覧を確認できます。");
        snprintf(out, SAYCRAFT_TEXT_MAX, format, count);
    }
    return REMINDER_OK;
}

static int find_reminder(const char *target)
{
    int alias = -1;
    const size_t stem = title_stem(target);
    for (int i = 0; i < REMINDER_COUNT; i++) {
        const reminder_t *other = &store.records[i];
        if (!other->id) continue;
        if (!strcasecmp(target, other->title)) return i;
        if (title_stem(other->title) == stem && !strncasecmp(target, other->title, stem))
            alias = alias == -1 ? i : -2;
    }
    return alias;
}

static command_status_t apply_command(const cJSON *args, const char *language, char *out)
{
    const char *operation = text_field(args, "operation");
    if (!operation) return REMINDER_INVALID;
    const cJSON *batch = cJSON_GetObjectItemCaseSensitive(args, "reminders");
    const bool create = !strcmp(operation, "create");
    if (batch && !create) return REMINDER_INVALID;
    const time_t wall = time(NULL);
    const int64_t now_us = esp_timer_get_time();
    if (wall >= SAYCRAFT_CLOCK_MIN_EPOCH && !recover(wall, now_us)) return REMINDER_STORAGE;
    if (!strcmp(operation, "list")) {
        if (!make_list(out, language))
            snprintf(out, SAYCRAFT_TEXT_MAX, "%s", saycraft_pick_language(language, "You have no saved reminders.",
                     "你还没有保存的提醒。", "保存されたリマインダーはありません。"));
        return REMINDER_OK;
    }

    const reminder_clock_t clock = {
        .wall = wall, .now_us = now_us, .minutes = atomic_load(&offset),
        .spoken = *saycraft_pick_language(language, "1", "2", "3") - '0',
    };
    if (create) return create_reminders(args, batch, &clock, language, out);

    reminder_store_t next = store;
    if (!strcmp(operation, "set_timezone")) {
        int minutes;
        if (!integer_field(cJSON_GetObjectItemCaseSensitive(args, "utc_offset_minutes"), -720, 840, &minutes))
            return REMINDER_INVALID;
        next.offset_minutes = minutes;
        if (!save(&next)) return REMINDER_STORAGE;
        atomic_store(&offset, minutes);
        snprintf(out, SAYCRAFT_TEXT_MAX, "%s UTC%c%02d:%02d.", saycraft_pick_language(language,
                 "Badge time zone set to", "徽章时区已设为", "バッジのタイムゾーンを設定しました。"),
                 minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60);
        return REMINDER_OK;
    }

    const bool cancel = !strcmp(operation, "cancel");
    const bool update = !strcmp(operation, "update");
    if (!cancel && !update) return REMINDER_INVALID;
    const char *title = text_field(args, "title");
    const char *target = text_field(args, "target");
    if (!valid_title(target) || (title && !valid_title(title))) return REMINDER_INVALID;

    const int slot = find_reminder(target);
    if (slot == -2) return REMINDER_AMBIGUOUS;
    if (slot < 0) return REMINDER_MISSING;
    if (update && title) {
        for (int i = 0; i < REMINDER_COUNT; i++) {
            const reminder_t *other = &next.records[i];
            if (i != slot && other->id && !strcasecmp(title, other->title)) return REMINDER_AMBIGUOUS;
        }
    }
    reminder_t *entry = &next.records[slot];
    if (cancel) {
        *entry = (reminder_t){0};
        if (!save(&next)) return REMINDER_STORAGE;
        relative_deadlines_us[slot] = 0;
        snprintf(out, SAYCRAFT_TEXT_MAX, "%s %s.", saycraft_pick_language(language, "Canceled",
                 "已取消提醒", "リマインダーを取り消しました。"), target);
        return REMINDER_OK;
    }

    int64_t deadline = relative_deadlines_us[slot];
    int64_t epoch = entry->due_epoch;
    const bool allow_unchanged = title && !entry->missed && entry->due_epoch > wall;
    const command_status_t status = read_schedule(args, &clock, allow_unchanged, &epoch, &deadline);
    if (status != REMINDER_OK) return status;
    /* A new delivery ID invalidates any audio prepared for the previous schedule. */
    if (next.last_id == UINT32_MAX) return REMINDER_FULL;
    entry->id = ++next.last_id;
    entry->due_epoch = epoch;
    entry->missed = 0;
    if (title) {
        snprintf(entry->title, sizeof(entry->title), "%s", title);
        entry->language = clock.spoken;
    }
    if (!save(&next)) return REMINDER_STORAGE;
    relative_deadlines_us[slot] = deadline;
    confirm_one(out, language, &clock, entry, deadline);
    return REMINDER_OK;
}

void saycraft_reminder_command(const char *arguments, const char *transcript, saycraft_reply_t *reply)
{
    cJSON *args = cJSON_ParseWithOpts(arguments, NULL, true);
    command_status_t status = REMINDER_STORAGE;
    if (lock && xSemaphoreTake(lock, portMAX_DELAY) == pdTRUE) {
        if (ready) status = apply_command(args, transcript, reply->text);
        xSemaphoreGive(lock);
    }
    cJSON_Delete(args);
    reply->kind = SAYCRAFT_REPLY_TEXT;

    static const char *const failure[][3] = {
        [REMINDER_INVALID] = {"Give each reminder a title and a specific date and time, or say how long to wait.",
                             "请为每条提醒说清标题和日期时间，或说明要等多久。",
                             "リマインダーの件名と日時、または待ち時間を教えてください。"},
        [REMINDER_STORAGE] = {"Reminder storage needs a restart. After restarting, check your reminders.",
                             "提醒存储需要重启才能恢复。重启后请查看提醒。",
                             "リマインダーの保存先を確認できません。再起動後、一覧を確認してください。"},
        [REMINDER_CLOCK] = {"The badge clock hasn't synchronized yet. Connect to Wi-Fi and try again.",
                           "徽章还没校时。请连接 Wi-Fi，等校时后再试。",
                           "時計が同期されていません。Wi-Fi に接続してからもう一度お試しください。"},
        [REMINDER_ZONE] = {"What time zone should the badge use? You can say, set my time zone to Beijing time.",
                          "徽章该用哪个时区？你可以说，把我的时区设为北京时间。",
                          "バッジのタイムゾーンを設定してください。例えば、日本時間に設定してと言えます。"},
        [REMINDER_PAST] = {"That time has already passed. What time should I use?",
                          "那个时间已经过了。请告诉我新的时间。", "その時刻は過ぎています。新しい日時を教えてください。"},
        [REMINDER_MISSING] = {"I couldn't find a reminder with that title. Ask me to list your reminders.",
                             "我没找到这个标题的提醒。你可以先问我有哪些提醒。",
                             "その件名のリマインダーが見つかりません。一覧を確認してください。"},
        [REMINDER_AMBIGUOUS] = {"That title matches another reminder. Please use a unique title.",
                               "这个标题与其他提醒重复了。请换一个标题。", "同じ件名があります。別の件名を指定してください。"},
        [REMINDER_FULL] = {"The badge holds up to six reminders. Free enough slots and try again.",
                          "徽章最多保存六条提醒。请取消一些已有提醒，再试一次。",
                          "リマインダーの上限は六件です。必要な件数を取り消してから、もう一度お試しください。"},
    };
    if (status != REMINDER_OK)
        snprintf(reply->text, sizeof(reply->text), "%s", saycraft_pick_language(transcript,
                 failure[status][0], failure[status][1], failure[status][2]));
}
