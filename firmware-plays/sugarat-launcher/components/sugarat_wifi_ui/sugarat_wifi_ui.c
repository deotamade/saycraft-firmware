/* SPDX-License-Identifier: MIT
 * LVGL-thread-owned provisioning screens for the 360x360 round display. */
#include "sugarat_wifi_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
LV_FONT_DECLARE(sugarat_wifi_font_small);
LV_FONT_DECLARE(sugarat_wifi_font_body);
LV_FONT_DECLARE(sugarat_wifi_font_title);

/* The Sugarat launcher palette and type, so setup inside a play looks like setup in the launcher. */
#define C_BG     0xF6F4EE
#define C_CARD   0xFDF9F2
#define C_KEY    0xE3E7EA
#define C_LINE   0xC1C6C8
#define C_FAINT  0x65717B
#define C_MUTED  0x526373
#define C_TEXT   0x172D46
#define C_ACCENT 0x092B50
#define C_BRAND  0x683347
#define C_GREEN  0x376A51
#define C_RED    0x963D4D
#define C_WHITE  0xFFFCF6
#define C_HERO   0xEAE1DE
/* A right swipe goes back one page; it must travel this far, mostly sideways. */
#define SWIPE_BACK_PX 48

typedef enum { PAGE_HOME, PAGE_LIST, PAGE_PASSWORD, PAGE_PORTAL, PAGE_CONNECTION } page_t;
typedef enum { TITLE, DEVICE, PHONE, SCAN, BACK, PASSWORD, CONNECT, SHOW, HIDE, CHOOSE,
    IDLE, SCANNING, CONNECTING, CONNECTED, FAILED, SAVED, NOT_SAVED, BUSY, INVALID,
    OPEN, UNSUPPORTED, HOTSPOT, KEY, URL, WAIT, EMPTY, FORGET, FORGOTTEN, CLOSED,
    DEVICE_HINT, PHONE_HINT, SECURED, KEYS, NEXT, SPACE, DELETE_KEY, CHANGE, CLOSE_FAILED,
    NETWORK, SIGNAL, ADDRESS, SHARED, RESTORING, RESTORE_SHARED, RESTORE_SAVED, TEXT_COUNT } text_t;
static const char *const words[TEXT_COUNT] = {
    "Wi-Fi","On this badge","Use your phone","Scan","Back","Password","Connect","Show","Hide","Choose a network",
    "Choose how to connect","Scanning...","Connecting...","Connected","Couldn't connect","Saved for restart","Connected; not saved","Please wait...","Check the password",
    "Open","Unsupported","Join this hotspot","Password","Then open","No hotspot password","No networks found","Forget","Wi-Fi forgotten","Hotspot closed",
    "Scan and pick","Join its hotspot","Secured","Keys","Next","Space","Del","Change","Hotspot didn't close",
    "Network","Signal","IP address","Shared with every Sugarat play",
    "Connecting to Wi-Fi","Using Sugarat's saved Wi-Fi","Using saved Wi-Fi"
};
static const char *const keysets[] = { "", "abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ", "0123456789", "!\"#$%&'()*+,-./:;<=>?@[\\]^_\x60{|}~" };
typedef struct {
    sugarat_wifi_t *wifi;
    lv_obj_t *screen;
    lv_timer_t *timer;
    sugarat_wifi_snapshot_t snapshot;
    sugarat_wifi_ui_config_t config;
    uint32_t notified_connection, return_after_sequence;
    uint32_t revision, generation;
    unsigned selected, network_page, keyset, key_page;
    page_t page;
    bool reveal, return_requested;
    char draft[64], selected_ssid[33], error[80];
} ui_t;
static const char *tr(ui_t *u, text_t key) { (void)u; return words[key]; }
static void render(ui_t *u);
static bool app_connection_ready(const ui_t *u) {
    const sugarat_wifi_event_t *event = &u->snapshot.last_connected;
    return u->config.on_connected && u->snapshot.phase == SW_CONNECTED && u->snapshot.saved
        && event->id == SUGARAT_WIFI_EVENT_CONNECTED && event->sequence && event->saved && !event->portal;
}
/* The navigation callback may delete u; the event copy stays valid until the callback returns. */
static void enter_app(ui_t *u) {
    sugarat_wifi_event_t event = u->snapshot.last_connected;
    u->notified_connection = event.sequence; u->return_requested = false;
    u->config.on_connected(u->screen, &event, u->config.user_data);
}
static lv_color_t hex(uint32_t c) { return lv_color_hex(c); }
static lv_color_t ink(void) { return hex(C_TEXT); }
static lv_color_t muted(void) { return hex(C_MUTED); }
static void place(lv_obj_t *obj, int x, int y, int width, int height) {
    lv_obj_set_pos(obj, x, y); lv_obj_set_size(obj, width, height);
}
/* large: the 18px display face for titles and buttons; otherwise the 15px body face. */
static lv_obj_t *label(lv_obj_t *parent, const char *text, int x, int y, int width, bool large, lv_color_t color) {
    const lv_font_t *font = large ? &sugarat_wifi_font_title : &sugarat_wifi_font_body;
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_font(obj, font, 0);
    lv_obj_set_style_text_color(obj, color, 0);
    lv_label_set_text(obj, text); place(obj, x, y, width, font->line_height);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    return obj;
}
static lv_obj_t *centered_label(lv_obj_t *parent, const char *text, int y, bool large, lv_color_t color) {
    lv_obj_t *obj = label(parent, text, 0, y, 240, large, color);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    return obj;
}
/* Primary actions are accent pills; the rest are light cards that darken while pressed. */
static lv_obj_t *button_base(lv_obj_t *parent, int x, int y, int width, int height, bool primary) {
    lv_obj_t *obj = lv_btn_create(parent); lv_obj_remove_style_all(obj);
    place(obj, x, y, width, height); lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_radius(obj, primary ? LV_RADIUS_CIRCLE : 16, 0); lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(obj, hex(primary ? C_ACCENT : C_CARD), 0);
    lv_obj_set_style_bg_color(obj, hex(primary ? C_TEXT : C_KEY), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(obj, primary ? 0 : 1, 0);
    lv_obj_set_style_border_color(obj, hex(C_KEY), 0);
    lv_obj_set_style_bg_color(obj, hex(C_KEY), LV_STATE_DISABLED);
    lv_obj_set_style_text_color(obj, hex(C_FAINT), LV_STATE_DISABLED);
    lv_obj_set_style_border_color(obj, hex(C_KEY), LV_STATE_DISABLED);
    return obj;
}
static void report(ui_t *u, esp_err_t err) {
    snprintf(u->error, sizeof(u->error), "%s", err == ESP_OK ? "" : tr(u, err == ESP_ERR_INVALID_STATE ? BUSY : INVALID));
}
static void command(lv_event_t *event) {
    ui_t *u = lv_event_get_user_data(event);
    const char *name = lv_obj_get_user_data(lv_event_get_target(event));
    /* A swipe that started on a control goes back instead of pressing it. */
    if (lv_indev_get_act() && lv_indev_get_gesture_dir(lv_indev_get_act()) != LV_DIR_NONE) return;
    u->error[0] = 0;
    if (!strcmp(name, "return_app")) {
        sugarat_wifi_snapshot(u->wifi, &u->snapshot);
        if (!app_connection_ready(u)) { render(u); return; }
        if (u->snapshot.portal || u->snapshot.last_event.id == SUGARAT_WIFI_EVENT_PORTAL_OPENED
            || u->snapshot.last_event.id == SUGARAT_WIFI_EVENT_PORTAL_FAILED) {
            esp_err_t err = sugarat_wifi_portal(u->wifi, false); report(u, err);
            u->return_requested = err == ESP_OK; u->return_after_sequence = u->snapshot.last_event.sequence;
            render(u); return;
        }
        enter_app(u); return;
    }
    if (!strcmp(name, "device")) { u->page = PAGE_LIST; u->network_page = 0; report(u, sugarat_wifi_scan(u->wifi)); }
    else if (!strcmp(name, "phone")) { u->page = PAGE_PORTAL; report(u, sugarat_wifi_portal(u->wifi, true)); }
    else if (!strcmp(name, "scan")) { u->network_page = 0; report(u, sugarat_wifi_scan(u->wifi)); }
    else if (!strcmp(name, "previous")) { if (u->network_page) u->network_page--; }
    else if (!strcmp(name, "following")) { if ((u->network_page + 1) * 2 < u->snapshot.count) u->network_page++; }
    else if (!strcmp(name, "back")) {
        if (u->page == PAGE_PASSWORD) { u->page = PAGE_LIST; memset(u->draft, 0, sizeof(u->draft)); }
        else u->page = PAGE_HOME;
    }
    else if (!strcmp(name, "show")) u->reveal = !u->reveal;
    else if (!strcmp(name, "delete")) { size_t length = strlen(u->draft); if (length) u->draft[length - 1] = 0; }
    else if (!strcmp(name, "keys")) { u->keyset = 0; u->key_page = 0; }
    else if (!strcmp(name, "next")) { if (u->keyset) u->key_page = (u->key_page + 1) % ((strlen(keysets[u->keyset]) + 5) / 6); }
    else if (!strcmp(name, "space")) { size_t length = strlen(u->draft); if (length < 63) { u->draft[length] = ' '; u->draft[length + 1] = 0; } }
    else if (!strcmp(name, "connect")) {
        esp_err_t err = sugarat_wifi_connect(u->wifi, u->generation, u->selected, u->draft);
        report(u, err);
        if (err == ESP_OK) { memset(u->draft, 0, sizeof(u->draft)); u->page = PAGE_LIST; }
    }
    else if (!strcmp(name, "connection")) u->page = PAGE_CONNECTION;
    else if (!strcmp(name, "change")) u->page = PAGE_HOME;
    else if (!strcmp(name, "forget")) { report(u, sugarat_wifi_forget(u->wifi)); u->page = PAGE_HOME; }
    render(u);
}
typedef enum { ICON_NONE, ICON_BACK, ICON_FORWARD, ICON_DELETE, ICON_KEYBOARD, ICON_EYE, ICON_EYE_OFF, ICON_SPACE, ICON_SCAN, ICON_WIFI, ICON_PHONE_HOTSPOT } icon_t;
static lv_obj_t *stroke(lv_obj_t *parent, const lv_point_t *points, unsigned count, lv_color_t color) {
    lv_obj_t *line = lv_line_create(parent); lv_line_set_points(line, points, count);
    lv_obj_set_style_line_color(line, color, 0); lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_rounded(line, true, 0); lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
    return line;
}
static lv_obj_t *outline(lv_obj_t *parent, int x, int y, int width, int height, int radius, lv_color_t color) {
    lv_obj_t *obj = lv_obj_create(parent); lv_obj_remove_style_all(obj); place(obj, x, y, width, height);
    lv_obj_set_style_radius(obj, radius, 0); lv_obj_set_style_border_width(obj, 2, 0);
    lv_obj_set_style_border_color(obj, color, 0); lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}
static lv_obj_t *icon(lv_obj_t *parent, icon_t kind, lv_color_t color) {
    /* LVGL retains line-point arrays for the lifetime of their objects. */
    static const lv_point_t left[] = {{15,5},{8,12},{15,19}}, right[] = {{9,5},{16,12},{9,19}};
    static const lv_point_t erase[] = {{9,5},{22,5},{22,19},{9,19},{2,12},{9,5}};
    static const lv_point_t cross_a[] = {{12,9},{18,15}}, cross_b[] = {{12,15},{18,9}};
    static const lv_point_t eye[] = {{2,12},{5,7},{9,5},{15,5},{19,7},{22,12},{19,17},{15,19},{9,19},{5,17},{2,12}};
    static const lv_point_t slash[] = {{3,3},{21,21}}, space[] = {{3,9},{3,15},{21,15},{21,9}};
    static const lv_point_t scan[] = {{21,8},{18,4},{12,2},{6,4},{3,9},{3,15},{7,20},{14,22},{20,18}};
    static const lv_point_t arrow[] = {{15,8},{21,8},{21,2}};
    static const lv_point_t wifi_outer[] = {{2,8},{5,5},{9,3},{15,3},{19,5},{22,8}};
    static const lv_point_t wifi_middle[] = {{6,12},{9,10},{15,10},{18,12}}, wifi_inner[] = {{10,16},{12,15},{14,16}};
    static const lv_point_t phone_outer[] = {{18,5},{21,8},{22,12},{21,16},{18,19}}, phone_inner[] = {{16,9},{18,12},{16,15}};
    lv_obj_t *root = lv_obj_create(parent); lv_obj_remove_style_all(root); lv_obj_set_size(root, 24, 24);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    switch (kind) {
        case ICON_BACK: stroke(root, left, 3, color); break;
        case ICON_FORWARD: stroke(root, right, 3, color); break;
        case ICON_DELETE: stroke(root, erase, 6, color); stroke(root, cross_a, 2, color); stroke(root, cross_b, 2, color); break;
        case ICON_KEYBOARD:
            outline(root, 1, 4, 22, 17, 3, color);
            for (unsigned row = 0; row < 2; ++row) for (unsigned col = 0; col < 4; ++col) {
                lv_obj_t *dot = lv_obj_create(root); lv_obj_remove_style_all(dot); place(dot, 4 + col * 4, 8 + row * 4, 2, 2);
                lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(dot, color, 0);
                lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            }
            {
                lv_obj_t *bar = lv_obj_create(root); lv_obj_remove_style_all(bar); place(bar, 7, 16, 10, 2);
                lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(bar, color, 0);
                lv_obj_clear_flag(bar, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            }
            break;
        case ICON_EYE: case ICON_EYE_OFF:
            stroke(root, eye, 11, color); outline(root, 9, 9, 6, 6, LV_RADIUS_CIRCLE, color);
            if (kind == ICON_EYE_OFF) stroke(root, slash, 2, color);
            break;
        case ICON_SPACE: stroke(root, space, 4, color); break;
        case ICON_SCAN: stroke(root, scan, 9, color); stroke(root, arrow, 3, color); break;
        case ICON_WIFI:
            stroke(root, wifi_outer, 6, color); stroke(root, wifi_middle, 4, color); stroke(root, wifi_inner, 3, color);
            {
                lv_obj_t *dot = lv_obj_create(root); lv_obj_remove_style_all(dot); place(dot, 10, 19, 4, 4);
                lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(dot, color, 0); lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
                lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            }
            break;
        case ICON_PHONE_HOTSPOT:
            outline(root, 2, 2, 12, 20, 3, color); stroke(root, phone_outer, 5, color); stroke(root, phone_inner, 3, color);
            break;
        case ICON_NONE: break;
    }
    return root;
}
static icon_t action_icon(ui_t *u, const char *name) {
    if (!strcmp(name, "back") || !strcmp(name, "previous") || !strcmp(name, "return_app")) return ICON_BACK;
    if (!strcmp(name, "following") || !strcmp(name, "next")) return ICON_FORWARD;
    if (!strcmp(name, "delete")) return ICON_DELETE;
    if (!strcmp(name, "keys")) return ICON_KEYBOARD;
    if (!strcmp(name, "show")) return u->reveal ? ICON_EYE_OFF : ICON_EYE;
    if (!strcmp(name, "space")) return ICON_SPACE;
    if (!strcmp(name, "scan")) return ICON_SCAN;
    return ICON_NONE;
}
static lv_obj_t *button(ui_t *u, lv_obj_t *parent, const char *text, const char *name, int x, int y, int width, int height, bool primary) {
    lv_obj_t *obj = button_base(parent, x, y, width, height, primary);
    lv_obj_set_user_data(obj, (void *)name); lv_obj_add_event_cb(obj, command, LV_EVENT_CLICKED, u);
    icon_t kind = action_icon(u, name);
    if (kind != ICON_NONE) {
        lv_color_t color = kind == ICON_BACK || kind == ICON_FORWARD || kind == ICON_SCAN ? hex(C_ACCENT) : ink();
        lv_obj_t *glyph = icon(obj, kind, color);
        lv_obj_align(glyph, LV_ALIGN_CENTER, kind == ICON_SCAN ? -28 : 0, 0);
        if (kind == ICON_SCAN) {
            lv_obj_t *caption = label(obj, text, 0, 0, 54, true, ink());
            lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0); lv_obj_align(caption, LV_ALIGN_CENTER, 16, 0);
        }
    } else {
        lv_obj_t *caption = label(obj, text, 4, 0, width - 8, true, ink());
        /* the pill's own text colour reaches the caption, so a disabled pill greys its caption too */
        lv_obj_remove_local_style_prop(caption, LV_STYLE_TEXT_COLOR, 0);
        lv_obj_set_style_text_color(obj, primary ? hex(C_WHITE) : ink(), 0);
        lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0); lv_obj_center(caption);
    }
    return obj;
}
static void header(ui_t *u, lv_obj_t *parent, const char *title, bool home, bool password) {
    if (!home) {
        lv_obj_t *back = button(u, parent, "<", "back", 0, 0, 48, 48, false);
        lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    }
    bool can_return = home && app_connection_ready(u);
    if (can_return) {
        lv_obj_t *back = button(u, parent, "<", "return_app", 0, 0, 48, 48, false);
        lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    }
    if (home && u->snapshot.phase == SW_CONNECTED) {
        lv_obj_t *chip = button(u, parent, u->snapshot.ssid[0] ? u->snapshot.ssid : tr(u, CONNECTED), "connection", 56, 0, 128, 48, false);
        lv_obj_set_style_radius(chip, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_text_color(lv_obj_get_child(chip, 0), hex(C_GREEN), 0);
    } else {
        lv_obj_t *caption = label(parent, title, 56, (48 - sugarat_wifi_font_title.line_height) / 2, 128, true, ink());
        lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    }
    if (password) {
        lv_obj_t *action = button(u, parent, tr(u, DELETE_KEY), "delete", 192, 0, 48, 48, false);
        lv_obj_set_style_radius(action, LV_RADIUS_CIRCLE, 0);
    }
}
static const char *status_text(ui_t *u) {
    if (u->error[0]) return u->error;
    switch (u->snapshot.phase) {
        case SW_SCANNING: return tr(u, SCANNING);
        case SW_CONNECTING: return tr(u, CONNECTING);
        case SW_CONNECTED: return tr(u, u->snapshot.saved ? CONNECTED : NOT_SAVED);
        case SW_FAILED: return tr(u, u->snapshot.last_event.id == SUGARAT_WIFI_EVENT_PORTAL_FAILED ? CLOSE_FAILED : FAILED);
        default: return tr(u, IDLE);
    }
}
static lv_color_t status_color(ui_t *u) {
    if (u->error[0] || u->snapshot.phase == SW_FAILED) return hex(C_RED);
    return u->snapshot.phase == SW_CONNECTED ? hex(C_GREEN) : muted();
}
static void method(ui_t *u, lv_obj_t *parent, text_t title, text_t hint, const char *name, int y, bool primary) {
    lv_obj_t *obj = button_base(parent, 0, y, 240, 68, false);
    lv_obj_set_style_radius(obj, 22, 0);
    lv_obj_set_user_data(obj, (void *)name); lv_obj_add_event_cb(obj, command, LV_EVENT_CLICKED, u);
    lv_obj_t *tile = lv_obj_create(obj); lv_obj_remove_style_all(tile); place(tile, 10, 12, 44, 44);
    lv_obj_set_style_radius(tile, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tile, hex(primary ? C_ACCENT : C_HERO), 0);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *glyph = icon(tile, primary ? ICON_WIFI : ICON_PHONE_HOTSPOT, hex(primary ? C_WHITE : C_BRAND)); lv_obj_center(glyph);
    int top = (68 - sugarat_wifi_font_title.line_height - sugarat_wifi_font_body.line_height - 2) / 2;
    label(obj, tr(u, title), 66, top, 162, true, ink());
    label(obj, tr(u, hint), 66, top + sugarat_wifi_font_title.line_height + 2, 162, false, muted());
}
static void choose(lv_event_t *event) {
    ui_t *u = lv_event_get_user_data(event);
    unsigned index = (unsigned)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    if (index >= u->snapshot.count || !u->snapshot.networks[index].supported) return;
    u->error[0] = 0; u->selected = index; u->generation = u->snapshot.generation;
    snprintf(u->selected_ssid, sizeof(u->selected_ssid), "%s", u->snapshot.networks[index].ssid);
    if (!u->snapshot.networks[index].secured) { report(u, sugarat_wifi_connect(u->wifi, u->generation, index, "")); render(u); return; }
    memset(u->draft, 0, sizeof(u->draft)); u->keyset = 0; u->key_page = 0;
    u->page = PAGE_PASSWORD; u->reveal = true; render(u);
}
static void key(lv_event_t *event) {
    ui_t *u = lv_event_get_user_data(event);
    unsigned value = (unsigned)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    if (value >= 256) { u->keyset = value - 255; u->key_page = 0; }
    else { size_t length = strlen(u->draft); if (length < 63) { u->draft[length] = (char)value; u->draft[length + 1] = 0; } }
    render(u);
}
/* A keyboard key: flat launcher key grey. */
static lv_obj_t *key_base(lv_obj_t *parent, int x, int y) {
    lv_obj_t *obj = button_base(parent, x, y, 76, 48, false);
    lv_obj_set_style_radius(obj, 14, 0); lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, hex(C_KEY), 0); lv_obj_set_style_bg_color(obj, hex(C_LINE), LV_STATE_PRESSED);
    return obj;
}
static void keyboard(ui_t *u, lv_obj_t *parent) {
    header(u, parent, u->selected_ssid, false, true);
    lv_obj_t *field = lv_obj_create(parent); lv_obj_remove_style_all(field); place(field, 0, 50, 240, 30);
    lv_obj_set_style_radius(field, 15, 0); lv_obj_set_style_bg_opa(field, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(field, hex(C_CARD), 0);
    lv_obj_set_style_border_width(field, 2, 0); lv_obj_set_style_border_color(field, hex(C_ACCENT), 0);
    char value[70], count[16]; size_t length = strlen(u->draft), shown = length > 14 ? 14 : length;
    if (!length) snprintf(value, sizeof(value), "%s", tr(u, PASSWORD));
    else if (u->reveal) snprintf(value, sizeof(value), "%s", u->draft + length - shown);
    else { memset(value, '*', shown); value[shown] = 0; }
    label(parent, u->error[0] ? u->error : value, 12, 50 + (30 - sugarat_wifi_font_body.line_height) / 2, u->error[0] ? 216 : 172, false, u->error[0] ? status_color(u) : length ? ink() : hex(C_FAINT));
    if (!u->error[0]) {
        snprintf(count, sizeof(count), "%u/63", (unsigned)length);
        lv_obj_t *counter = label(parent, count, 186, 50 + (30 - sugarat_wifi_font_small.line_height) / 2, 46, false, hex(C_FAINT));
        lv_obj_set_style_text_font(counter, &sugarat_wifi_font_small, 0);
    }
    for (unsigned i = 0; i < 6; ++i) {
        int x = (i % 3) * 82, y = 84 + (i / 3) * 54;
        if (!u->keyset) {
            if (i < 4) {
                const char *modes[] = { "abc", "ABC", "123", "#+=" };
                lv_obj_t *obj = key_base(parent, x, y);
                lv_obj_t *text = label(obj, modes[i], 0, 0, 76, true, ink()); lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0); lv_obj_center(text);
                lv_obj_set_user_data(obj, (void *)(uintptr_t)(256 + i)); lv_obj_add_event_cb(obj, key, LV_EVENT_CLICKED, u);
            } else button(u, parent, i == 4 ? tr(u, SPACE) : tr(u, u->reveal ? HIDE : SHOW), i == 4 ? "space" : "show", x, y, 76, 48, false);
        } else {
            unsigned at = u->key_page * 6 + i;
            const char *set = keysets[u->keyset];
            char text[2] = { at < strlen(set) ? set[at] : 0, 0 };
            lv_obj_t *obj = key_base(parent, x, y);
            lv_obj_t *caption = label(obj, text, 0, 0, 76, true, ink()); lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0); lv_obj_center(caption);
            if (text[0]) { lv_obj_set_user_data(obj, (void *)(uintptr_t)(unsigned char)text[0]); lv_obj_add_event_cb(obj, key, LV_EVENT_CLICKED, u); }
            else lv_obj_add_state(obj, LV_STATE_DISABLED);
        }
    }
    button(u, parent, tr(u, KEYS), "keys", 0, 192, 72, 48, false);
    lv_obj_t *next = button(u, parent, tr(u, NEXT), "next", 76, 192, 72, 48, false);
    if (!u->keyset) lv_obj_add_state(next, LV_STATE_DISABLED);
    lv_obj_t *join = button(u, parent, tr(u, CONNECT), "connect", 152, 192, 88, 48, true);
    if (length < 8 || u->snapshot.phase == SW_SCANNING || u->snapshot.phase == SW_CONNECTING) lv_obj_add_state(join, LV_STATE_DISABLED);
}
/* A key and value pair on one ruled line, like the launcher's Wi-Fi page. */
static void info_row(lv_obj_t *parent, const char *key, const char *value, int y) {
    lv_obj_t *row = lv_obj_create(parent); lv_obj_remove_style_all(row); place(row, 2, y, 236, 30);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, 0); lv_obj_set_style_border_width(row, 1, 0);
    lv_obj_set_style_border_opa(row, LV_OPA_COVER, 0); lv_obj_set_style_border_color(row, hex(C_KEY), 0);
    lv_obj_t *name = label(row, key, 0, 0, 80, false, hex(C_FAINT));
    lv_obj_set_style_text_font(name, &sugarat_wifi_font_small, 0);
    lv_obj_set_height(name, sugarat_wifi_font_small.line_height); lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *text = label(row, value, 0, 0, 152, false, ink());
    lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_RIGHT, 0); lv_obj_align(text, LV_ALIGN_RIGHT_MID, 0, 0);
}
/* The saved network, which every play under the launcher shares. */
static void connection_page(ui_t *u, lv_obj_t *safe) {
    bool online = u->snapshot.phase == SW_CONNECTED;
    lv_obj_t *state = centered_label(safe, status_text(u), 52, false, status_color(u));
    lv_obj_set_style_text_font(state, &sugarat_wifi_font_small, 0);
    const sugarat_wifi_network_t *seen = NULL;
    for (unsigned i = 0; i < u->snapshot.count; ++i) {
        if (!strcmp(u->snapshot.networks[i].ssid, u->snapshot.ssid)) { seen = &u->snapshot.networks[i]; break; }
    }
    info_row(safe, tr(u, NETWORK), u->snapshot.ssid[0] ? u->snapshot.ssid : "-", 70);
    info_row(safe, tr(u, SIGNAL), !online || !seen ? "-" : seen->rssi >= -60 ? "Strong" : seen->rssi >= -72 ? "Good" : "Weak", 102);
    info_row(safe, tr(u, ADDRESS), online && u->snapshot.ip[0] ? u->snapshot.ip : "-", 134);
    lv_obj_t *note = centered_label(safe, tr(u, SHARED), 168, false, hex(C_FAINT));
    lv_obj_set_style_text_font(note, &sugarat_wifi_font_small, 0);
    button(u, safe, tr(u, CHANGE), "change", 24, 192, 112, 48, true);
    lv_obj_t *forget = button(u, safe, tr(u, FORGET), "forget", 142, 192, 92, 48, false);
    lv_obj_set_style_radius(forget, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(forget, 0), &sugarat_wifi_font_body, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(forget, 0), hex(C_RED), 0);
}
/* Startup join with a known network: progress only, so the setup choices appear just when it fails. */
static void restoring(ui_t *u, lv_obj_t *parent) {
    lv_obj_t *tile = lv_obj_create(parent); lv_obj_remove_style_all(tile); place(tile, 92, 30, 56, 56);
    lv_obj_set_style_radius(tile, LV_RADIUS_CIRCLE, 0); lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tile, hex(C_ACCENT), 0);
    lv_obj_clear_flag(tile, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(icon(tile, ICON_WIFI, hex(C_WHITE)));
    centered_label(parent, tr(u, RESTORING), 102, true, ink());
    lv_obj_t *network = centered_label(parent, u->snapshot.ssid, 132, false, hex(C_BRAND));
    lv_obj_set_width(network, 200); lv_obj_set_x(network, 20);
    lv_obj_t *line = lv_obj_create(parent); lv_obj_remove_style_all(line); place(line, 70, 166, 100, 1);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(line, hex(C_KEY), 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *note = centered_label(parent, tr(u, u->snapshot.shared ? RESTORE_SHARED : RESTORE_SAVED), 178, false, hex(C_FAINT));
    lv_obj_set_style_text_font(note, &sugarat_wifi_font_small, 0);
}
static void render(ui_t *u) {
    lv_obj_clean(u->screen);
    lv_obj_t *safe = lv_obj_create(u->screen); lv_obj_remove_style_all(safe); place(safe, 60, 60, 240, 240); lv_obj_clear_flag(safe, LV_OBJ_FLAG_SCROLLABLE);
    if (u->snapshot.restoring && u->page == PAGE_HOME) { restoring(u, safe); return; }
    if (u->page == PAGE_PASSWORD) { keyboard(u, safe); return; }
    header(u, safe, tr(u, TITLE), u->page == PAGE_HOME, false);
    if (u->page == PAGE_HOME) {
        centered_label(safe, status_text(u), 57, false, status_color(u));
        method(u, safe, DEVICE, DEVICE_HINT, "device", 92, true);
        method(u, safe, PHONE, PHONE_HINT, "phone", 168, false);
    } else if (u->page == PAGE_LIST) {
        unsigned pages = (u->snapshot.count + 1) / 2;
        if (u->network_page >= pages) u->network_page = 0;
        centered_label(safe, u->snapshot.phase == SW_IDLE ? tr(u, CHOOSE) : status_text(u), 50, false, status_color(u));
        if (!u->snapshot.count) label(safe, tr(u, EMPTY), 2, 108, 236, true, muted());
        for (unsigned row = 0; row < 2; ++row) {
            unsigned i = u->network_page * 2 + row;
            if (i >= u->snapshot.count) break;
            const sugarat_wifi_network_t *n = &u->snapshot.networks[i];
            lv_obj_t *obj = button_base(safe, 0, 72 + row * 60, 240, 54, false);
            lv_obj_set_style_radius(obj, 18, 0);
            label(obj, n->ssid, 14, 5, 212, true, ink());
            char detail[70]; snprintf(detail, sizeof(detail), "%s  %d dBm", tr(u, !n->supported ? UNSUPPORTED : n->secured ? SECURED : OPEN), n->rssi);
            lv_obj_t *sub = label(obj, detail, 14, 31, 212, false, hex(C_FAINT));
            lv_obj_set_style_text_font(sub, &sugarat_wifi_font_small, 0);
            lv_obj_set_user_data(obj, (void *)(uintptr_t)i); lv_obj_add_event_cb(obj, choose, LV_EVENT_CLICKED, u);
            if (!n->supported || u->snapshot.phase == SW_CONNECTING || u->snapshot.phase == SW_SCANNING) lv_obj_add_state(obj, LV_STATE_DISABLED);
        }
        lv_obj_t *previous = button(u, safe, "<", "previous", 0, 192, 52, 48, false);
        lv_obj_t *following = button(u, safe, ">", "following", 188, 192, 52, 48, false);
        char scan[40]; snprintf(scan, sizeof(scan), "%u/%u", u->network_page + 1, pages ? pages : 1);
        lv_obj_t *scan_button = button(u, safe, scan, "scan", 58, 192, 124, 48, false);
        if (!u->network_page) lv_obj_add_state(previous, LV_STATE_DISABLED);
        if (u->network_page + 1 >= pages) lv_obj_add_state(following, LV_STATE_DISABLED);
        if (u->snapshot.phase == SW_SCANNING || u->snapshot.phase == SW_CONNECTING) lv_obj_add_state(scan_button, LV_STATE_DISABLED);
    } else if (u->page == PAGE_PORTAL) {
        if (u->snapshot.portal) {
            centered_label(safe, tr(u, HOTSPOT), 64, false, muted());
            centered_label(safe, u->snapshot.ap_ssid, 92, true, ink());
            centered_label(safe, tr(u, WAIT), 126, false, muted());
            lv_obj_t *divider = lv_obj_create(safe); lv_obj_remove_style_all(divider); place(divider, 40, 162, 160, 1);
            lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(divider, hex(C_KEY), 0);
            lv_obj_clear_flag(divider, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            centered_label(safe, tr(u, URL), 178, false, muted());
            centered_label(safe, "http://192.168.4.1", 206, true, hex(C_BRAND));
        } else {
            centered_label(safe, u->snapshot.phase == SW_CONNECTED ? status_text(u) : tr(u, CLOSED), 80, true, ink());
            button(u, safe, tr(u, PHONE), "phone", 0, 168, 240, 68, true);
        }
    } else {
        connection_page(u, safe);
    }
}
static void tick(lv_timer_t *timer) {
    ui_t *u = timer->user_data; sugarat_wifi_snapshot_t state; sugarat_wifi_snapshot(u->wifi, &state);
    bool changed = state.revision != u->revision;
    if (!changed && !u->return_requested) return;
    u->revision = state.revision; u->snapshot = state;
    bool close_result = state.last_event.sequence != u->return_after_sequence;
    if (u->return_requested && (!app_connection_ready(u)
        || (close_result && state.last_event.id == SUGARAT_WIFI_EVENT_PORTAL_FAILED))) u->return_requested = false;
    /* portal=false precedes synchronous HTTP/DNS teardown; only PORTAL_CLOSED confirms completion. */
    bool explicit_return = u->return_requested && close_result && state.last_event.id == SUGARAT_WIFI_EVENT_PORTAL_CLOSED;
    /* Keep the selected scan generation and in-progress password independent of radio updates. */
    if (changed && u->page != PAGE_PASSWORD) render(u);
    if (app_connection_ready(u) && !state.portal
        && (explicit_return || state.last_connected.sequence != u->notified_connection)) {
        enter_app(u);
    }
}
/* Swipe right: one page back, like the launcher; from home it returns to a connected app. */
static void gesture(lv_event_t *event) {
    ui_t *u = lv_event_get_user_data(event);
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || lv_indev_get_gesture_dir(indev) != LV_DIR_RIGHT) return;
    lv_indev_wait_release(indev);
    u->error[0] = 0;
    if (u->page == PAGE_PASSWORD) { u->page = PAGE_LIST; memset(u->draft, 0, sizeof(u->draft)); }
    else if (u->page != PAGE_HOME) u->page = PAGE_HOME;
    else if (app_connection_ready(u) && !u->snapshot.portal) { enter_app(u); return; }
    else return;
    render(u);
}
static void deleted(lv_event_t *event) {
    ui_t *u = lv_event_get_user_data(event); if (u->timer) lv_timer_del(u->timer);
    memset(u->draft, 0, sizeof(u->draft)); memset(&u->snapshot, 0, sizeof(u->snapshot)); free(u);
}
sugarat_wifi_ui_config_t sugarat_wifi_ui_default_config(void) {
    return (sugarat_wifi_ui_config_t){ .notify_current_connection = true };
}
lv_obj_t *sugarat_wifi_ui_create_with_config(sugarat_wifi_t *wifi, const sugarat_wifi_ui_config_t *config) {
    if (!wifi || !config) return NULL;
    ui_t *u = calloc(1, sizeof(*u)); if (!u) return NULL;
    u->wifi = wifi; u->revision = UINT32_MAX; u->config = *config;
    u->screen = lv_obj_create(NULL);
    if (!u->screen) { free(u); return NULL; }
    lv_obj_remove_style_all(u->screen); lv_obj_clear_flag(u->screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(u->screen, LV_OPA_COVER, 0); lv_obj_set_style_bg_color(u->screen, hex(C_BG), 0);
    lv_obj_add_event_cb(u->screen, gesture, LV_EVENT_GESTURE, u);
    sugarat_wifi_snapshot(wifi, &u->snapshot);
    if (!config->notify_current_connection) u->notified_connection = u->snapshot.last_connected.sequence;
    render(u);
    u->timer = lv_timer_create(tick, 250, u);
    if (!u->timer) { lv_obj_del(u->screen); free(u); return NULL; }
    lv_obj_add_event_cb(u->screen, deleted, LV_EVENT_DELETE, u);
    return u->screen;
}
lv_obj_t *sugarat_wifi_ui_create(sugarat_wifi_t *wifi) {
    sugarat_wifi_ui_config_t config = sugarat_wifi_ui_default_config();
    return sugarat_wifi_ui_create_with_config(wifi, &config);
}
