/* SPDX-License-Identifier: Apache-2.0 */
#include "scene.h"
#include "scene_draw.h"
#include "ink_type.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lauxlib.h"
#include "lualib.h"

enum {
    DISPLAY_SIZE = 360, DISPLAY_CENTER = DISPLAY_SIZE / 2, SAFE_RADIUS = 164,
    SCREEN_RING_RADIUS = 174, SCREEN_RING_STROKE = 10,
    ITEMS = 40, TEXT_BYTES = 49, LUA_HEAP = 128 * 1024,
    SOUND_LOW_HZ = 180, SOUND_HIGH_HZ = 2400, SOUND_MIN_MS = 20, SOUND_MAX_MS = 180,
};

typedef enum { SHAPE, LABEL, RING, DECOR, QR } item_kind_t;
typedef enum { DRAG_NONE, DRAG_VERTICAL, DRAG_EDGE } drag_mode_t;

typedef struct {
    item_kind_t kind;
    scene_mark_t mark;
    int align;
    const lv_font_t *font;
    char label[TEXT_BYTES];
} item_t;

typedef struct {
    size_t bytes;
    unsigned count;
    int theme;
    uint32_t default_bg, bg, frame_ms;
    bool gestures, double_tap, has_qr;
    drag_mode_t drag_mode;
    scene_sound_t sound;
    item_t items[ITEMS];
    item_t painted[ITEMS];
} arena_t;

static const scene_sound_t sounds[] = {
    { 0 },
    { 850, 850, 55 },   /* tap */
    { 520, 1200, 95 },  /* jump */
    { 760, 1620, 110 }, /* score */
    { 520, 180, 150 },  /* hit */
    { 820, 1900, 170 }, /* win */
};

static lua_State *vm;
static arena_t *drawing;
static lv_obj_t *surface;
static lv_obj_t *objects[ITEMS];
static uint32_t painted_bg;
static unsigned painted_count;
static uint32_t current_frame_ms;
static bool handling_tap;
static scene_recorder_action_t recorder_action;
static saycraft_panel_t pending_panel;
static const char *recorder_state = "idle";
static uint32_t recorder_duration_ms;
static struct {
    lv_point_t start, point, tap;
    uint32_t tap_at;
    bool down, dragging, pending_tap;
} touch;

static void *allocate(void *context, void *ptr, size_t old, size_t size)
{
    arena_t *arena = context;
    if (!ptr) old = 0;
    if (!size) {
        free(ptr);
        arena->bytes -= old;
        return NULL;
    }
    if (size > LUA_HEAP - (arena->bytes - old)) return NULL;
    void *result = heap_caps_realloc(ptr, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (result) arena->bytes = arena->bytes - old + size;
    return result;
}

static void deadline(lua_State *state, lua_Debug *debug)
{
    (void)debug;
    luaL_error(state, "Lua instruction limit");
}

static lua_Number finite_number(lua_State *state, int index)
{
    lua_Number value = luaL_checknumber(state, index);
    if (!isfinite(value)) luaL_argerror(state, index, "expected finite number");
    return value;
}

static uint32_t color_value(lua_State *state, int index)
{
    lua_Number value = finite_number(state, index);
    if (value < 0 || value > 0xffffff) luaL_argerror(state, index, "expected RGB color");
    return (uint32_t)value;
}

static item_t *next_item(lua_State *state)
{
    void *context;
    lua_getallocf(state, &context);
    arena_t *arena = context;
    if (arena->count == ITEMS) luaL_error(state, "too many visible items");
    item_t *item = &arena->items[arena->count++];
    memset(item, 0, sizeof(*item));
    return item;
}

static double safe_half_width_squared(lua_Number y, int h)
{
    double dy = fabs(y - DISPLAY_CENTER) + (h + 1) / 2;
    return SAFE_RADIUS * SAFE_RADIUS - dy * dy;
}

static const char *check_label(lua_State *state, int index, size_t *bytes)
{
    const char *label = luaL_checklstring(state, index, bytes);
    if (*bytes >= TEXT_BYTES) luaL_argerror(state, index, "text too long");
    for (size_t i = 0; i < *bytes; ++i) {
        if (label[i] < ' ' || label[i] > '~')
            luaL_argerror(state, index, "expected printable ASCII");
    }
    return label;
}

static item_t *put_label(lua_State *state, int x, int y, const char *label, size_t bytes,
                      uint32_t color, const lv_font_t *font)
{
    item_t *item = next_item(state);
    item->kind = LABEL;
    item->mark.x = x;
    item->mark.y = y;
    item->font = font;
    item->mark.color = color;
    memcpy(item->label, label, bytes);
    return item;
}

static int draw_text(lua_State *state)
{
    lua_Number x = finite_number(state, 1);
    lua_Number y = finite_number(state, 2);
    size_t bytes;
    const char *label = check_label(state, 3, &bytes);
    uint32_t color = color_value(state, 4);
    const lv_font_t *font = &lv_font_montserrat_14;
    lua_Integer size = luaL_optinteger(state, 5, 14);
    if (size == 20) font = &lv_font_montserrat_20;
    else if (size == 32) font = &lv_font_montserrat_32;
    else if (size != 14) return luaL_argerror(state, 5, "expected text size 14, 20, or 32");
    int w = lv_txt_get_width(label, bytes, font, 0, LV_TEXT_FLAG_NONE);
    int h = lv_font_get_line_height(font);
    if (x + (w + 1) / 2 <= 0 || x - (w + 1) / 2 >= DISPLAY_SIZE ||
        y + (h + 1) / 2 <= 0 || y - (h + 1) / 2 >= DISPLAY_SIZE) return 0;
    put_label(state, (int)x, (int)y, label, bytes, color, font);
    return 0;
}

static int check_pixels(lua_State *state, int index, int min, int max)
{
    lua_Number value = finite_number(state, index);
    luaL_argcheck(state, value >= min && value <= max, index, "pixel size out of range");
    return (int)value;
}

static int get_safe_width(lua_State *state)
{
    lua_Number y = finite_number(state, 1);
    int h = check_pixels(state, 2, 1, DISPLAY_SIZE);
    double half_width_squared = safe_half_width_squared(y, h);
    lua_pushinteger(state, half_width_squared > 0 ? 2 * (int)sqrt(half_width_squared) : 0);
    return 1;
}

static item_t *put_shape(lua_State *state, int x, int y, int w, int h, int radius, uint32_t color)
{
    item_t *item = next_item(state);
    item->mark.x = x;
    item->mark.y = y;
    item->mark.w = w;
    item->mark.h = h;
    item->mark.radius = radius;
    item->mark.color = color;
    return item;
}

static int draw_circle(lua_State *state)
{
    lua_Number x = finite_number(state, 1), y = finite_number(state, 2);
    int r = check_pixels(state, 3, 1, DISPLAY_SIZE / 2);
    uint32_t color = color_value(state, 4);
    if (x + r <= 0 || x - r >= DISPLAY_SIZE || y + r <= 0 || y - r >= DISPLAY_SIZE) return 0;
    put_shape(state, (int)x - r, (int)y - r, 2 * r, 2 * r, r, color);
    return 0;
}

static int draw_panel(lua_State *state)
{
    lua_Number x = finite_number(state, 1), y = finite_number(state, 2);
    int w = check_pixels(state, 3, 1, DISPLAY_SIZE);
    int h = check_pixels(state, 4, 1, DISPLAY_SIZE);
    int radius = check_pixels(state, 5, 0, (w < h ? w : h) / 2);
    uint32_t color = color_value(state, 6);
    if (x + w / 2 <= 0 || x - w / 2 >= DISPLAY_SIZE ||
        y + h / 2 <= 0 || y - h / 2 >= DISPLAY_SIZE) return 0;
    put_shape(state, (int)x - w / 2, (int)y - h / 2, w, h, radius, color);
    return 0;
}

static int draw_button(lua_State *state)
{
    lua_Number x = finite_number(state, 1), y = finite_number(state, 2);
    int w = check_pixels(state, 3, 1, DISPLAY_SIZE);
    int h = check_pixels(state, 4, 1, DISPLAY_SIZE);
    size_t bytes;
    const char *label = check_label(state, 5, &bytes);
    uint32_t color = lua_isnoneornil(state, 6) ? 0x8ff0ce : color_value(state, 6);
    double half_width_squared = safe_half_width_squared(y, h);
    if (half_width_squared <= 0) return 0;
    double available = sqrt(half_width_squared) - fabs(x - DISPLAY_CENTER);
    if (available < 1) return 0;
    int safe_width = 2 * (int)available;
    if (w > safe_width) w = safe_width;

    int padding = w >= 72 && h >= 44 ? 24 : 8;
    const lv_font_t *font = &lv_font_montserrat_20;
    if (lv_font_get_line_height(font) > h || lv_txt_get_width(label, bytes, font, 0, LV_TEXT_FLAG_NONE) > w - padding)
        font = &lv_font_montserrat_14;
    if (lv_font_get_line_height(font) > h || lv_txt_get_width(label, bytes, font, 0, LV_TEXT_FLAG_NONE) > w - padding)
        font = &lv_font_montserrat_8;
    while (bytes && lv_txt_get_width(label, bytes, font, 0, LV_TEXT_FLAG_NONE) > w - padding) bytes--;

    put_shape(state, (int)x - w / 2, (int)y - h / 2, w, h, h / 2, color);
    unsigned brightness = 299 * ((color >> 16) & 255) + 587 * ((color >> 8) & 255) + 114 * (color & 255);
    if (bytes && lv_font_get_line_height(font) <= h)
        put_label(state, (int)x, (int)y, label, bytes, brightness >= 135000 ? 0x101820 : 0xffffff, font);
    return 0;
}

static int ring_progress(lua_State *state, int index)
{
    lua_Number progress = finite_number(state, index);
    luaL_argcheck(state, progress >= 0 && progress <= 1, index, "expected progress from 0 to 1");
    return (int)(progress * 1000 + 0.5);
}

static void put_ring(lua_State *state, int x, int y, int r, int stroke, int progress,
                     uint32_t color, uint32_t track)
{
    item_t *item = put_shape(state, x - r, y - r, 2 * r, 2 * r, 0, color);
    item->kind = RING;
    item->mark.stroke = stroke;
    item->mark.progress = progress;
    item->mark.track = track;
}

static int draw_ring(lua_State *state)
{
    lua_Number x = finite_number(state, 1), y = finite_number(state, 2);
    int r = check_pixels(state, 3, 4, SAFE_RADIUS);
    int stroke = check_pixels(state, 4, 1, r - 1);
    luaL_argcheck(state, hypot(x - DISPLAY_CENTER, y - DISPLAY_CENTER) + r <= SAFE_RADIUS,
                  1, "ring outside round safe area");
    int progress = ring_progress(state, 5);
    uint32_t color = color_value(state, 6), track = color_value(state, 7);
    put_ring(state, (int)x, (int)y, r, stroke, progress, color, track);
    return 0;
}

static uint32_t optional_color(lua_State *state, int index, uint32_t fallback)
{
    return lua_isnoneornil(state, index) ? fallback : color_value(state, index);
}

static uint32_t ring_style_color(lua_State *state, const char *key, uint32_t fallback)
{
    lua_pushstring(state, key);
    lua_rawget(state, 2);
    const uint32_t color = optional_color(state, lua_gettop(state), fallback);
    lua_pop(state, 1);
    return color;
}

static int draw_screen_ring(lua_State *state)
{
    const int progress = ring_progress(state, 1);
    uint32_t color, track;
    if (lua_istable(state, 2)) {
        color = ring_style_color(state, "fg", 0x8ff0ce);
        track = ring_style_color(state, "bg", 0x243945);
    } else {
        color = optional_color(state, 2, 0x8ff0ce);
        track = optional_color(state, 3, 0x243945);
    }
    put_ring(state, DISPLAY_CENTER, DISPLAY_CENTER, SCREEN_RING_RADIUS, SCREEN_RING_STROKE,
             progress, color, track);
    return 0;
}

static int clip_edge(lua_Number edge)
{
    if (edge <= 0) return 0;
    if (edge >= DISPLAY_SIZE) return DISPLAY_SIZE;
    return (int)edge;
}

static int draw_rect(lua_State *state)
{
    lua_Number x = finite_number(state, 1);
    lua_Number y = finite_number(state, 2);
    lua_Number width = finite_number(state, 3);
    lua_Number height = finite_number(state, 4);
    uint32_t color = color_value(state, 5);
    if (width < 0) return luaL_argerror(state, 3, "expected nonnegative width");
    if (height < 0) return luaL_argerror(state, 4, "expected nonnegative height");

    int left = clip_edge(x), top = clip_edge(y);
    int right = clip_edge(x + width), bottom = clip_edge(y + height);
    if (left == right || top == bottom) return 0;
    item_t *item = next_item(state);
    item->mark.x = left;
    item->mark.y = top;
    item->mark.w = right - left;
    item->mark.h = bottom - top;
    item->mark.color = color;
    return 0;
}

static void queue_sound(lua_State *state, scene_sound_t sound)
{
    void *context;
    lua_getallocf(state, &context);
    arena_t *arena = context;
    if (!arena->sound.duration_ms) arena->sound = sound;
}

static int request_sound(lua_State *state)
{
    static const char *const options[] = { "", "tap", "jump", "score", "hit", "win", NULL };
    const int effect = luaL_checkoption(state, 1, NULL, options);
    if (!effect) return luaL_argerror(state, 1, "expected a sound effect");
    queue_sound(state, sounds[effect]);
    return 0;
}

static int request_tone(lua_State *state)
{
    const lua_Integer from = luaL_checkinteger(state, 1);
    const lua_Integer to = luaL_checkinteger(state, 2);
    const lua_Integer ms = luaL_checkinteger(state, 3);
    luaL_argcheck(state, from >= SOUND_LOW_HZ && from <= SOUND_HIGH_HZ, 1, "expected 180 to 2400 Hz");
    luaL_argcheck(state, to >= SOUND_LOW_HZ && to <= SOUND_HIGH_HZ, 2, "expected 180 to 2400 Hz");
    luaL_argcheck(state, ms >= SOUND_MIN_MS && ms <= SOUND_MAX_MS, 3, "expected 20 to 180 ms");
    queue_sound(state, (scene_sound_t){ (uint16_t)from, (uint16_t)to, (uint16_t)ms });
    return 0;
}

bool scene_take_sound(scene_sound_t *sound)
{
    if (!drawing || !drawing->sound.duration_ms) return false;
    *sound = drawing->sound;
    drawing->sound.duration_ms = 0;
    return true;
}

scene_recorder_action_t scene_take_recorder_action(void)
{
    const scene_recorder_action_t action = recorder_action;
    recorder_action = SCENE_REC_NONE;
    return action;
}

void scene_set_recorder_status(const char *state, uint32_t duration_ms)
{
    recorder_state = state;
    recorder_duration_ms = duration_ms;
}

static int recorder(lua_State *state)
{
    if (lua_isnoneornil(state, 1)) {
        lua_pushstring(state, recorder_state);
        lua_pushinteger(state, recorder_duration_ms);
        return 2;
    }
    static const char *const actions[] = { "", "record", "stop", "play", NULL };
    const int action = luaL_checkoption(state, 1, NULL, actions);
    const bool accepted = action != SCENE_REC_NONE && handling_tap && recorder_action == SCENE_REC_NONE;
    if (accepted) recorder_action = (scene_recorder_action_t)action;
    lua_pushboolean(state, accepted);
    return 1;
}

saycraft_panel_t scene_take_panel(void)
{
    const saycraft_panel_t panel = pending_panel;
    pending_panel = SAYCRAFT_PANEL_NONE;
    return panel;
}

static int device_panel(lua_State *state)
{
    static const char *const options[] = { "", "cover", "wifi", NULL };
    const int panel = luaL_checkoption(state, 1, NULL, options);
    const bool accepted = panel && handling_tap && pending_panel == SAYCRAFT_PANEL_NONE;
    if (accepted) pending_panel = (saycraft_panel_t)panel;
    lua_pushboolean(state, accepted);
    return 1;
}

static int to_string(lua_State *state)
{
    luaL_checkany(state, 1);
    luaL_tolstring(state, 1, NULL);
    return 1;
}

typedef enum { COLOR_BG, COLOR_SURFACE, COLOR_FG, COLOR_MUTED, COLOR_ACCENT, COLOR_ON, COLOR_LINE } color_role_t;

static const char *const theme_names[] = {"mint", "paper", "pixel", NULL};
static const char *const color_names[] = {"bg", "surface", "fg", "muted", "accent", "on", "line", NULL};
static const uint32_t theme_colors[][7] = {
    {0x102023, 0x1b3032, 0xf0f8ed, 0xa2bdb6, 0xb9f77a, 0x172515, 0x45625d},
    {0xf3e9d8, 0xfff8ed, 0x302019, 0x715748, 0xa63e25, 0xfff6eb, 0xc6a990},
    {0x1b142b, 0x2b2041, 0xfaf1ff, 0xccb7e0, 0xedbe55, 0x241937, 0x6a5586},
};
static const int theme_radii[] = {20, 15, 4};

static arena_t *get_arena(lua_State *state)
{
    void *context;
    lua_getallocf(state, &context);
    return context;
}

static uint32_t theme_value(lua_State *state, color_role_t role)
{
    return theme_colors[get_arena(state)->theme][role];
}

static void ui_field(lua_State *state, int table, const char *key)
{
    lua_pushstring(state, key);
    lua_rawget(state, table);
}

static int style_int(lua_State *state, int index, const char *key, int fallback, int min, int max)
{
    ui_field(state, index, key);
    int value = lua_isnil(state, -1) ? fallback : check_pixels(state, lua_gettop(state), min, max);
    lua_pop(state, 1);
    return value;
}

static uint32_t style_color(lua_State *state, int index, const char *key, uint32_t fallback)
{
    ui_field(state, index, key);
    uint32_t value = optional_color(state, lua_gettop(state), fallback);
    lua_pop(state, 1);
    return value;
}

static int ui_theme(lua_State *state)
{
    arena_t *arena = get_arena(state);
    arena->theme = luaL_checkoption(state, 1, NULL, theme_names);
    arena->default_bg = theme_value(state, COLOR_BG);
    arena->bg = arena->default_bg;
    return 0;
}

static int ui_color(lua_State *state)
{
    const int role = luaL_checkoption(state, 1, NULL, color_names);
    lua_pushinteger(state, theme_value(state, role));
    return 1;
}

static int ui_background(lua_State *state)
{
    get_arena(state)->bg = color_value(state, 1);
    return 0;
}

static int ui_text(lua_State *state)
{
    static const char *const roles[] = {"caption", "body", "title", "metric", NULL};
    static const char *const alignments[] = {"center", "left", "right", NULL};
    static lv_font_t metric;
    if (!metric.get_glyph_dsc) {
        metric = ink_clock_79;
        metric.fallback = &lv_font_montserrat_32;
    }
    const lv_font_t *const fonts[] = {
        &lv_font_montserrat_14, &lv_font_montserrat_20, &lv_font_montserrat_32, &metric
    };
    int x = check_pixels(state, 1, -DISPLAY_SIZE, 2 * DISPLAY_SIZE);
    int y = check_pixels(state, 2, -DISPLAY_SIZE, 2 * DISPLAY_SIZE);
    size_t bytes;
    const char *text = check_label(state, 3, &bytes);
    int role = luaL_checkoption(state, 4, "body", roles);
    uint32_t color = optional_color(state, 5, theme_value(state, COLOR_FG));
    int align = luaL_checkoption(state, 6, "center", alignments);
    const lv_font_t *font = fonts[role];
    if (role == 3 && lv_txt_get_width(text, bytes, font, 0, LV_TEXT_FLAG_NONE) > 230)
        font = &lv_font_montserrat_32;
    item_t *item = put_label(state, x, y, text, bytes, color, font);
    item->align = align;
    return 0;
}

static int ui_panel(lua_State *state)
{
    int x = check_pixels(state, 1, -DISPLAY_SIZE, 2 * DISPLAY_SIZE);
    int y = check_pixels(state, 2, -DISPLAY_SIZE, 2 * DISPLAY_SIZE);
    int w = check_pixels(state, 3, 1, DISPLAY_SIZE);
    int h = check_pixels(state, 4, 1, DISPLAY_SIZE);
    luaL_checktype(state, 5, LUA_TTABLE);
    const int limit = LV_MIN(w, h) / 2;
    int radius = style_int(state, 5, "radius", theme_radii[get_arena(state)->theme], 0, 180);
    uint32_t color = style_color(state, 5, "fill", theme_value(state, COLOR_SURFACE));
    uint32_t border = style_color(state, 5, "stroke", theme_value(state, COLOR_LINE));
    int stroke = style_int(state, 5, "stroke_width", 0, 0, 4);
    item_t *item = put_shape(state, x - w / 2, y - h / 2, w, h, LV_MIN(limit, radius), color);
    item->mark.track = border;
    item->mark.stroke = stroke;
    return 0;
}

static int ui_button(lua_State *state)
{
    static const char *const variants[] = {"primary", "secondary", NULL};
    int x = check_pixels(state, 1, 0, DISPLAY_SIZE);
    int y = check_pixels(state, 2, 0, DISPLAY_SIZE);
    int w = check_pixels(state, 3, 1, DISPLAY_SIZE);
    int h = check_pixels(state, 4, 1, DISPLAY_SIZE);
    size_t bytes;
    const char *text = check_label(state, 5, &bytes);
    int variant = luaL_checkoption(state, 6, "primary", variants);
    double half_squared = safe_half_width_squared(y, h);
    if (half_squared <= 0) return 0;
    int available = (int)(sqrt(half_squared) - abs(x - DISPLAY_CENTER));
    if (available < 1) return 0;
    w = LV_MIN(w, available * 2);
    uint32_t ink = theme_value(state, variant ? COLOR_FG : COLOR_ON);
    uint32_t fill = theme_value(state, variant ? COLOR_SURFACE : COLOR_ACCENT);
    item_t *shape = put_shape(state, x - w / 2, y - h / 2, w, h,
                              LV_MIN(LV_MIN(w, h) / 2, theme_radii[get_arena(state)->theme]), fill);
    shape->mark.track = theme_value(state, COLOR_LINE);
    shape->mark.stroke = variant ? 1 : 0;
    if (touch.down && abs(touch.point.x - x) * 2 < w && abs(touch.point.y - y) * 2 < h) {
        const lv_color_t pressed = lv_color_mix(lv_color_hex(variant ? shape->mark.track : ink),
                                                lv_color_hex(fill), LV_OPA_20);
        const lv_color32_t rgb = {.full = lv_color_to32(pressed)};
        shape->mark.color = ((uint32_t)rgb.ch.red << 16) | ((uint32_t)rgb.ch.green << 8) | rgb.ch.blue;
    }
    const lv_font_t *font = &lv_font_montserrat_20;
    int room = w > 32 ? w - 16 : w - 4;
    if (lv_font_get_line_height(font) > h || lv_txt_get_width(text, bytes, font, 0, LV_TEXT_FLAG_NONE) > room)
        font = &lv_font_montserrat_14;
    while (bytes && lv_txt_get_width(text, bytes, font, 0, LV_TEXT_FLAG_NONE) > room) --bytes;
    if (bytes && lv_font_get_line_height(font) <= h) put_label(state, x, y, text, bytes, ink, font);
    return 0;
}

static int ui_edge_arc(lua_State *state)
{
    int start = check_pixels(state, 1, 0, 360);
    int sweep = check_pixels(state, 2, 0, 360);
    int width = check_pixels(state, 3, 1, 20);
    uint32_t color = color_value(state, 4);
    int radius = lua_isnoneornil(state, 5) ? 169 : check_pixels(state, 5, 100, 174);
    int outer = radius + (width + 1) / 2;
    luaL_argcheck(state, outer <= 179, 5, "arc exceeds screen edge");
    if (!sweep) return 0;
    item_t *item = put_shape(state, DISPLAY_CENTER - outer, DISPLAY_CENTER - outer,
                             2 * outer, 2 * outer, radius, color);
    item->kind = DECOR;
    item->mark.variant = SCENE_DRAW_EDGE;
    item->mark.angle = start % 360;
    item->mark.progress = sweep;
    item->mark.stroke = width;
    return 0;
}

static void make_line(lua_State *state, const lv_point_t *points, int count, int width, uint32_t color)
{
    int left = DISPLAY_SIZE, right = 0, top = DISPLAY_SIZE, bottom = 0;
    for (int i = 0; i < count; ++i) {
        left = LV_MIN(left, points[i].x);
        right = LV_MAX(right, points[i].x);
        top = LV_MIN(top, points[i].y);
        bottom = LV_MAX(bottom, points[i].y);
    }
    const int padding = (width + 1) / 2;
    item_t *item = put_shape(state, left - padding, top - padding, right - left + 2 * padding + 1,
                             bottom - top + 2 * padding + 1, 0, color);
    item->kind = DECOR;
    item->mark.variant = SCENE_DRAW_LINE;
    item->mark.stroke = width;
    item->mark.count = count;
    memcpy(item->mark.points, points, (size_t)count * sizeof(*points));
}

static int ui_line(lua_State *state)
{
    lv_point_t points[2];
    for (int i = 0; i < 2; ++i) {
        points[i].x = check_pixels(state, i * 2 + 1, 0, DISPLAY_SIZE - 1);
        points[i].y = check_pixels(state, i * 2 + 2, 0, DISPLAY_SIZE - 1);
    }
    int width = check_pixels(state, 5, 1, 20);
    make_line(state, points, 2, width, color_value(state, 6));
    return 0;
}

static int ui_polyline(lua_State *state)
{
    luaL_checktype(state, 1, LUA_TTABLE);
    lua_Unsigned count = lua_rawlen(state, 1);
    luaL_argcheck(state, count >= 2 && count <= SCENE_POINTS, 1, "expected 2 to 24 points");
    lv_point_t points[SCENE_POINTS];
    for (lua_Unsigned i = 0; i < count; ++i) {
        lua_rawgeti(state, 1, i + 1);
        const int point = lua_gettop(state);
        luaL_checktype(state, point, LUA_TTABLE);
        for (int axis = 0; axis < 2; ++axis) {
            lua_rawgeti(state, point, axis + 1);
            int coordinate = check_pixels(state, lua_gettop(state), 0, DISPLAY_SIZE - 1);
            if (axis == 0) points[i].x = coordinate;
            else points[i].y = coordinate;
            lua_pop(state, 1);
        }
        lua_pop(state, 1);
    }
    int width = check_pixels(state, 2, 1, 20);
    make_line(state, points, count, width, color_value(state, 3));
    return 0;
}

static int ui_icon(lua_State *state)
{
    static const char *const names[] = {"spark", "sun", "cloud", "lamp", "check", "square", "mic", NULL};
    int icon = luaL_checkoption(state, 1, NULL, names);
    int x = check_pixels(state, 2, 0, DISPLAY_SIZE);
    int y = check_pixels(state, 3, 0, DISPLAY_SIZE);
    int size = check_pixels(state, 4, 8, 88);
    uint32_t ink = optional_color(state, 5, theme_value(state, COLOR_ACCENT));
    item_t *item = put_shape(state, x - size / 2, y - size / 2, size, size, 0, ink);
    item->kind = DECOR;
    item->mark.variant = SCENE_DRAW_SPARK + icon;
    return 0;
}

static int ui_pattern(lua_State *state)
{
    static const char *const names[] = {"dial_ticks", "dot_grid", "waveform", "wheel", NULL};
    int pattern = luaL_checkoption(state, 1, NULL, names);
    int x = check_pixels(state, 2, 0, DISPLAY_SIZE);
    int y = check_pixels(state, 3, 0, DISPLAY_SIZE);
    luaL_checktype(state, 4, LUA_TTABLE);
    int r = style_int(state, 4, "radius", pattern == 3 ? 169 : 148, 20, 172);
    int width = pattern == 2 ? style_int(state, 4, "width", 208, 48, 244) : 2 * r;
    int h = pattern == 2 ? 64 : 2 * r;
    uint32_t ink = style_color(state, 4, "color", theme_value(state, pattern == 2 ? COLOR_ACCENT : COLOR_LINE));
    item_t *item = put_shape(state, x - width / 2, y - h / 2, width, h, r, ink);
    item->kind = DECOR;
    item->mark.variant = SCENE_DRAW_TICKS + pattern;
    item->mark.track = theme_value(state, COLOR_SURFACE);
    item->mark.accent = theme_value(state, COLOR_ACCENT);
    item->mark.ink = theme_value(state, COLOR_FG);
    item->mark.on = theme_value(state, COLOR_ON);
    if (pattern == 2) {
        ui_field(state, 4, "active");
        luaL_argcheck(state, lua_isnil(state, -1) || lua_isboolean(state, -1), 4, "active must be boolean");
        item->mark.progress = lua_toboolean(state, -1) ? get_arena(state)->frame_ms / 75 % 64 + 1 : 0;
        lua_pop(state, 1);
    } else if (pattern == 3) {
        ui_field(state, 4, "angle");
        if (!lua_isnil(state, -1)) item->mark.progress = (int)fmod(finite_number(state, lua_gettop(state)), 360.0);
        lua_pop(state, 1);
        ui_field(state, 4, "labels");
        const int labels = lua_gettop(state);
        luaL_checktype(state, labels, LUA_TTABLE);
        lua_Unsigned count = lua_rawlen(state, labels);
        luaL_argcheck(state, count >= 2 && count <= SCENE_WHEEL_LABELS, 4, "expected 2 to 6 wheel labels");
        item->mark.count = count;
        for (int i = 0; i < item->mark.count; ++i) {
            lua_rawgeti(state, labels, i + 1);
            size_t bytes;
            const char *label = check_label(state, lua_gettop(state), &bytes);
            luaL_argcheck(state, bytes < SCENE_WHEEL_LABEL_BYTES, 4, "wheel label exceeds 12 bytes");
            memcpy(item->mark.labels[i], label, bytes);
            lua_pop(state, 1);
        }
        lua_pop(state, 1);
        item->mark.stroke = style_int(state, 4, "selected", 0, 0, item->mark.count);
    }
    return 0;
}

static int ui_qr(lua_State *state)
{
    int x = check_pixels(state, 1, 0, DISPLAY_SIZE);
    int y = check_pixels(state, 2, 0, DISPLAY_SIZE);
    int size = check_pixels(state, 3, 100, 200);
    size_t bytes;
    const char *label = check_label(state, 4, &bytes);
    luaL_argcheck(state, bytes > 0, 4, "QR payload is empty");
    const int half = size / 2, lower = 60 + half, upper = 300 - (size - half);
    x = LV_MAX(lower, LV_MIN(upper, x));
    y = LV_MAX(lower, LV_MIN(upper, y));
    arena_t *arena = get_arena(state);
    if (arena->has_qr) return luaL_error(state, "one QR code per frame");
    arena->has_qr = true;
    item_t *item = put_shape(state, x - size / 2, y - size / 2, size, size, 0, 0xffffff);
    item->kind = QR;
    memcpy(item->label, label, bytes);
    return 0;
}

static int ui_input(lua_State *state)
{
    static const char *const modes[] = {"none", "vertical", "edge", NULL};
    luaL_checktype(state, 1, LUA_TTABLE);
    arena_t *arena = get_arena(state);
    ui_field(state, 1, "double_tap");
    luaL_argcheck(state, lua_isnil(state, -1) || lua_isboolean(state, -1), 1, "double_tap must be boolean");
    arena->double_tap = lua_toboolean(state, -1);
    lua_pop(state, 1);
    ui_field(state, 1, "drag");
    arena->drag_mode = luaL_checkoption(state, lua_gettop(state), "none", modes);
    lua_pop(state, 1);
    return 0;
}

static int ui_list_row(lua_State *state)
{
    int y = check_pixels(state, 1, 0, DISPLAY_SIZE);
    size_t bytes, detail_bytes = 0;
    const char *label = check_label(state, 2, &bytes);
    luaL_checktype(state, 3, LUA_TBOOLEAN);
    luaL_checktype(state, 4, LUA_TBOOLEAN);
    bool focused = lua_toboolean(state, 3), checked = lua_toboolean(state, 4);
    const char *detail = lua_isnoneornil(state, 5) ? NULL : check_label(state, 5, &detail_bytes);
    if (y < 82 || y > 268) return 0;

    const int w = focused ? 300 : 240, left = DISPLAY_CENTER - w / 2;
    const int icon = focused ? 46 : 36, icon_x = left + 14 + icon / 2;
    const int text_x = left + 26 + icon;
    uint32_t accent = theme_value(state, COLOR_ACCENT), muted = theme_value(state, COLOR_MUTED);
    item_t *card = put_shape(state, left, y - 36, w, 72, 22, theme_value(state, COLOR_SURFACE));
    card->mark.track = accent;
    card->mark.stroke = focused ? 2 : 0;
    put_shape(state, icon_x - icon / 2, y - icon / 2, icon, icon, icon / 2,
              theme_value(state, focused ? COLOR_ACCENT : COLOR_BG));
    item_t *mark = put_shape(state, icon_x - 10, y - 10, 20, 20, 0,
                             focused ? theme_value(state, COLOR_ON) : checked ? accent : muted);
    mark->kind = DECOR;
    mark->mark.variant = checked ? SCENE_DRAW_CHECK : SCENE_DRAW_SQUARE;

    const int room = left + w - text_x - 12;
    const lv_font_t *font = &lv_font_montserrat_20;
    while (bytes && lv_txt_get_width(label, bytes, font, 0, LV_TEXT_FLAG_NONE) > room) --bytes;
    bool show_detail = focused && detail_bytes;
    put_label(state, text_x, y - (show_detail ? 10 : 0), label, bytes,
              focused ? theme_value(state, COLOR_FG) : muted, font)->align = 1;
    if (show_detail) {
        font = &lv_font_montserrat_14;
        while (detail_bytes && lv_txt_get_width(detail, detail_bytes, font, 0, LV_TEXT_FLAG_NONE) > room)
            --detail_bytes;
        put_label(state, text_x, y + 16, detail, detail_bytes, muted, font)->align = 1;
    }
    return 0;
}

static const luaL_Reg ui_api[] = {
    {"theme", ui_theme}, {"color", ui_color}, {"background", ui_background}, {"text", ui_text},
    {"panel", ui_panel}, {"button", ui_button}, {"edge_arc", ui_edge_arc}, {"line", ui_line},
    {"circle", draw_circle}, {"ring", draw_ring}, {"screen_ring", draw_screen_ring},
    {"polyline", ui_polyline}, {"icon", ui_icon}, {"pattern", ui_pattern}, {"qr", ui_qr}, {"input", ui_input}, {"list_row", ui_list_row}, {NULL, NULL}
};

static void open_label_strings(lua_State *state)
{
    static const char *const names[] = {"format", "len", "sub"};
    luaopen_string(state);
    lua_newtable(state);
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        lua_getfield(state, -2, names[i]);
        lua_setfield(state, -2, names[i]);
    }
    lua_pushliteral(state, "");
    lua_newtable(state);
    lua_pushvalue(state, -3);
    lua_setfield(state, -2, "__index");
    lua_setmetatable(state, -2);
    lua_pop(state, 1);
    lua_setglobal(state, "string");
    lua_pop(state, 1);
}

static int configure(lua_State *state)
{
    luaL_requiref(state, "math", luaopen_math, 1);
    lua_pop(state, 1);
    luaopen_table(state);
    lua_newtable(state);
    lua_getfield(state, -2, "insert");
    lua_setfield(state, -2, "insert");
    lua_getfield(state, -2, "remove");
    lua_setfield(state, -2, "remove");
    lua_setglobal(state, "table");
    lua_pop(state, 1);
    lua_register(state, "text", draw_text);
    lua_register(state, "rect", draw_rect);
    lua_register(state, "circle", draw_circle);
    lua_register(state, "panel", draw_panel);
    lua_register(state, "button", draw_button);
    lua_register(state, "ring", draw_ring);
    lua_register(state, "screen_ring", draw_screen_ring);
    lua_register(state, "safe_width", get_safe_width);
    lua_register(state, "sound", request_sound);
    lua_register(state, "tone", request_tone);
    lua_register(state, "recorder", recorder);
    lua_register(state, "device_panel", device_panel);
    lua_register(state, "tostring", to_string);
    open_label_strings(state);
    luaL_newlib(state, ui_api);
    lua_setglobal(state, "ui");

    return 0;
}

static int draw_frame(lua_State *state)
{
    lua_getglobal(state, "frame");
    if (!lua_isfunction(state, -1)) return luaL_error(state, "frame(t) is required");
    lua_pushvalue(state, 1);
    lua_call(state, 1, 0);
    return 0;
}

static bool frame(lua_State *state, arena_t *arena, uint32_t elapsed_ms)
{
    arena->count = 0;
    arena->has_qr = false;
    arena->bg = arena->default_bg;
    arena->frame_ms = elapsed_ms;
    lua_sethook(state, deadline, LUA_MASKCOUNT, 30000);
    lua_pushcfunction(state, draw_frame);
    lua_pushnumber(state, elapsed_ms / 1000.0);
    int result = lua_pcall(state, 1, 0, 0);
    if (result != LUA_OK) {
        const char *message = lua_type(state, -1) == LUA_TSTRING ? lua_tostring(state, -1) : NULL;
        ESP_LOGW("saycraft", "Lua frame failed at %lu ms (%d): %.120s",
                 (unsigned long)elapsed_ms, result, message ? message : "no error text");
    }
    return result == LUA_OK;
}

static lv_obj_t *create_item(const item_t *item, item_t *retained)
{
    item_kind_t kind = item->kind;
    lv_obj_t *obj;
    if (kind == LABEL) {
        obj = lv_label_create(surface);
    } else if (kind == RING) {
        obj = lv_arc_create(surface);
        lv_obj_remove_style_all(obj);
        lv_arc_set_rotation(obj, 270);
        lv_arc_set_bg_angles(obj, 0, 360);
        lv_arc_set_range(obj, 0, 1000);
        lv_obj_set_style_arc_rounded(obj, true, LV_PART_INDICATOR);
    } else {
        obj = lv_obj_create(surface);
        lv_obj_remove_style_all(obj);
        if (kind == DECOR) {
            lv_obj_add_event_cb(obj, scene_draw_mark, LV_EVENT_DRAW_MAIN, &retained->mark);
        } else if (kind == QR) {
            lv_obj_set_style_bg_color(obj, lv_color_white(), 0);
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
            int quiet = (item->mark.w + 6) / 7;
            lv_obj_t *qr = lv_qrcode_create(obj, item->mark.w - 2 * quiet, lv_color_black(), lv_color_white());
            lv_obj_clear_flag(qr, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_pos(qr, quiet, quiet);
            lv_qrcode_update(qr, item->label, strlen(item->label));
        } else {
            lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
        }
    }
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static void paint_item(lv_obj_t *obj, const item_t *item, const item_t *prior)
{
    if (item->kind == LABEL) {
        if (!prior || strcmp(item->label, prior->label)) lv_label_set_text(obj, item->label);
        if (!prior || item->font != prior->font) lv_obj_set_style_text_font(obj, item->font, 0);
        if (!prior || item->mark.color != prior->mark.color)
            lv_obj_set_style_text_color(obj, lv_color_hex(item->mark.color), 0);
        lv_obj_update_layout(obj);
        int width = lv_obj_get_width(obj);
        int x_shift = item->align == 1 ? 0 : item->align == 2 ? width : width / 2;
        lv_obj_set_pos(obj, item->mark.x - x_shift, item->mark.y - lv_obj_get_height(obj) / 2);
        return;
    }

    lv_obj_set_pos(obj, item->mark.x, item->mark.y);
    lv_obj_set_size(obj, item->mark.w, item->mark.h);
    if (item->kind == DECOR) {
        lv_obj_invalidate(obj);
        return;
    }
    if (item->kind == QR) return;
    if (item->kind == RING) {
        if (!prior || item->mark.stroke != prior->mark.stroke) {
            lv_obj_set_style_arc_width(obj, item->mark.stroke, LV_PART_MAIN);
            lv_obj_set_style_arc_width(obj, item->mark.stroke, LV_PART_INDICATOR);
        }
        if (!prior || item->mark.track != prior->mark.track)
            lv_obj_set_style_arc_color(obj, lv_color_hex(item->mark.track), LV_PART_MAIN);
        if (!prior || item->mark.color != prior->mark.color)
            lv_obj_set_style_arc_color(obj, lv_color_hex(item->mark.color), LV_PART_INDICATOR);
        if (!prior || item->mark.progress != prior->mark.progress) {
            lv_obj_set_style_arc_opa(obj, item->mark.progress ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_INDICATOR);
            lv_arc_set_value(obj, item->mark.progress);
        }
        return;
    }

    if (!prior || item->mark.stroke != prior->mark.stroke)
        lv_obj_set_style_border_width(obj, item->mark.stroke, 0);
    if (!prior || item->mark.track != prior->mark.track)
        lv_obj_set_style_border_color(obj, lv_color_hex(item->mark.track), 0);
    if (!prior || item->mark.radius != prior->mark.radius) lv_obj_set_style_radius(obj, item->mark.radius, 0);
    if (!prior || item->mark.color != prior->mark.color) lv_obj_set_style_bg_color(obj, lv_color_hex(item->mark.color), 0);
}

static void paint(void)
{
    if (painted_bg != drawing->bg) {
        painted_bg = drawing->bg;
        lv_obj_set_style_bg_color(surface, lv_color_hex(painted_bg), 0);
    }
    for (unsigned i = drawing->count; i < painted_count; ++i) lv_obj_del(objects[i]);
    for (unsigned i = 0; i < drawing->count; ++i) {
        const item_t *item = &drawing->items[i];
        const item_t *prior = i < painted_count ? &drawing->painted[i] : NULL;
        if (prior && !memcmp(item, prior, sizeof(*item))) continue;
        if (!prior || item->kind != prior->kind || (item->kind == QR &&
                (item->mark.w != prior->mark.w || strcmp(item->label, prior->label)))) {
            if (prior) lv_obj_del(objects[i]);
            objects[i] = create_item(item, &drawing->painted[i]);
            lv_obj_move_to_index(objects[i], (int32_t)i);
            prior = NULL;
        }
        paint_item(objects[i], item, prior);
        memcpy(&drawing->painted[i], item, sizeof(*item));
    }
    painted_count = drawing->count;
}

static int handle_input(lua_State *state)
{
    const bool gesture = !lua_isnil(state, 1);
    lua_getglobal(state, gesture ? "gesture" : "tap");
    if (!lua_isfunction(state, -1)) return 0;
    if (gesture) lua_pushvalue(state, 1);
    lua_pushvalue(state, 2);
    lua_pushvalue(state, 3);
    lua_pushnumber(state, current_frame_ms / 1000.0);
    lua_call(state, gesture ? 4 : 3, 0);
    return 0;
}

static void input_at(const char *gesture, int x, int y, bool committed)
{
    if (!vm) return;
    lua_sethook(vm, deadline, LUA_MASKCOUNT, 30000);
    lua_pushcfunction(vm, handle_input);
    if (gesture) lua_pushstring(vm, gesture);
    else lua_pushnil(vm);
    lua_pushinteger(vm, x);
    lua_pushinteger(vm, y);
    const scene_sound_t pending_sound = drawing->sound;
    const scene_recorder_action_t pending_recorder = recorder_action;
    const saycraft_panel_t panel = pending_panel;
    handling_tap = committed;
    int result = lua_pcall(vm, 3, 0, 0);
    handling_tap = false;
    if (result != LUA_OK) {
        drawing->sound = pending_sound;
        recorder_action = pending_recorder;
        pending_panel = panel;
        const char *message = lua_type(vm, -1) == LUA_TSTRING ? lua_tostring(vm, -1) : NULL;
        ESP_LOGW("saycraft", "Lua input failed (%d): %.120s", result, message ? message : "no error text");
        lua_pop(vm, 1);
    }
}

static void tap_at(int x, int y)
{
    input_at(NULL, x, y, true);
}

static bool in_system_swipe_zone(lv_point_t point)
{
    return point.y >= 300;
}

static bool in_edge_dial(lv_point_t point)
{
    int dx = point.x - DISPLAY_CENTER;
    int dy = point.y - DISPLAY_CENTER;
    if (dx * dx + dy * dy < 132 * 132) return false;
    /* The 270-degree dial leaves a 90-degree gap around the bottom. */
    return dy <= abs(dx);
}

static void flush_pending_tap(uint32_t now)
{
    if (!touch.pending_tap || (uint32_t)(now - touch.tap_at) < 290) return;
    touch.pending_tap = false;
    tap_at(touch.tap.x, touch.tap.y);
}

static void touch_input(lv_event_code_t event, lv_point_t point, uint32_t now)
{
    if (!vm) return;
    const bool advanced = drawing->gestures;
    flush_pending_tap(now);
    if (event == LV_EVENT_PRESSED) {
        touch.down = true;
        touch.start = touch.point = point;
        touch.dragging = advanced && drawing->drag_mode == DRAG_EDGE && in_edge_dial(point);
        return;
    }
    if (event == LV_EVENT_PRESS_LOST) {
        if (touch.down && touch.dragging && drawing->drag_mode == DRAG_VERTICAL)
            input_at("drag_end", touch.point.x, touch.point.y, false);
        touch.down = touch.dragging = false;
        return;
    }
    if (!touch.down) return;
    touch.point = point;
    const int dx = point.x - touch.start.x, dy = point.y - touch.start.y;
    const int ax = abs(dx), ay = abs(dy);
    if (event == LV_EVENT_PRESSING) {
        if (!advanced) return;
        if (!touch.dragging && drawing->drag_mode == DRAG_VERTICAL && !in_system_swipe_zone(touch.start) &&
                ay >= 9 && ay > ax) {
            touch.dragging = true;
            input_at("drag_start", touch.start.x, touch.start.y, false);
        }
        if (touch.dragging)
            input_at(drawing->drag_mode == DRAG_EDGE ? "edge_drag" : "drag_move", point.x, point.y, false);
        return;
    }
    if (event != LV_EVENT_RELEASED) return;
    touch.down = false;
    if (touch.dragging) {
        touch.dragging = false;
        input_at(drawing->drag_mode == DRAG_EDGE ? "edge_drag" : "drag_end", point.x, point.y, false);
    } else if (advanced && LV_MAX(ax, ay) >= 30) {
        const char *kind = ax > ay ? (dx > 0 ? "swipe_right" : "swipe_left") : (dy > 0 ? "swipe_down" : "swipe_up");
        if (ax > ay || dy > 0 || !in_system_swipe_zone(touch.start)) input_at(kind, point.x, point.y, true);
    } else if (LV_MAX(ax, ay) < 18 && advanced) {
        if (!drawing->double_tap) {
            tap_at(point.x, point.y);
        } else if (touch.pending_tap && abs(touch.tap.x - point.x) <= 28 && abs(touch.tap.y - point.y) <= 28) {
            touch.pending_tap = false;
            input_at("double_tap", point.x, point.y, true);
        } else {
            if (touch.pending_tap) tap_at(touch.tap.x, touch.tap.y);
            touch.pending_tap = true;
            touch.tap_at = now;
            touch.tap = point;
        }
    }
}

static void touch_event(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    lv_indev_t *input = lv_indev_get_act();
    if (!input || (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_RELEASED &&
                   code != LV_EVENT_PRESS_LOST && code != LV_EVENT_CLICKED)) return;
    lv_point_t point;
    lv_indev_get_point(input, &point);
    if (code == LV_EVENT_CLICKED) {
        if (!drawing->gestures) tap_at(point.x, point.y);
        return;
    }
    touch_input(code, point, lv_tick_get());
}

#ifdef SAYCRAFT_VOICE_BENCH
void scene_bench_tap(int x, int y)
{
    tap_at(x, y);
}

void scene_bench_touch(unsigned step, int x, int y)
{
    const lv_event_code_t events[] = {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST};
    if (step >= sizeof(events) / sizeof(events[0]) || x < 0 || x >= DISPLAY_SIZE || y < 0 || y >= DISPLAY_SIZE) return;
    touch_input(events[step], (lv_point_t){x, y}, lv_tick_get());
    if (step == 2 && vm && !drawing->gestures) tap_at(x, y);
}
#endif

bool scene_start(lv_obj_t *view, const char *source)
{
    arena_t *arena = heap_caps_calloc(1, sizeof(*arena), MALLOC_CAP_SPIRAM);
    if (!arena) return false;
    lua_State *candidate = lua_newstate(allocate, arena);
    if (!candidate) {
        free(arena);
        return false;
    }
    lua_sethook(candidate, deadline, LUA_MASKCOUNT, 30000);
    lua_pushcfunction(candidate, configure);
    const char *failure = NULL;
    if (lua_pcall(candidate, 0, 0, 0) != LUA_OK) failure = "setup";
    else if (luaL_loadbufferx(candidate, source, strlen(source), "saycraft", "t") != LUA_OK)
        failure = "compile";
    else if (lua_pcall(candidate, 0, 0, 0) != LUA_OK) failure = "initialization";
    else if (!frame(candidate, arena, 0)) failure = "first frame";
    else if (!arena->count) failure = "empty first frame";
    if (failure) {
        ESP_LOGW("saycraft", "Lua rejected at %s", failure);
        lua_close(candidate);
        free(arena);
        return false;
    }
    lua_getglobal(candidate, "gesture");
    arena->gestures = lua_isfunction(candidate, -1);
    lua_pop(candidate, 1);
    scene_stop();
    arena->sound.duration_ms = 0;
    vm = candidate;
    drawing = arena;
    surface = view;
    current_frame_ms = 0;
    painted_bg = UINT32_MAX;
    lv_obj_set_style_bg_opa(surface, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(surface, touch_event, LV_EVENT_ALL, NULL);
    paint();
#ifdef SAYCRAFT_VOICE_BENCH
    ESP_LOGI("saycraft", "scene bench installed theme=%s background=%06lx items=%u gesture=%d double=%d drag=%d",
             theme_names[arena->theme], (unsigned long)arena->bg, arena->count, arena->gestures,
             arena->double_tap, arena->drag_mode);
#endif
    return true;
}

bool scene_tick(uint32_t elapsed_ms)
{
    if (!vm) return true;
    current_frame_ms = elapsed_ms;
    flush_pending_tap(lv_tick_get());
    if (!frame(vm, drawing, elapsed_ms)) {
        scene_stop();
        return false;
    }
    paint();
    return true;
}

void scene_stop(void)
{
    if (!drawing) return;
    lv_obj_remove_event_cb(surface, touch_event);
    memset(&touch, 0, sizeof(touch));
    lv_obj_clean(surface);
    if (vm) lua_close(vm);
    free(drawing);
    vm = NULL;
    drawing = NULL;
    surface = NULL;
    painted_count = 0;
    recorder_action = SCENE_REC_NONE;
    pending_panel = SAYCRAFT_PANEL_NONE;
}
