/* SPDX-License-Identifier: Apache-2.0 */
#include "decide.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#ifdef SAYCRAFT_JS_FIRMWARE
#include "js_runtime.h"
#endif

bool saycraft_parse_decision(const char *body, saycraft_reply_t *reply)
{
    memset(reply, 0, sizeof(*reply));
    cJSON *root = cJSON_ParseWithOpts(body, NULL, true);
    if (!root) return false;
    cJSON *choice = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "choices"), 0);
    cJSON *message = cJSON_GetObjectItemCaseSensitive(choice, "message");
    const char *finish = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(choice, "finish_reason"));
    cJSON *calls = cJSON_GetObjectItemCaseSensitive(message, "tool_calls");
    bool ok = false;

    if (cJSON_IsArray(calls) && cJSON_GetArraySize(calls) > 0) {
        if (finish && !strcmp(finish, "tool_calls") && cJSON_GetArraySize(calls) == 1) {
            cJSON *tool = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(calls, 0), "function");
            const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tool, "name"));
            const char *args = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(tool, "arguments"));
            if (name && !strcmp(name, "show_app") && args) {
                ok = saycraft_parse_tool_args(args, reply);
            }
        }
    } else {
        const char *content = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(message, "content"));
        if (content && content[0] && (!finish || !strcmp(finish, "stop"))) {
            snprintf(reply->text, sizeof reply->text, "%s", content);
            reply->kind = SAYCRAFT_REPLY_TEXT;
            ok = true;
        }
    }
    cJSON_Delete(root);
    return ok;
}

bool saycraft_parse_tool_args(const char *args, saycraft_reply_t *reply)
{
    cJSON *arguments = cJSON_ParseWithOpts(args, NULL, true);
#ifdef SAYCRAFT_JS_FIRMWARE
    const cJSON *lua = cJSON_GetObjectItemCaseSensitive(arguments, "lua");
    const char *code = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(arguments, "js"));
    const bool valid = !lua && code && code[0] &&
        strlen(code) + sizeof(SAYCRAFT_JS_SOURCE_PREFIX) <= SAYCRAFT_SCRIPT_MAX;
    if (valid) {
        snprintf(reply->lua, sizeof(reply->lua), "%s%s", SAYCRAFT_JS_SOURCE_PREFIX, code);
        reply->kind = SAYCRAFT_REPLY_APP;
    }
#else
    const char *source = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(arguments, "lua"));
    const bool valid = source && source[0] && strlen(source) < SAYCRAFT_SCRIPT_MAX;
    if (valid) {
        strcpy(reply->lua, source);
        reply->kind = SAYCRAFT_REPLY_APP;
    }
#endif
    cJSON_Delete(arguments);
    return valid;
}

static const char *skip_english_prefix(const char *text, const char *const *prefixes, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        const size_t length = strlen(prefixes[i]);
        if (!strncasecmp(text, prefixes[i], length)) return text + length;
    }
    return text;
}

static bool early_english_ack(const char *text)
{
    static const char *const politeness[] = { "please ", "can you ", "could you ", "would you " };
    static const char *const requests[] = { "make ", "create ", "build ", "design ", "generate ",
                                           "give me ", "i need ", "i want ", "i'd like " };
    static const char *const articles[] = { "me a ", "me an ", "me the ", "a ", "an ", "the " };
    static const char *const apps[] = { "app", "game", "timer", "countdown", "stopwatch", "pomodoro",
                                       "alarm", "clock", "calculator", "tracker", "quiz", "jumping game",
                                       "jump game", "platformer" };
    text = skip_english_prefix(text, politeness, sizeof(politeness) / sizeof(*politeness));
    const char *object = skip_english_prefix(text, requests, sizeof(requests) / sizeof(*requests));
    if (object == text) return false;
    object = skip_english_prefix(object, articles, sizeof(articles) / sizeof(*articles));
    for (size_t i = 0; i < sizeof(apps) / sizeof(*apps); i++) {
        const size_t length = strlen(apps[i]);
        if (!strncasecmp(object, apps[i], length) && (!object[length] || strchr(" .,!?:;-", object[length])))
            return true;
    }
    return false;
}

bool saycraft_early_ack(const char *transcript)
{
    transcript += strspn(transcript, " \t\r\n");
    if ((strstr(transcript, "封面") || strstr(transcript, "图片") || strstr(transcript, "一张")) &&
        !strstr(transcript, "应用") && !strstr(transcript, "游戏")) return false;
#ifdef SAYCRAFT_JS_FIRMWARE
    static const char *const arcade_prefixes[] = {"用街机三屏模板", "用街机三屏", "用街机模板"};
    const char *creation = skip_english_prefix(transcript, arcade_prefixes, sizeof(arcade_prefixes) / sizeof(*arcade_prefixes));
    if (creation != transcript) {
        static const char *const separators[] = {"，", "："};
        creation += strspn(creation, " \t,:");
        creation = skip_english_prefix(creation, separators, sizeof(separators) / sizeof(*separators));
        transcript = creation + strspn(creation, " \t");
    }
#endif
    if (early_english_ack(transcript)) return true;
    if ((!strncmp(transcript, "我想玩", sizeof("我想玩") - 1) ||
         !strncmp(transcript, "想玩", sizeof("想玩") - 1)) && strstr(transcript, "跳一跳"))
        return true;
    static const char *const direct[] = { "帮我做", "请做", "做一个", "做个", "帮我生成", "帮我改", "请生成" };
    for (size_t i = 0; i < sizeof(direct) / sizeof(*direct); i++)
        if (!strncmp(transcript, direct[i], strlen(direct[i]))) return true;
    static const char *const wants[] = { "我需要", "需要", "我想要", "想要", "给我" };
    for (size_t i = 0; i < sizeof(wants) / sizeof(*wants); i++) {
        const size_t length = strlen(wants[i]);
        if (strncmp(transcript, wants[i], length)) continue;
        const char *object = transcript + length;
        if (strstr(object, "番茄") || strstr(object, "计时器") || strstr(object, "小游戏")) return true;
        const bool making = !strncmp(object, "做", sizeof("做") - 1) ||
                            !strncmp(object, "制作", sizeof("制作") - 1) ||
                            !strncmp(object, "生成", sizeof("生成") - 1);
        return making && (strstr(object, "游戏") || strstr(object, "应用") || strstr(object, "闹钟"));
    }
    return false;
}

bool saycraft_has_transcript(const char *transcript)
{
    static const char *const marks[] = { "　", "。", "，", "、", "！", "？", "；", "：", "…", "—" };
    const char *p = transcript;
    while (*(p += strspn(p, " \t\r\n.,!?;:-"))) {
        size_t i = 0;
        for (; i < sizeof(marks) / sizeof(*marks); i++) {
            const size_t length = strlen(marks[i]);
            if (!strncmp(p, marks[i], length)) {
                p += length;
                break;
            }
        }
        if (i == sizeof(marks) / sizeof(*marks)) return true;
    }
    return false;
}

#ifdef SAYCRAFT_JS_FIRMWARE
bool saycraft_tap_flight_request(const char *transcript)
{
    return saycraft_early_ack(transcript) && strstr(transcript, "游戏") &&
        strstr(transcript, "鸟") && (strstr(transcript, "起飞") || strstr(transcript, "飞起来")) &&
        (strstr(transcript, "点") || strstr(transcript, "轻触") || strstr(transcript, "触屏"));
}

saycraft_standard_play_t saycraft_standard_play(const char *transcript)
{
    static const char *const politeness[] = {"请", "帮我", "please "};
    static const char *const verbs[] = {
        "给我做一个", "做一个", "做个", "制作一个", "打开一个", "打开", "来一个", "我想要一个", "我需要一个",
        "make me ", "make ", "create ", "build ", "open ", "give me ", "i want ",
    };
    static const char *const articles[] = {"a ", "the "};
    static const struct { const char *name; saycraft_standard_play_t play; } names[] = {
        {"番茄闹钟", SAYCRAFT_STANDARD_POMODORO}, {"番茄钟", SAYCRAFT_STANDARD_POMODORO},
        {"番茄计时器", SAYCRAFT_STANDARD_POMODORO}, {"pomodoro timer", SAYCRAFT_STANDARD_POMODORO},
        {"pomodoro", SAYCRAFT_STANDARD_POMODORO},
        {"小兔子", SAYCRAFT_STANDARD_RABBIT}, {"兔子", SAYCRAFT_STANDARD_RABBIT},
        {"little rabbit", SAYCRAFT_STANDARD_RABBIT}, {"rabbit", SAYCRAFT_STANDARD_RABBIT},
        {"bunny", SAYCRAFT_STANDARD_RABBIT},
        {"灯影飞行新手版", SAYCRAFT_STANDARD_LANTERN_FLIGHT},
        {"beginner lantern flight", SAYCRAFT_STANDARD_LANTERN_FLIGHT},
        {"lantern flight beginner mode", SAYCRAFT_STANDARD_LANTERN_FLIGHT},
    };
    transcript += strspn(transcript, " \t\r\n");
    const char *command = skip_english_prefix(transcript, politeness, sizeof(politeness) / sizeof(*politeness));
    const char *object = skip_english_prefix(command, verbs, sizeof(verbs) / sizeof(*verbs));
    if (object == command) return SAYCRAFT_STANDARD_NONE;
    object = skip_english_prefix(object, articles, sizeof(articles) / sizeof(*articles));
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        const size_t length = strlen(names[i].name);
        if (!strncasecmp(object, names[i].name, length) && !saycraft_has_transcript(object + length))
            return names[i].play;
    }
    return SAYCRAFT_STANDARD_NONE;
}
#endif

const char *saycraft_pick_language(const char *transcript, const char *english,
                                  const char *chinese, const char *japanese)
{
    bool has_han = false;
    const unsigned char *ch = (const unsigned char *)transcript;
    while (*ch) {
        if (*ch < 0xe0 || *ch >= 0xf0 || !ch[1] || !ch[2] ||
            (ch[1] & 0xc0) != 0x80 || (ch[2] & 0xc0) != 0x80) {
            ch++;
            continue;
        }
        const unsigned cp = ((ch[0] & 0x0f) << 12) | ((ch[1] & 0x3f) << 6) | (ch[2] & 0x3f);
        if ((cp >= 0x3041 && cp <= 0x3096) || (cp >= 0x30a1 && cp <= 0x30ff) ||
            (cp >= 0xff66 && cp <= 0xff9d)) return japanese;
        if ((cp >= 0x3400 && cp <= 0x4dbf) || (cp >= 0x4e00 && cp <= 0x9fff)) has_han = true;
        ch += 3;
    }
    return has_han ? chinese : english;
}

saycraft_action_t saycraft_action_from_tool(const char *name)
{
    if (!strcmp(name, "show_app")) return SAYCRAFT_ACTION_APP;
    if (!strcmp(name, "generate_image")) return SAYCRAFT_ACTION_IMAGE;
#ifndef SAYCRAFT_JS_FIRMWARE
    if (!strcmp(name, "get_weather")) return SAYCRAFT_ACTION_WEATHER;
#endif
    if (!strcmp(name, "open_panel")) return SAYCRAFT_ACTION_PANEL;
    if (!strcmp(name, "get_battery")) return SAYCRAFT_ACTION_BATTERY;
#ifdef SAYCRAFT_JS_FIRMWARE
    if (!strcmp(name, "search_web")) return SAYCRAFT_ACTION_SEARCH;
    if (!strcmp(name, "manage_reminders")) return SAYCRAFT_ACTION_REMINDERS;
#endif
    return SAYCRAFT_ACTION_NONE;
}

const char *saycraft_claim_action_ack(saycraft_action_t action, const char *transcript,
                                    bool already_spoke, bool *claimed)
{
    if (already_spoke || *claimed || action == SAYCRAFT_ACTION_NONE || action == SAYCRAFT_ACTION_BATTERY) return NULL;
#ifdef SAYCRAFT_JS_FIRMWARE
    if (action == SAYCRAFT_ACTION_REMINDERS) return NULL;
#endif
    *claimed = true;
    switch (action) {
    case SAYCRAFT_ACTION_APP:
        return saycraft_pick_language(transcript, SAYCRAFT_TASK_ACK, "好的，我来做。", "わかりました。作ります。");
    case SAYCRAFT_ACTION_IMAGE:
        return saycraft_pick_language(transcript, "Got it. I'll make the picture.", "好的，我来做图。",
                                      "わかりました。画像を作ります。");
    case SAYCRAFT_ACTION_WEATHER:
        return saycraft_pick_language(transcript, "I'll check the forecast.", "我来查一下天气。",
                                      "天気予報を確認します。");
    case SAYCRAFT_ACTION_PANEL:
        return saycraft_pick_language(transcript, "I'll open that for you.", "好的，我来打开。",
                                      "わかりました。開きます。");
#ifdef SAYCRAFT_JS_FIRMWARE
    case SAYCRAFT_ACTION_SEARCH:
        return saycraft_pick_language(transcript, "I'll look that up.", "我来查一下。",
                                      "ウェブで調べます。");
    case SAYCRAFT_ACTION_REMINDERS:
#endif
    case SAYCRAFT_ACTION_BATTERY:
    case SAYCRAFT_ACTION_NONE:
        return NULL;
    }
    return NULL;
}

void saycraft_battery_reply(const char *transcript, int percent, saycraft_reply_t *reply)
{
    reply->kind = SAYCRAFT_REPLY_TEXT;
    if (percent >= 0 && percent <= 100) {
        const char *format = saycraft_pick_language(transcript, "My battery is at about %d percent.",
                                                   "我的电量大约还有百分之%d。", "バッテリー残量は約%dパーセントです。");
        snprintf(reply->text, sizeof(reply->text), format, percent);
    } else {
        const char *text = saycraft_pick_language(transcript, "I couldn't read the battery level. Please try again.",
                                                  "我暂时读不到电量，请再试一次。", "バッテリー残量を読み取れません。もう一度お試しください。");
        snprintf(reply->text, sizeof(reply->text), "%s", text);
    }
}

#ifdef SAYCRAFT_JS_FIRMWARE
static bool mentions(const char *transcript, const char *phrase)
{
    const size_t length = strlen(phrase);
    for (const char *p = transcript; *p; p++) {
        if (strncasecmp(p, phrase, length) == 0) return true;
    }
    return false;
}

bool saycraft_recent_news_request(const char *text)
{
    return ((strstr(text, "新闻") || strstr(text, "资讯") || strstr(text, "动态")) &&
            (strstr(text, "最近") || strstr(text, "最新") || strstr(text, "今天") ||
             strstr(text, "这周") || strstr(text, "本周") || strstr(text, "过去"))) ||
           (mentions(text, "news") && (mentions(text, "latest") || mentions(text, "recent") ||
            mentions(text, "today") || mentions(text, "this week") || mentions(text, "past "))) ||
           (strstr(text, "ニュース") && (strstr(text, "最新") || strstr(text, "最近") || strstr(text, "今日")));
}

bool saycraft_reminder_request(const char *text)
{
    if (saycraft_early_ack(text) &&
        (strstr(text, "应用") || strstr(text, "小程序") || mentions(text, " app"))) return false;
    if ((strstr(text, "时区") && (strstr(text, "设") || strstr(text, "改"))) ||
        (mentions(text, "time zone") && (mentions(text, "set ") || mentions(text, "change ")))) return true;
    if (strstr(text, "提醒我") || mentions(text, "remind me") ||
        strstr(text, "リマインダー") || strstr(text, "リマインド")) return true;
    if (strstr(text, "提醒"))
        return strstr(text, "设") || strstr(text, "查") || strstr(text, "列") ||
               strstr(text, "改") || strstr(text, "取消") || strstr(text, "哪些");
    return mentions(text, "reminder") && (mentions(text, "set ") || mentions(text, "list ") ||
           mentions(text, "move ") || mentions(text, "change ") || mentions(text, "cancel ") ||
           mentions(text, "my reminders"));
}

saycraft_vessel_choice_t saycraft_requested_vessel(const char *transcript)
{
    static const char *const excluded[] = {
        "不要瓶", "不要加瓶", "不要玻璃瓶", "不要画瓶", "没有瓶", "不用瓶", "不加瓶", "别画瓶",
        "去掉瓶", "去掉玻璃瓶", "瓶子去掉", "瓶去掉", "去掉那个瓶", "无瓶", "直接用圆屏",
        "no bottle", "no glass bottle", "without a bottle", "without the bottle",
        "without a glass bottle", "remove the bottle", "remove the glass bottle", "瓶なし", "ボトルなし",
    };
    for (unsigned i = 0; i < sizeof(excluded) / sizeof(excluded[0]); i++) {
        if (mentions(transcript, excluded[i])) return SAYCRAFT_VESSEL_SCREEN;
    }
    const bool bottle = mentions(transcript, "瓶子") || mentions(transcript, "玻璃瓶") ||
        mentions(transcript, "瓶里") || mentions(transcript, "瓶中") ||
        mentions(transcript, "加个瓶") || mentions(transcript, "装进瓶") ||
        mentions(transcript, "bottle") || mentions(transcript, "ボトル") || mentions(transcript, "瓶に");
    return bottle ? SAYCRAFT_VESSEL_BOTTLE : SAYCRAFT_VESSEL_DEFAULT;
}
#endif
