// SPDX-License-Identifier: Apache-2.0
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pocket_ui.h"
#include "qrcodegen.h"
#include "surface.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>

static const pui_area_t screen = {0, 0, 359, 359};
bool pui_area_intersect(pui_area_t *r, const pui_area_t *a, const pui_area_t *b) {
    *r = (pui_area_t){PUI_MAX(a->x1, b->x1), PUI_MAX(a->y1, b->y1), PUI_MIN(a->x2, b->x2),
                      PUI_MIN(a->y2, b->y2)};
    return r->x1 <= r->x2 && r->y1 <= r->y2;
}
void pui_area_join(pui_area_t *r, const pui_area_t *a, const pui_area_t *b) {
    *r = (pui_area_t){PUI_MIN(a->x1, b->x1), PUI_MIN(a->y1, b->y1), PUI_MAX(a->x2, b->x2),
                      PUI_MAX(a->y2, b->y2)};
}
pui_color_t pui_color_mix(pui_color_t a, pui_color_t b, uint8_t amount) {
    if (amount == 255 || a.full == b.full) return a;
    if (!amount) return b;
    // Interpolate native 5/6-bit channels with eight bits of coverage.
    // Red and blue have enough separation to share a multiply when
    // expanded to separate 16-bit lanes.
    uint32_t x = __builtin_bswap16(a.full), y = __builtin_bswap16(b.full);
    uint32_t t = amount + (amount >> 7), u = 256 - t;
    uint32_t rb = (((x & 0xf800) << 5 | (x & 31)) * t +
                   ((y & 0xf800) << 5 | (y & 31)) * u + 0x00800080u) >> 8;
    uint32_t g = ((x & 0x7e0) * t + (y & 0x7e0) * u + 4096) >> 8;
    return (pui_color_t){__builtin_bswap16(((rb >> 5) & 0xf800) | (g & 0x7e0) | (rb & 31))};
}
static pui_draw_mask_common_dsc_t *masks[2];
static int round_mask(uint8_t *p, int16_t x, int16_t y, int16_t n, void *ctx) {
    pui_draw_mask_radius_param_t *m = ctx;
    const pui_area_t *a = &m->area;
    int r = m->radius, dy = PUI_MAX(0, PUI_MAX(a->y1 + r - y, y - a->y2 + r));
    for (int i = 0; i < n; i++, x++) {
        int dx = PUI_MAX(0, PUI_MAX(a->x1 + r - x, x - a->x2 + r));
        if (dx * dx + dy * dy > r * r)
            p[i] = 0;
    }
    return PUI_DRAW_MASK_RES_CHANGED;
}
void pui_draw_mask_radius_init(pui_draw_mask_radius_param_t *m, const pui_area_t *a, int r, bool inverse) {
    *m = (pui_draw_mask_radius_param_t){
        {round_mask, 0}, *a, PUI_MIN(r, PUI_MIN(pui_area_get_width(a), pui_area_get_height(a)) / 2)};
}
int pui_draw_mask_add(void *m, void *id) {
    for (int i = 0; i < 2; i++)
        if (!masks[i]) {
            masks[i] = m;
            return i;
        }
    return -1;
}
void pui_draw_mask_remove_id(int id) {
    if (id >= 0 && id < 2)
        masks[id] = NULL;
}
bool pui_draw_mask_is_any(const pui_area_t *a) { return masks[0] || masks[1]; }
int pui_draw_mask_apply(uint8_t *p, int x, int y, int n) {
    for (int i = 0; i < 2; i++)
        if (masks[i] && masks[i]->apply(p, x, y, n, masks[i]) == PUI_DRAW_MASK_RES_TRANSP)
            return PUI_DRAW_MASK_RES_TRANSP;
    return PUI_DRAW_MASK_RES_CHANGED;
}

typedef struct handler {
    pui_event_cb_t cb;
    int code;
    void *data;
    struct handler *next;
} handler;
typedef struct node Node;
struct node {
    Node *parent, *first, *last, *next, *prev, *retired;
    handler *events;
    void *data;
    char *text;
    const pui_font_t *font;
    int kind, flags, x, y, w, h, align, opacity, text_align;
    bool disabled, pressed, removed, dots, custom_press;
    pui_draw_rect_dsc_t box;
    pui_color_t ink, down, indicator, knob;
    int down_alpha, border_side, minimum, maximum, value, zoom;
    pui_point_t pivot;
    bool smooth, has_alpha;
    pui_draw_line_dsc_t line;
    const pui_point_t *points;
    int count;
    void *pixels;
    uint8_t *qr;
    const pui_img_dsc_t *image;
    int tx, max_width, gap, pad_bottom, pad_column, outline, outline_pad, outline_alpha, image_alpha, tint_alpha;
    pui_color_t outline_color, tint;
    bool row, bottom, clip_corner;
};
const int pui_img_class = image_kind;
const int pui_label_class = label_kind, pui_canvas_class = canvas_kind;
static Node *active, *top, *capture, *retired;
static pui_area_t dirty[12];
static unsigned count;
static pui_disp_drv_t *panel;
static pui_indev_t pointer;
static pui_timer_t refresh = {.period = CONFIG_PUI_DISP_DEF_REFR_PERIOD};
static pui_timer_t poll = {.period = CONFIG_PUI_INDEV_DEF_READ_PERIOD};
static pui_timer_t anim = {.period = CONFIG_PUI_DISP_DEF_REFR_PERIOD}, *timers;
static Node *feedback;
static bool feedback_changed;

void pui_press_feedback(Node *target) {
    if (target && (!capture || target->removed || target->disabled)) return;
    if (target == feedback) return;
    pui_obj_invalidate(feedback);
    feedback = target;
    pui_obj_invalidate(feedback);
    feedback_changed = true;
}
static uint32_t last_input;
static void *storage(size_t n) {
    void *p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) {
        ESP_LOGE("pocket_display", "Cannot allocate %u bytes in PSRAM", (unsigned)n);
        abort();
    }
    return p;
}
static int area_size(const pui_area_t *a) { return pui_area_get_width(a) * pui_area_get_height(a); }
static void invalidate(pui_area_t a) {
    if (!pui_area_intersect(&a, &a, &screen))
        return;
    for (unsigned i = 0; i < count;) {
        pui_area_t both;
        pui_area_join(&both, &dirty[i], &a);
        if (area_size(&both) <= area_size(&dirty[i]) + area_size(&a) + 48) {
            a = both;
            dirty[i] = dirty[--count];
            i = 0;
        } else
            i++;
    }
    if (count == 12) {
        count = 1;
        dirty[0] = screen;
    } else
        dirty[count++] = a;
}
Node *pui_scr_act(void) { return active; }
Node *pui_layer_top(void) { return top; }
void pui_scr_load(Node *n) {
    pui_press_feedback(NULL);
    if (capture)
        capture->pressed = false;
    active = n;
    capture = NULL;
    invalidate(screen);
}
Node *pui_obj_get_screen(Node *n) {
    while (n->parent)
        n = n->parent;
    return n;
}

static int text_width(Node *n) {
    const char *text = pui_label_get_text(n);
    int w = pui_txt_get_width(text, strlen(text), n->font, n->gap, 0);
    return n->max_width ? PUI_MIN(w,n->max_width) : w;
}

void pui_obj_get_coords(Node *n, pui_area_t *a) {
    pui_area_t base = screen;
    if (n->parent)
        pui_obj_get_coords(n->parent, &base);
    int w = n->w, h = n->h;
    if (n->kind == label_kind) {
        if (w <= 0) w = text_width(n);
        if (!h)
            h = n->font->line_height;
    }
    if (n->row) {
        w = h = 0;
        for (Node *c=n->first; c; c=c->next) {
            w += text_width(c) + (c->prev ? n->pad_column : 0);
            h = PUI_MAX(h,c->font->line_height + c->pad_bottom);
        }
    }
    int x = base.x1 + n->x + n->tx, y = base.y1 + n->y;
    if (n->parent && n->parent->row) {
        for (Node *c=n->prev; c; c=c->prev) x += text_width(c) + n->parent->pad_column;
        if (n->parent->bottom) y = base.y2 + 1 - h - n->pad_bottom;
    }
    int dx = pui_area_get_width(&base) - w, dy = pui_area_get_height(&base) - h;
    if (n->align == PUI_ALIGN_CENTER || n->align == PUI_ALIGN_TOP_MID || n->align == PUI_ALIGN_BOTTOM_MID)
        x += dx / 2;
    if (n->align == PUI_ALIGN_CENTER || n->align == PUI_ALIGN_LEFT_MID || n->align == PUI_ALIGN_RIGHT_MID)
        y += dy / 2;
    if (n->align == PUI_ALIGN_BOTTOM_MID || n->align == PUI_ALIGN_BOTTOM_LEFT)
        y += dy;
    if (n->align == PUI_ALIGN_RIGHT_MID)
        x += dx;
    *a = (pui_area_t){x, y, x + w - 1, y + h - 1};
}
void pui_obj_invalidate_area(Node *n, const pui_area_t *a) {
    while (n) {
        if (n->removed || (n->flags & PUI_OBJ_FLAG_HIDDEN))
            return;
        if (n == active || n == top) {
            invalidate(*a);
            return;
        }
        n = n->parent;
    }
}
void pui_obj_invalidate(Node *n) {
    if (!n)
        return;
    if (n->parent && n->parent->row) n = n->parent;
    pui_area_t a;
    pui_obj_get_coords(n, &a);
    pui_obj_invalidate_area(n, &a);
}
static void link_child(Node *p, Node *n, bool front) {
    n->parent = p;
    if (!p)
        return;
    n->prev = front ? p->last : NULL;
    n->next = front ? NULL : p->first;
    if (n->prev)
        n->prev->next = n;
    else
        p->first = n;
    if (n->next)
        n->next->prev = n;
    else
        p->last = n;
}
static void unlink_child(Node *n) {
    if (!n->parent)
        return;
    if (n->prev)
        n->prev->next = n->next;
    else
        n->parent->first = n->next;
    if (n->next)
        n->next->prev = n->prev;
    else
        n->parent->last = n->prev;
}
Node *pocket_node(Node *p, int kind) {
    Node *n = storage(sizeof(*n));
    n->kind = kind;
    n->opacity = n->image_alpha = 255;
    n->zoom = 256;
    n->font = p ? p->font : PUI_FONT_DEFAULT;
    n->ink = p ? p->ink : pui_color_hex(0x212121);
    n->box.bg_color = pui_color_white();
    n->box.border_opa = 255;
    n->down_alpha = -1;
    if (kind == panel_class || kind == button_class || kind == slider_class)
        n->flags = PUI_OBJ_FLAG_CLICKABLE;
    if (kind != label_kind) {
        n->w = n->h = p ? 100 : 360;
    }
    if (kind == panel_class || kind == button_class || kind == slider_class || kind == bar_class)
        n->box.bg_opa = 255;
    if (kind == button_class) {
        n->box.bg_color = pui_color_hex(0x2196f3);
        n->ink = pui_color_white();
        n->box.radius = 8;
    }
    if (kind == slider_class || kind == bar_class) {
        n->box.radius = PUI_RADIUS_CIRCLE;
        n->box.bg_color = pui_color_hex(0xbde0fe);
        n->knob = n->indicator = pui_color_hex(0x2196f3);
        n->maximum = 100;
    }
    pui_draw_line_dsc_init(&n->line);
    link_child(p, n, true);
    pui_obj_invalidate(n);
    return n;
}
void pui_obj_add_event_cb(Node *n, pui_event_cb_t cb, int code, void *data) {
    handler **h = &n->events;
    while (*h)
        h = &(*h)->next;
    *h = storage(sizeof(handler));
    **h = (handler){cb, code, data, NULL};
}
static void emit(Node *n, int code, pui_draw_ctx_t *d) {
    for (handler *h = n->events; h && !n->removed; h = h->next)
        if (h->code == code || h->code == PUI_EVENT_ALL) {
            pui_event_t event = {n, code, h->data, d};
            h->cb(&event);
        }
}
void pui_obj_clean(Node *n) {
    while (n->first)
        pui_obj_del(n->first);
}
void pui_obj_del(Node *n) {
    if (!n || n->removed)
        return;
    pui_obj_invalidate(n);
    if (feedback == n || capture == n) pui_press_feedback(NULL);
    if (capture == n) capture = NULL;
    emit(n, PUI_EVENT_DELETE, NULL);
    pui_anim_del(n,NULL);
    n->removed = true;
    pui_obj_clean(n);
    unlink_child(n);
    if (active == n)
        active = NULL;
    n->retired = retired;
    retired = n;
}
static void delete_later(void *p) { pui_obj_del(p); }
void pui_obj_del_async(Node *n) { pui_async_call(delete_later, n); }
static void collect(void) {
    while (retired) {
        Node *n = retired;
        retired = n->retired;
        while (n->events) {
            handler *h = n->events;
            n->events = h->next;
            free(h);
        }
        free(n->text);
        free(n->qr);
        free(n);
    }
}
void pui_obj_move_foreground(Node *n) {
    unlink_child(n);
    link_child(n->parent, n, true);
    pui_obj_invalidate(n);
}
void pui_obj_move_background(Node *n) {
    unlink_child(n);
    link_child(n->parent, n, false);
    pui_obj_invalidate(n);
}
int pui_obj_get_child_cnt(Node *n) {
    int i = 0;
    for (Node *c = n->first; c; c = c->next)
        i++;
    return i;
}
Node *pui_obj_get_child(Node *n, int i) {
    Node *c = n->first;
    while (c && i-- > 0)
        c = c->next;
    return c;
}
bool pui_obj_check_type(Node *n, const int *k) { return n->kind == *k; }
void pui_obj_set_user_data(Node *n, void *p) { n->data = p; }
void *pui_obj_get_user_data(Node *n) { return n->data; }
void pui_obj_set_size(Node *n, int w, int h) {
    if (n->w == w && n->h == h) return;
    pui_obj_invalidate(n);
    n->w = w;
    n->h = h;
    pui_obj_invalidate(n);
}
void pui_obj_set_width(Node *n, int w) { pui_obj_set_size(n, w, n->h); }
void pui_obj_set_height(Node *n, int h) { pui_obj_set_size(n, n->w, h); }
void pui_obj_align(Node *n, int a, int x, int y) {
    if (n->align == a && n->x == x && n->y == y) return;
    pui_obj_invalidate(n);
    n->align = a;
    n->x = x;
    n->y = y;
    pui_obj_invalidate(n);
}
void pui_obj_set_x(Node *n, int x) { pui_obj_align(n, n->align, x, n->y); }
void pui_obj_align_to(Node *n, Node *base, int a, int x, int y) {
    pui_area_t b, parent = screen;
    pui_obj_get_coords(base, &b);
    if (n->parent)
        pui_obj_get_coords(n->parent, &parent);
    pui_obj_align(n, PUI_ALIGN_TOP_MID, x + (b.x1 + b.x2 - parent.x1 - parent.x2) / 2,
                  b.y2 - parent.y1 + 1 + y);
}
void pui_obj_add_flag(Node *n, int f) {
    if ((n->flags & f) != f) {
        pui_obj_invalidate(n);
        n->flags |= f;
    }
}
void pui_obj_clear_flag(Node *n, int f) {
    if (n->flags & f) {
        n->flags &= ~f;
        pui_obj_invalidate(n);
    }
}
bool pui_obj_has_flag(Node *n, int f) { return (n->flags & f) != 0; }
void pui_obj_add_state(Node *n, int s) {
    if (s == PUI_STATE_PRESSED) n->pressed = true;
    if (s == PUI_STATE_DISABLED) n->disabled = true;
    pui_obj_invalidate(n);
}
void pui_obj_remove_style_all(Node *n) {
    n->box.bg_opa = 0;
    n->box.border_width = 0;
    n->box.radius = 0;
    pui_obj_invalidate(n);
}
void pui_obj_remove_local_style_prop(Node *n, int prop, int sel) {
    if (n->parent)
        n->ink = n->parent->ink;
    pui_obj_invalidate(n);
}
int pui_obj_get_style_opa(Node *n, int s) { return n->opacity; }
void pui_obj_set_style_bg_color(Node *n, pui_color_t c, int s) {
    if (s == PUI_PART_MAIN && n->box.bg_color.full == c.full) return;
    if (s == PUI_STATE_PRESSED) {
        n->down = c;
        n->custom_press = true;
    } else if (s == PUI_PART_INDICATOR)
        n->indicator = c;
    else if (s == PUI_PART_KNOB)
        n->knob = c;
    else
        n->box.bg_color = c;
    pui_obj_invalidate(n);
}
void pui_obj_set_style_bg_opa(Node *n, int v, int s) {
    if (s == PUI_STATE_PRESSED)
        n->down_alpha = v;
    else
        n->box.bg_opa = v;
    pui_obj_invalidate(n);
}
#define STYLE(key, type, field)                                                                              \
    void pui_obj_set_style_##key(Node *n, type v, int s) {                                                   \
        pui_obj_invalidate(n);                                                                               \
        n->field = v;                                                                                        \
        pui_obj_invalidate(n);                                                                               \
    }
STYLE(translate_x, int, tx)
STYLE(max_width, int, max_width)
STYLE(text_letter_space, int, gap)
STYLE(img_opa, int, image_alpha)
STYLE(img_recolor, pui_color_t, tint)
STYLE(img_recolor_opa, int, tint_alpha)
STYLE(outline_width, int, outline)
STYLE(outline_pad, int, outline_pad)
STYLE(outline_color, pui_color_t, outline_color)
STYLE(outline_opa, int, outline_alpha)
STYLE(pad_bottom, int, pad_bottom)
STYLE(pad_column, int, pad_column)
STYLE(clip_corner, int, clip_corner)
STYLE(border_color, pui_color_t, box.border_color)
STYLE(text_color, pui_color_t, ink)
STYLE(line_color, pui_color_t, line.color)
STYLE(border_opa, int, box.border_opa)
STYLE(border_width, int, box.border_width)
STYLE(border_side, int, border_side)
STYLE(line_rounded, int, line.round_start)
STYLE(line_width, int, line.width)
STYLE(opa, int, opacity)
STYLE(radius, int, box.radius)
STYLE(text_align, int, text_align)
STYLE(text_font, const pui_font_t *, font)
void pui_obj_set_style_pad_all(Node *n, int v, int s) { assert(!v); }
void pui_obj_set_style_shadow_width(Node *n, int v, int s) { assert(!v); }
const char *pui_label_get_text(Node *n) { return n->text ? n->text : ""; }
void pui_label_set_text(Node *n, const char *s) {
    if (!strcmp(pui_label_get_text(n), s))
        return;
    char *p = storage(strlen(s) + 1);
    strcpy(p, s);
    pui_obj_invalidate(n);
    free(n->text);
    n->text = p;
    pui_obj_invalidate(n);
}
void pui_label_set_text_fmt(Node *n, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char *s = NULL;
    int len = vasprintf(&s, fmt, args);
    va_end(args);
    if (len >= 0) {
        pui_label_set_text(n, s);
        free(s);
    }
}
void pui_label_set_long_mode(Node *n, int mode) { n->dots = mode == PUI_LABEL_LONG_DOT; }
void pui_line_set_points(Node *n, const pui_point_t *p, int len) {
    n->points = p;
    n->count = len;
    n->w = n->h = 360;
}
void pui_bar_set_range(Node *n, int a, int b) {
    n->minimum = a;
    n->maximum = b;
}
void pui_bar_set_value(Node *n, int v, int anim_mode) {
    n->value = PUI_CLAMP(n->minimum, v, n->maximum);
    pui_obj_invalidate(n);
}
int pui_bar_get_value(Node *n) { return n->value; }

Node *pui_qrcode_create(Node *p, int size, pui_color_t fg, pui_color_t bg) {
    Node *n = pocket_node(p, qr_class);
    n->ink = fg;
    n->box.bg_color = bg;
    n->box.bg_opa = 255;
    pui_obj_set_size(n, size, size);
    return n;
}
int pui_qrcode_update(Node *n, const void *src, unsigned len) {
    enum { version = 12, bytes = qrcodegen_BUFFER_LEN_FOR_VERSION(version) };
    if (len > bytes)
        return -1;
    uint8_t *tmp = storage(bytes);
    if (!n->qr)
        n->qr = storage(bytes);
    memcpy(tmp, src, len);
    bool ok =
        qrcodegen_encodeBinary(tmp, len, n->qr, qrcodegen_Ecc_MEDIUM, 1, version, qrcodegen_Mask_AUTO, true);
    free(tmp);
    pui_obj_invalidate(n);
    return ok ? PUI_RES_OK : -1;
}
void pui_canvas_set_buffer(Node *n, void *buf, int w, int h, int fmt) {
    n->has_alpha = fmt == PUI_IMG_CF_TRUE_COLOR_ALPHA;
    n->pixels = buf;
    pui_obj_set_size(n, w, h);
    n->pivot = (pui_point_t){w / 2, h / 2};
}
void pui_img_set_zoom(Node *n, int zoom) {
    if(n->image) pui_obj_set_size(n,n->image->header.w*zoom/256,n->image->header.h*zoom/256);
    n->zoom = zoom;
    pui_obj_invalidate(n);
}
void pui_img_set_pivot(Node *n, int x, int y) { n->pivot = (pui_point_t){x, y}; }
void pui_img_set_antialias(Node *n, bool v) { n->smooth = v; }
static pui_draw_ctx_t canvas(Node *n, pui_area_t *a) {
    *a = (pui_area_t){0, 0, n->w - 1, n->h - 1};
    return (pui_draw_ctx_t){n->pixels, a, a};
}
void pui_canvas_fill_bg(Node *n, pui_color_t color, int alpha) {
    pui_draw_rect_dsc_t box = {.bg_color = color, .bg_opa = 255};
    pui_canvas_draw_rect(n, 0, 0, n->w, n->h, &box);
    pui_obj_invalidate(n);
}
void pui_canvas_draw_rect(Node *n, int x, int y, int w, int h, const pui_draw_rect_dsc_t *s) {
    pui_area_t a, b = {x, y, x + w - 1, y + h - 1};
    pui_draw_ctx_t d = canvas(n, &a);
    pocket_scene_rect(&d, s, &b);
}
void pui_canvas_draw_line(Node *n, const pui_point_t *p, int len, const pui_draw_line_dsc_t *s) {
    pui_area_t a;
    pui_draw_ctx_t d = canvas(n, &a);
    for (int i = 1; i < len; i++)
        pocket_scene_line(&d, s, p + i - 1, p + i);
}
void pui_canvas_draw_polygon(Node *n, const pui_point_t *p, int len, const pui_draw_rect_dsc_t *s) {
    pui_area_t a;
    pui_draw_ctx_t d = canvas(n, &a);
    for (int i = 2; i < len; i++) {
        pui_point_t t[] = {p[0], p[i - 1], p[i]};
        pocket_scene_triangle(&d, s, t);
    }
}
void pui_canvas_draw_arc(Node *n, int x, int y, int r, int start, int end, const pui_draw_arc_dsc_t *s) {
    pui_area_t a;
    pui_draw_ctx_t d = canvas(n, &a);
    pui_point_t c = {x, y};
    pocket_scene_arc(&d, s, &c, r, start, end < start ? end + 360 : end);
}
void pui_canvas_draw_text(Node *n, int x, int y, int w, const pui_draw_label_dsc_t *s, const char *text) {
    pui_area_t a, b = {x, y, x + w - 1, y + s->font->line_height - 1};
    pui_draw_ctx_t d = canvas(n, &a);
    pocket_scene_text(&d, text, s->font, &b, s->align != PUI_TEXT_ALIGN_CENTER, pui_color_to32(s->color), 255);
}

// The board supplies monochrome icons on black. The remaining pixels are transparent.
static int sample(const Node *n, int x, int y) {
    if (x < 0 || y < 0 || x >= n->w || y >= n->h)
        return 0;
    const pui_color_t *buf = n->pixels;
    return pui_color_brightness(buf[y * n->w + x]);
}
static void icon(Node *n, pui_draw_ctx_t *d, const pui_area_t *a) {
    const pui_area_t *c = d->clip_area;
    int w = pui_area_get_width(c), h = pui_area_get_height(c);
    uint8_t *alpha = (uint8_t *)n->pixels + n->w * n->h * 2;
    for (int y = 0; y < h; y++) {
        int v = (c->y1 + y - a->y1 - n->pivot.y) * 65536 / n->zoom + n->pivot.y * 256;
        int sy = v >> 8, fy = v & 255;
        for (int x = 0; x < w; x++) {
            int u = (c->x1 + x - a->x1 - n->pivot.x) * 65536 / n->zoom + n->pivot.x * 256;
            int sx = u >> 8, fx = u & 255;
            int ink = sample(n, sx, sy);
            if (n->smooth) {
                int first = ink * (256 - fx) + sample(n, sx + 1, sy) * fx;
                int second = sample(n, sx, sy + 1) * (256 - fx) + sample(n, sx + 1, sy + 1) * fx;
                ink = (first * (256 - fy) + second * fy + 32768) >> 16;
            }
            alpha[y * w + x] = ink;
        }
    }
    target_t out = pocket_target(d);
    pocket_rgb565_mask(&out, alpha, c->x1 - d->buf_area->x1, c->y1 - d->buf_area->y1, w, h, 0xffffff,
                       n->opacity);
}
static void label(Node *n, pui_draw_ctx_t *d, pui_area_t a) {
    const char *s = pui_label_get_text(n);
    int width = pui_area_get_width(&a);
    int w = pui_txt_get_width(s, strlen(s), n->font, 0, 0);
    char shortened[128];
    if (n->dots && w > width) {
        int available = width - pui_txt_get_width("...", 3, n->font, 0, 0);
        uint32_t i = 0;
        while (s[i] && i + 8 < sizeof(shortened)) {
            uint32_t j = i;
            pui_txt_encoded_next(s, &j);
            if (pui_txt_get_width(s, j, n->font, 0, 0) > available)
                break;
            i = j;
        }
        memcpy(shortened, s, i);
        strcpy(shortened + i, "...");
        s = shortened;
        w = pui_txt_get_width(s, i + 3, n->font, 0, 0);
    }
    if (n->text_align == PUI_TEXT_ALIGN_RIGHT)
        a.x1 += width - w;
    pocket_scene_spaced_text(d, s, n->font, &a, n->text_align != PUI_TEXT_ALIGN_CENTER,
                             pui_color_to32(n->ink), n->opacity, n->gap);
}
void pui_obj_add_style(Node *n,const pui_style_t *style,int selector) {
    if(style->font) pui_obj_set_style_text_font(n,style->font,selector);
    if(style->has_color) pui_obj_set_style_text_color(n,style->color,selector);
}
void pui_disp_trig_activity(pui_disp_drv_t *d) { last_input=pui_tick_get(); }
void pui_obj_set_y(Node *n,int y) { pui_obj_align(n,n->align,n->x,y); }
void pui_obj_clear_state(Node *n,int s) {
    if(s==PUI_STATE_PRESSED) n->pressed=false;
    if(s==PUI_STATE_DISABLED) n->disabled=false;
    pui_obj_invalidate(n);
}
int pui_obj_get_style_translate_x(Node *n,int s) {return n->tx;}
pui_color_t pui_obj_get_style_bg_color(Node *n,int s) {return n->box.bg_color;}
void pui_obj_set_flex_flow(Node *n,int flow) {n->row=flow==PUI_FLEX_FLOW_ROW;}
void pui_obj_set_flex_align(Node *n,int main,int cross,int track) {n->bottom=cross==PUI_FLEX_ALIGN_END;}

void pui_img_set_src(Node *n,const void *src) {
    pui_obj_invalidate(n);
    n->image=NULL;
    // Launcher symbols start with the UTF-8 prefix for the private use area.
    if(src && *(const uint8_t *)src==0xef) {
        n->font=PUI_FONT_DEFAULT;
        pui_label_set_text(n,src);
        pui_obj_set_size(n,text_width(n),n->font->line_height);
    } else {
        pui_label_set_text(n,"");
        n->image=src;
        const pui_img_dsc_t *img=src;
        pui_obj_set_size(n,img?img->header.w:0,img?img->header.h:0);
    }
}

static void draw_image(Node *n,pui_draw_ctx_t *d,pui_area_t a) {
    const pui_img_dsc_t *img=n->image;
    if(!img) { label(n,d,a); return; }
    int fmt=img->header.cf, w=img->header.w, h=img->header.h;
    int opacity=n->opacity*n->image_alpha/255;
    if (n == feedback) opacity = opacity * 2 / 3;
    if(!opacity) return;
    if(fmt==PUI_IMG_CF_TRUE_COLOR && opacity==255 && n->zoom==256) {
        pocket_scene_panel_pixels(d,(const uint16_t*)img->data,&a);
        return;
    }
    const uint8_t *data=img->data;
    const pui_area_t *b=d->buf_area, *clip=d->clip_area;
    int stride=pui_area_get_width(b);
    if(fmt==PUI_IMG_CF_RGB565A8 && n->zoom==256 && !n->tint_alpha) {
        const pui_color_t *colors=(const pui_color_t*)data;
        const uint8_t *alpha=data+2*w*h;
        for(int y=clip->y1;y<=clip->y2;y++) {
            int i=(y-a.y1)*w+clip->x1-a.x1;
            pui_color_t *dst=(pui_color_t*)d->buf+(y-b->y1)*stride+clip->x1-b->x1;
            int end = i + pui_area_get_width(clip);
            while (i < end) {
                if (opacity == 255 && alpha[i] == 255) {
                    int start = i++;
                    while (i < end && alpha[i] == 255) i++;
                    memcpy(dst, colors + start, (i-start)*sizeof(*dst));
                    dst += i-start;
                } else {
                    if (alpha[i]) *dst = pui_color_mix(colors[i], *dst, alpha[i]*opacity/255);
                    dst++;
                    i++;
                }
            }
        }
        return;
    }
    for(int y=clip->y1;y<=clip->y2;y++){
        pui_color_t *dst=(pui_color_t*)d->buf+(y-b->y1)*stride+clip->x1-b->x1;
        int sy=(y-a.y1)*h/pui_area_get_height(&a);
        for(int x=clip->x1;x<=clip->x2;x++,dst++){
            int i=sy*w+(x-a.x1)*w/pui_area_get_width(&a);
            int alpha=255;
            pui_color_t color=n->ink;
            if(fmt==PUI_IMG_CF_RGB565A8 || fmt==PUI_IMG_CF_TRUE_COLOR){
                color=((const pui_color_t*)data)[i];
                if(fmt==PUI_IMG_CF_RGB565A8) alpha=data[2*w*h+i];
            } else if(fmt==PUI_IMG_CF_INDEXED_8BIT){
                const uint8_t *c=data+4*data[1024+i];
                color=pui_color_make(c[2],c[1],c[0]);
                alpha=c[3];
            } else if(fmt==PUI_IMG_CF_ALPHA_1BIT) alpha=(data[i/8] & (128>>(i%8)))?255:0;
            else if(fmt==PUI_IMG_CF_ALPHA_4BIT) alpha=((data[i/2]>>(i%2?0:4))&15)*17;
            else continue;
            alpha=alpha*opacity/255;
            if(!alpha) continue;
            if(n->tint_alpha) color=pui_color_mix(n->tint,color,n->tint_alpha);
            *dst=alpha==255?color:pui_color_mix(color,*dst,alpha);
        }
    }
}

static void draw_node(Node *n, pui_draw_ctx_t *parent) {
    if (!n || n->removed || (n->flags & PUI_OBJ_FLAG_HIDDEN) || !n->opacity)
        return;
    pui_area_t a, clip;
    pui_obj_get_coords(n, &a);
    if (!pui_area_intersect(&clip, &a, parent->clip_area))
        return;
    pui_draw_ctx_t d = *parent;
    d.clip_area = &clip;
    pui_draw_rect_dsc_t box = n->box;
    if (n == feedback && n->kind == panel_class)
        box.bg_color = pui_color_mix(pui_color_hex(0x53759a), box.bg_color, 60);
    if (n->pressed) {
        if (n->custom_press)
            box.bg_color = n->down;
        else if (n->kind == button_class)
            box.bg_color = pui_color_mix(pui_color_black(), box.bg_color, 50);
        if (n->down_alpha >= 0)
            box.bg_opa = n->down_alpha;
    }
    box.bg_opa = box.bg_opa * n->opacity / 255;
    if (n->border_side == PUI_BORDER_SIDE_BOTTOM) {
        pui_area_t bottom = a;
        bottom.y1 = bottom.y2 - box.border_width + 1;
        box.border_width = 0;
        pocket_scene_rect(&d, &box, &a);
        box.bg_color = box.border_color;
        box.bg_opa = box.border_opa;
        pocket_scene_rect(&d, &box, &bottom);
    } else if (box.bg_opa || box.border_width)
        pocket_scene_rect(&d, &box, &a);
    switch (n->kind) {
    case image_kind: draw_image(n,&d,a); break;
    case label_kind:
        label(n, &d, a);
        break;
    case canvas_kind:
        if (n->pixels) {
            if (n->has_alpha)
                icon(n, &d, &a);
            else
                pocket_scene_panel_pixels(&d, n->pixels, &a);
        }
        break;
    case line_class:
        for (int i = 1; i < n->count; i++) {
            pui_point_t p = {a.x1 + n->points[i - 1].x, a.y1 + n->points[i - 1].y},
                        q = {a.x1 + n->points[i].x, a.y1 + n->points[i].y};
            pocket_scene_line(&d, &n->line, &p, &q);
        }
        break;
    case slider_class:
    case bar_class: {
        int x = a.x1 + (n->w - 1) * (n->value - n->minimum) / PUI_MAX(1, n->maximum - n->minimum);
        pui_area_t part = a;
        part.x2 = x;
        box.bg_color = n->indicator;
        pocket_scene_rect(&d, &box, &part);
        if (n->kind == slider_class) {
            int r = n->h / 2;
            x = PUI_CLAMP(a.x1 + r, x, a.x2 - r);
            part.x1 = x - r;
            part.x2 = x + r;
            box.bg_color = n->knob;
            pocket_scene_rect(&d, &box, &part);
        }
        break;
    }
    case qr_class:
        if (n->qr) {
            int side = qrcodegen_getSize(n->qr), scale = n->w / side, pad = (n->w - side * scale) / 2;
            box.bg_color = n->ink;
            box.border_width = 0;
            for (int y = 0; y < side; y++)
                for (int x = 0; x < side; x++)
                    if (qrcodegen_getModule(n->qr, x, y)) {
                        int u = a.x1 + pad + x * scale, v = a.y1 + pad + y * scale;
                        pui_area_t cell = {u, v, u + scale - 1, v + scale - 1};
                        pocket_scene_rect(&d, &box, &cell);
                    }
        }
        break;
    }
    emit(n, PUI_EVENT_DRAW_MAIN, &d);
    for (Node *c = n->first; c; c = c->next)
        draw_node(c, &d);
    emit(n, PUI_EVENT_DRAW_MAIN_END, &d);
    emit(n, PUI_EVENT_DRAW_POST, &d);
    if(n->pressed && n->outline){
        int inset=-n->outline_pad-n->outline;
        pui_area_t edge={a.x1+inset,a.y1+inset,a.x2-inset,a.y2-inset};
        box.bg_opa=0;
        box.border_width=n->outline;
        box.border_color=n->outline_color;
        box.border_opa=n->outline_alpha;
        pocket_scene_rect(&d,&box,&edge);
    }
}
// The launcher slides opaque pages over one another. A page that reaches
// the right edge leaves only a vertical strip of earlier siblings exposed.
static void draw_screen(Node *root, pui_draw_ctx_t *d) {
    if (root != active || root->events || root->removed || root->opacity != 255 ||
        (root->flags & PUI_OBJ_FLAG_HIDDEN) || root->w != 360 || root->h != 360 ||
        root->x || root->y || root->tx || root->align) {
        draw_node(root, d);
        return;
    }
    pui_area_t exposed = *d->clip_area;
    pui_draw_ctx_t region = *d;
    region.clip_area = &exposed;
    for (Node *page = root->last; page; page = page->prev) {
        if (page->kind != panel_class || page->w != 360 || page->h != 360 ||
            page->opacity != 255 || page->box.bg_opa != 255 || page->box.radius ||
            page->pressed || page->removed || (page->flags & PUI_OBJ_FLAG_HIDDEN)) continue;
        pui_area_t a;
        pui_obj_get_coords(page, &a);
        if (a.y1 > exposed.y1 || a.y2 < exposed.y2 || a.x2 < exposed.x2 || a.x1 > exposed.x2) continue;
        pui_area_t covered = exposed;
        covered.x1 = PUI_MAX(covered.x1, a.x1);
        pui_draw_ctx_t foreground = *d;
        foreground.clip_area = &covered;
        for (Node *c = page; c; c = c->next) draw_node(c, &foreground);
        if (covered.x1 == exposed.x1) return;
        exposed.x2 = covered.x1 - 1;
    }
    draw_node(root, &region);
}

unsigned pui_snapshot_buf_size_needed(Node *n, int fmt) { return 360 * 360 * 2; }
int pui_snapshot_take_to_buf(Node *n, int fmt, pui_img_dsc_t *desc, void *buf, size_t size) {
    unsigned need = pui_snapshot_buf_size_needed(n, fmt);
    if (!buf || size < need)
        return -1;
    pui_draw_ctx_t d = {buf, &screen, &screen};
    draw_screen(n, &d);
    draw_node(top, &d);
    *desc = (pui_img_dsc_t){{360, 360, fmt}, buf, need};
    return PUI_RES_OK;
}
void pui_disp_drv_register(pui_disp_drv_t *d) { panel = d; }
pui_disp_drv_t *pui_disp_get_default(void) { return panel; }
static bool idle(pui_disp_draw_buf_t *b) {
    int64_t limit = esp_timer_get_time() + 100000;
    while (b->flushing) {
        if (esp_timer_get_time() >= limit) {
            ESP_LOGE("pocket_display", "LCD DMA timeout, waiting for completion before reuse");
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}
void pui_refr_now(pui_disp_drv_t *unused) {
    if (!panel || !count || !active)
        return;
    pui_disp_draw_buf_t *b = panel->draw_buf;
    refresh.last = pui_tick_get();
    pui_area_t pending[12];
    unsigned length = count;
    memcpy(pending, dirty, length * sizeof(*dirty));
    // Disjoint moving icons otherwise require repeated scene walks and
    // panel transfers. Keep sparse damage separate.
    if (length > 1) {
        pui_area_t bounds = pending[0];
        int pixels = area_size(&bounds);
        for (unsigned i=1; i<length; i++) {
            pui_area_join(&bounds, &bounds, &pending[i]);
            pixels += area_size(&pending[i]);
        }
        if (pixels * 2 >= area_size(&bounds)) {
            pending[0] = bounds;
            length = 1;
        }
    }
    count = 0;
    static unsigned slot;
    for (unsigned i = 0; i < length; i++) {
        pui_area_t part = pending[i];
        int max_rows = b->size / pui_area_get_width(&part);
        for (int y = part.y1; y <= pending[i].y2; y += max_rows) {
            part.y1 = y;
            part.y2 = PUI_MIN(y + max_rows - 1, pending[i].y2);
            if (!idle(b)) {
                invalidate(screen);
                return;
            }
            pui_draw_ctx_t d = {b->buf2 && (slot++ & 1) ? b->buf2 : b->buf1, &part, &part};
            draw_screen(active, &d);
            draw_node(top, &d);
            b->flushing = true;
            panel->flush_cb(panel, &part, d.buf);
        }
    }
}

// Rebuild the clipped hit regions only at the start of a contact.
extern void *pocket_input_new(void);
extern int pocket_input_press(void *, const pui_area_t *, size_t, int16_t, int16_t);
extern void pocket_input_release(void *);
static void *input;
static Node **targets;
static pui_area_t *regions;
static size_t used, capacity;
static void target_nodes(Node *n, const pui_area_t *parent) {
    if (!n || n->removed || n->disabled || (n->flags & PUI_OBJ_FLAG_HIDDEN))
        return;
    pui_area_t a;
    pui_obj_get_coords(n, &a);
    if (!pui_area_intersect(&a, &a, parent))
        return;
    if (n->flags & PUI_OBJ_FLAG_CLICKABLE) {
        if (used == capacity) {
            capacity += 16;
            targets =
                heap_caps_realloc(targets, capacity * sizeof(*targets), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            regions =
                heap_caps_realloc(regions, capacity * sizeof(*regions), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!targets || !regions) {
                ESP_LOGE("pocket_display", "Cannot allocate touch targets");
                abort();
            }
        }
        targets[used] = n;
        regions[used++] = a;
    }
    for (Node *c = n->first; c; c = c->next)
        target_nodes(c, &a);
}
static pui_point_t start;
static bool gesture, dragged;

static void clear_press(Node *n) {
    pui_press_feedback(NULL);
    if (!n || !n->pressed) return;
    n->pressed = false;
    if (n->custom_press || n->down_alpha >= 0 || n->kind == button_class) {
        pui_obj_invalidate(n);
        feedback_changed = true;
    }
}
static void read_pointer(void) {
    bool held = pointer.data.state;
    pointer.driver->read_cb(pointer.driver, &pointer.data);
    bool down = pointer.data.state;
    if (pointer.wait) {
        if (!down) {
            clear_press(capture);
            pointer.wait = false;
            pocket_input_release(input);
            capture = NULL;
        }
        return;
    }
    if (!down && !held)
        return;
    last_input = pui_tick_get();
    pui_point_t p = pointer.data.point;
    if (down && !held) {
        used = 0;
        target_nodes(active, &screen);
        target_nodes(top, &screen);
        int i = used ? pocket_input_press(input, regions, used, p.x, p.y) : -1;
        capture = i >= 0 ? targets[i] : NULL;
        start = p;
        gesture = dragged = false;
        pointer.dir = PUI_DIR_NONE;
        if (capture) {
            capture->pressed = true;
            if (capture->custom_press || capture->down_alpha >= 0 || capture->kind == button_class)
                pui_obj_invalidate(capture);
            emit(capture, PUI_EVENT_PRESSED, NULL);
        }
    }
    if (!down)
        pocket_input_release(input);
    Node *n = capture;
    if (!n)
        return;
    int dx = p.x - start.x, dy = p.y - start.y;
    // Once dragging, returning to the start cannot turn a swipe into a tap.
    if (!dragged && pui_tap_moved(dx, dy, pointer.driver->scroll_limit)) {
        dragged = true;
        clear_press(n);
    }
    if (n->kind == slider_class) {
        pui_area_t a;
        pui_obj_get_coords(n, &a);
        int v = n->minimum + (n->maximum - n->minimum) * PUI_CLAMP(0, p.x - a.x1, n->w) / n->w;
        if (v != n->value) {
            pui_bar_set_value(n, v, 0);
            emit(n, PUI_EVENT_VALUE_CHANGED, NULL);
        }
    } else if (!gesture && abs(dx) >= 50 && abs(dx) > abs(dy)) {
        gesture = true;
        pointer.dir = dx < 0 ? PUI_DIR_LEFT : PUI_DIR_RIGHT;
        for (Node *c = n; c && !c->removed; c = c->parent)
            emit(c, PUI_EVENT_GESTURE, NULL);
    }
    if (down) {
        emit(n, PUI_EVENT_PRESSING, NULL);
        return;
    }
    pointer.wait = false;
    capture = NULL;
    clear_press(n);
    emit(n, PUI_EVENT_RELEASED, NULL);
    if (!n->removed && !gesture && !dragged && !n->disabled)
        emit(n, PUI_EVENT_CLICKED, NULL);
}
pui_indev_t *pui_indev_drv_register(pui_indev_drv_t *d) {
    d->read_timer = &poll;
    pointer.driver = d;
    return &pointer;
}
pui_indev_t *pui_indev_get_next(pui_indev_t *p) { return p || !pointer.driver ? NULL : &pointer; }
pui_indev_t *pui_indev_get_act(void) { return &pointer; }
uint32_t pui_tick_get(void) { return esp_timer_get_time() / 1000; }
uint32_t pui_disp_get_inactive_time(pui_disp_drv_t *d) { return pui_tick_get() - last_input; }
pui_timer_t *pui_disp_get_refr_timer(pui_disp_drv_t *d) { return &refresh; }
pui_timer_t *pui_anim_get_timer(void) { return &anim; }
pui_timer_t *pui_timer_create(void (*cb)(pui_timer_t *), uint32_t ms, void *ud) {
    pui_timer_t *t = storage(sizeof(*t));
    *t = (pui_timer_t){ms, pui_tick_get(), ud, cb, timers, -1};
    timers = t;
    return t;
}
typedef struct job {
    pui_async_cb_t cb;
    void *arg;
    struct job *next;
} job;
static job *queue, *tail;
int pui_async_call(pui_async_cb_t cb, void *arg) {
    job *j = storage(sizeof(*j));
    *j = (job){cb, arg, NULL};
    if (tail)
        tail->next = j;
    else
        queue = j;
    tail = j;
    return PUI_RES_OK;
}
void pui_timer_handler(void) {
    job *j = queue;
    queue = tail = NULL;
    while (j) {
        job *next = j->next;
        j->cb(j->arg);
        free(j);
        j = next;
    }
    uint32_t now = pui_tick_get();
    bool pressed = pointer.data.state;
    if (pointer.driver && now - poll.last >= poll.period) {
        poll.last = now;
        read_pointer();
    }
    for (pui_timer_t *t = timers; t; t = t->next) {
        if (t->repeat && now - t->last >= t->period) {
            t->last = now;
            if (t->repeat > 0)
                t->repeat--;
            t->cb(t);
        }
    }
    for (pui_timer_t **p = &timers; *p;) {
        pui_timer_t *t = *p;
        if (!t->repeat) {
            *p = t->next;
            free(t);
        } else
            p = &t->next;
    }
    // A slow frame already consumed its time budget. Advance and paint
    // together so intermediate positions cannot be discarded by a second timer.
    now = pui_tick_get();
    bool advance = pui_anim_count_running() && now - anim.last >= anim.period;
    if (advance) {
        anim.last=now;
        pocket_animate(now);
    }
    if (feedback_changed || advance || pressed != pointer.data.state || now - refresh.last >= refresh.period) {
        feedback_changed = false;
        pui_refr_now(panel);
    }
    if (!queue)
        collect();
}
void pui_init(void) {
    input = pocket_input_new();
    if (!input || !pocket_scene_prepare()) {
        ESP_LOGE("pocket_display", "Cannot allocate PocketJS input or raster buffer");
        abort();
    }
    active = pocket_node(NULL, panel_class);
    top = pocket_node(NULL, panel_class);
    top->flags = 0;
    top->box.bg_opa = 0;
}
