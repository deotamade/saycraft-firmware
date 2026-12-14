// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef __cplusplus
extern "C" {
#endif
// Source compatibility for shared Sugarat board callbacks and generated font tables.
#define PUI_MIN(a, b) ((a) < (b) ? (a) : (b))
#define PUI_MAX(a, b) ((a) > (b) ? (a) : (b))
#define PUI_ABS(a) ((a) < 0 ? -(a) : (a))
#define PUI_CLAMP(a, x, b) PUI_MAX(a, PUI_MIN(x, b))
#define PUI_COLOR_16_SWAP 1
#define PUI_ATTRIBUTE_LARGE_CONST
#define PUI_VERSION_CHECK(a, b, c) 1
#define LVGL_VERSION_MAJOR 8
#define PUI_FONT_DECLARE(f) extern const pui_font_t f
#define PUI_FONT_DEFAULT (&pui_font_montserrat_14)
#define CONFIG_PUI_DISP_DEF_REFR_PERIOD 30
#define CONFIG_PUI_INDEV_DEF_READ_PERIOD 10
#define PUI_TAP_SLOP 14
#define PUI_HIT_PADDING 4
#define PUI_USE_SNAPSHOT 1
#define PUI_TRIGO_SHIFT 15
#define PUI_TRIGO_SIN_MAX 32767
#define PUI_OPA_COVER 255
#define PUI_OPA_TRANSP 0
#define PUI_OPA_20 51
#define PUI_OPA_50 127
#define PUI_OPA_70 178
#define PUI_OPA_80 204
#define PUI_OPA_90 229
#define PUI_RADIUS_CIRCLE 32767
typedef int16_t pui_coord_t;
typedef uint8_t pui_opa_t;
typedef int pui_dir_t, pui_event_code_t, pui_indev_state_t, pui_draw_mask_res_t;
typedef struct {
    int16_t x, y;
} pui_point_t;
typedef struct {
    int16_t x1, y1, x2, y2;
} pui_area_t;
typedef union {
    uint16_t full;
} pui_color_t;
typedef union {
    uint32_t full;
    struct {
        uint8_t blue, green, red, alpha;
    } ch;
} pui_color32_t;
static inline int pui_area_get_width(const pui_area_t *a) { return a->x2 - a->x1 + 1; }
static inline int pui_area_get_height(const pui_area_t *a) { return a->y2 - a->y1 + 1; }
bool pui_area_intersect(pui_area_t *, const pui_area_t *, const pui_area_t *);
void pui_area_join(pui_area_t *, const pui_area_t *, const pui_area_t *);
static inline pui_color_t pui_color_make(uint8_t r, uint8_t g, uint8_t b) {
    pui_color_t c = {__builtin_bswap16((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3))};
    return c;
}
static inline pui_color_t pui_color_hex(uint32_t c) { return pui_color_make(c >> 16, c >> 8, c); }
#define pui_color_white() pui_color_hex(0xffffff)
#define pui_color_black() pui_color_hex(0)
static inline uint32_t pui_color_to32(pui_color_t c) {
    unsigned v = __builtin_bswap16(c.full);
    return 0xff000000 | ((v >> 11) * 255 / 31 << 16) | (((v >> 5) & 63) * 255 / 63 << 8) |
           ((v & 31) * 255 / 31);
}
static inline int pui_color_brightness(pui_color_t c) {
    uint32_t v = pui_color_to32(c);
    return (3 * ((v >> 16) & 255) + 6 * ((v >> 8) & 255) + (v & 255)) / 10;
}
pui_color_t pui_color_mix(pui_color_t, pui_color_t, uint8_t);
#define pui_trigo_sin(a) ((int32_t)lroundf(sinf((a) * 0.01745329252f) * 32767))
#define pui_trigo_cos(a) pui_trigo_sin((a) + 90)
enum {
    PUI_FONT_SUBPX_NONE,
    PUI_FONT_FMT_TXT_CMAP_FORMAT0_TINY,
    PUI_FONT_FMT_TXT_CMAP_SPARSE_TINY,
    PUI_FONT_FMT_TXT_PLAIN,
    PUI_TEXT_FLAG_NONE,
    PUI_TEXT_ALIGN_CENTER,
    PUI_TEXT_ALIGN_RIGHT,
    PUI_LABEL_LONG_DOT
};
typedef struct {
    unsigned bitmap_index, adv_w;
    int16_t box_w, box_h, ofs_x, ofs_y;
} pui_font_fmt_txt_glyph_dsc_t;
typedef struct {
    unsigned range_start, range_length, glyph_id_start;
    const uint16_t *unicode_list;
    const void *glyph_id_ofs_list;
    unsigned list_length, type;
} pui_font_fmt_txt_cmap_t;
typedef struct {
    const int8_t *class_pair_values;
    const uint8_t *left_class_mapping, *right_class_mapping;
    int left_class_cnt, right_class_cnt;
} pui_font_fmt_txt_kern_classes_t;
typedef int pui_font_fmt_txt_glyph_cache_t;
typedef struct {
    const uint8_t *glyph_bitmap;
    const pui_font_fmt_txt_glyph_dsc_t *glyph_dsc;
    const pui_font_fmt_txt_cmap_t *cmaps;
    const pui_font_fmt_txt_kern_classes_t *kern_dsc;
    int kern_scale, cmap_num, bpp, kern_classes, bitmap_format;
    void *cache;
} pui_font_fmt_txt_dsc_t;
typedef struct font {
    int get_glyph_dsc, get_glyph_bitmap, line_height, base_line, subpx, underline_position,
        underline_thickness;
    const struct font *fallback;
    const pui_font_fmt_txt_dsc_t *dsc;
    void *user_data;
} pui_font_t;
#define pui_font_get_glyph_dsc_fmt_txt 1
#define pui_font_get_bitmap_fmt_txt 1
typedef struct {
    int adv_w, box_w, box_h, ofs_x, ofs_y, bpp;
    const pui_font_t *resolved_font;
} pui_font_glyph_dsc_t;
PUI_FONT_DECLARE(pui_font_montserrat_14);
PUI_FONT_DECLARE(pui_font_montserrat_20);
PUI_FONT_DECLARE(pui_font_montserrat_32);
uint32_t pui_txt_encoded_next(const char *, uint32_t *);
bool pui_font_get_glyph_dsc(const pui_font_t *, pui_font_glyph_dsc_t *, uint32_t, uint32_t);
const uint8_t *pui_font_get_glyph_bitmap(const pui_font_t *, uint32_t);
int pui_txt_get_width(const char *, size_t, const pui_font_t *, int, int);
void pui_txt_get_size(pui_point_t *, const char *, const pui_font_t *, int, int, int, int);
#define pui_font_get_line_height(f) ((f)->line_height)
enum {
    PUI_GRAD_DIR_NONE,
    PUI_GRAD_DIR_VER,
    PUI_DRAW_MASK_TYPE_LINE,
    PUI_DRAW_MASK_RES_TRANSP,
    PUI_DRAW_MASK_RES_CHANGED,
    PUI_DRAW_MASK_RES_FULL_COVER
};
typedef struct {
    void *buf;
    const pui_area_t *buf_area, *clip_area;
} pui_draw_ctx_t;
typedef struct {
    int radius, border_width, bg_opa, border_opa;
    pui_color_t bg_color, border_color;
    struct {
        int dir, stops_count;
        struct {
            pui_color_t color;
            int frac;
        } stops[2];
    } bg_grad;
} pui_draw_rect_dsc_t;
typedef struct {
    pui_color_t color;
    int width, opa;
    bool round_start, round_end, rounded;
} pui_draw_line_dsc_t;
typedef pui_draw_line_dsc_t pui_draw_arc_dsc_t;
typedef struct {
    pui_color_t color;
    const pui_font_t *font;
    int align;
} pui_draw_label_dsc_t;
#define pui_draw_rect_dsc_init(p) (*(p) = (pui_draw_rect_dsc_t){.bg_opa = 255, .border_opa = 255})
#define pui_draw_line_dsc_init(p) (*(p) = (pui_draw_line_dsc_t){.width = 1, .opa = 255})
#define pui_draw_arc_dsc_init pui_draw_line_dsc_init
#define pui_draw_label_dsc_init(p) (*(p) = (pui_draw_label_dsc_t){.font = PUI_FONT_DEFAULT})
typedef struct {
    int (*apply)(uint8_t *, int16_t, int16_t, int16_t, void *);
    int type;
} pui_draw_mask_common_dsc_t;
typedef struct {
    pui_draw_mask_common_dsc_t dsc;
    pui_area_t area;
    int radius;
} pui_draw_mask_radius_param_t;
void pui_draw_mask_radius_init(pui_draw_mask_radius_param_t *, const pui_area_t *, int, bool);
int pui_draw_mask_add(void *, void *);
int pui_draw_mask_apply(uint8_t *, int, int, int);
bool pui_draw_mask_is_any(const pui_area_t *);
void pui_draw_mask_remove_id(int);
#define pui_draw_mask_free_param(p) ((void)(p))
enum {
    PUI_ALIGN_CENTER = 1,
    PUI_ALIGN_TOP_MID,
    PUI_ALIGN_BOTTOM_MID,
    PUI_ALIGN_LEFT_MID,
    PUI_ALIGN_RIGHT_MID,
    PUI_ALIGN_OUT_BOTTOM_MID,
    PUI_ANIM_OFF,
    PUI_BORDER_SIDE_BOTTOM,
    PUI_COVER_RES_COVER,
    PUI_DIR_LEFT,
    PUI_DIR_RIGHT,
    PUI_DIR_NONE,
    PUI_EVENT_CLICKED,
    PUI_EVENT_COVER_CHECK,
    PUI_EVENT_DELETE,
    PUI_EVENT_DRAW_MAIN,
    PUI_EVENT_DRAW_MAIN_END,
    PUI_EVENT_GESTURE,
    PUI_EVENT_PRESSED,
    PUI_EVENT_PRESSING,
    PUI_EVENT_RELEASED,
    PUI_EVENT_VALUE_CHANGED,
    PUI_IMG_CF_TRUE_COLOR,
    PUI_IMG_CF_TRUE_COLOR_ALPHA,
    PUI_INDEV_TYPE_POINTER,
    PUI_STYLE_TEXT_COLOR
};
enum {
    PUI_RES_OK = 0,
    PUI_INDEV_STATE_RELEASED = 0,
    PUI_INDEV_STATE_PRESSED = 1,
    PUI_OBJ_FLAG_CLICKABLE = 1,
    PUI_OBJ_FLAG_HIDDEN = 2,
    PUI_OBJ_FLAG_PRESS_LOCK = 4,
    PUI_OBJ_FLAG_SCROLLABLE = 8,
    PUI_OBJ_FLAG_USER_1 = 16,
    PUI_PART_MAIN = 0,
    PUI_PART_INDICATOR = 1,
    PUI_PART_KNOB = 2,
    PUI_STATE_DISABLED = 4,
    PUI_STATE_PRESSED = 8
};
typedef struct node pui_obj_t;
typedef struct {
    pui_obj_t *target;
    int code;
    void *user_data;
    pui_draw_ctx_t *draw;
} pui_event_t;
typedef void (*pui_event_cb_t)(pui_event_t *);
typedef void (*pui_async_cb_t)(void *);
typedef struct timer {
    uint32_t period, last;
    void *user_data;
    void (*cb)(struct timer *);
    struct timer *next;
    int repeat;
} pui_timer_t;
typedef struct {
    void *buf1, *buf2;
    unsigned size;
    volatile bool flushing;
} pui_disp_draw_buf_t;
typedef struct pui_disp_drv_t {
    int hor_res, ver_res;
    void (*flush_cb)(struct pui_disp_drv_t *, const pui_area_t *, pui_color_t *);
    pui_disp_draw_buf_t *draw_buf;
    void *user_data;
} pui_disp_drv_t;
typedef struct {
    pui_point_t point;
    int state;
    bool continue_reading;
} pui_indev_data_t;
typedef struct pui_indev_drv_t {
    int type, scroll_limit;
    void (*read_cb)(struct pui_indev_drv_t *, pui_indev_data_t *);
    pui_timer_t *read_timer;
} pui_indev_drv_t;
typedef struct {
    pui_indev_drv_t *driver;
    pui_indev_data_t data;
    int dir;
    bool wait;
} pui_indev_t;
typedef struct {
    struct {
        int w, h, cf;
    } header;
    const uint8_t *data;
    unsigned data_size;
} pui_img_dsc_t;
// A gesture owner can highlight a child without moving pointer capture.
void pui_press_feedback(pui_obj_t *target);
static inline bool pui_tap_moved(int dx, int dy, int limit) {
    return dx * dx + dy * dy > limit * limit;
}
void pui_init(void);
uint32_t pui_tick_get(void);
#define pui_tick_inc(t) ((void)(t))
pui_timer_t *pui_timer_create(void (*)(pui_timer_t *), uint32_t, void *);
#define pui_timer_set_period(t, p) ((t)->period = (p))
#define pui_timer_set_repeat_count(t, n) ((t)->repeat = (n))
#define pui_timer_del(t) ((t)->repeat = 0)
void pui_timer_handler(void);
int pui_async_call(pui_async_cb_t, void *);
pui_timer_t *pui_anim_get_timer(void);
#include "animation.h"
pui_timer_t *pui_disp_get_refr_timer(pui_disp_drv_t *);
#define pui_disp_draw_buf_init(d, a, b, n) (*(d) = (pui_disp_draw_buf_t){a, b, n, false})
#define pui_disp_drv_init(d) memset(d, 0, sizeof(*(d)))
void pui_disp_drv_register(pui_disp_drv_t *);
pui_disp_drv_t *pui_disp_get_default(void);
#define pui_disp_get_draw_buf(d) ((d)->draw_buf)
#define pui_disp_flush_ready(d) ((d)->draw_buf->flushing = false)
uint32_t pui_disp_get_inactive_time(pui_disp_drv_t *);
void pui_refr_now(pui_disp_drv_t *);
#define pui_indev_drv_init(d) memset(d, 0, sizeof(*(d)))
pui_indev_t *pui_indev_drv_register(pui_indev_drv_t *);
pui_indev_t *pui_indev_get_act(void);
pui_indev_t *pui_indev_get_next(pui_indev_t *);
#define pui_indev_get_gesture_dir(i) ((i)->dir)
#define pui_indev_get_state(i) ((i)->data.state)
#define pui_indev_get_point(i, p) (*(p) = (i)->data.point)
#define pui_indev_wait_release(i) ((i)->wait = true)
#define pui_event_get_code(e) ((e)->code)
#define pui_event_get_target(e) ((e)->target)
#define pui_event_get_user_data(e) ((e)->user_data)
#define pui_event_get_draw_ctx(e) ((e)->draw)
#define pui_event_set_cover_res(e, r) ((void)(e))
enum { panel_class, label_kind, canvas_kind, button_class, bar_class, slider_class, line_class, qr_class, image_kind };
pui_obj_t *pocket_node(pui_obj_t *, int);
#define pui_obj_create(p) pocket_node(p, panel_class)
#define pui_label_create(p) pocket_node(p, label_kind)
#define pui_btn_create(p) pocket_node(p, button_class)
#define pui_canvas_create(p) pocket_node(p, canvas_kind)
#define pui_slider_create(p) pocket_node(p, slider_class)
#define pui_bar_create(p) pocket_node(p, bar_class)
#define pui_line_create(p) pocket_node(p, line_class)
pui_obj_t *pui_scr_act(void);
pui_obj_t *pui_layer_top(void);
void pui_scr_load(pui_obj_t *);
pui_obj_t *pui_obj_get_screen(pui_obj_t *);
void pui_obj_add_event_cb(pui_obj_t *, pui_event_cb_t, int, void *);
void pui_obj_del(pui_obj_t *);
void pui_obj_clean(pui_obj_t *);
void pui_obj_del_async(pui_obj_t *);
void pui_obj_invalidate(pui_obj_t *);
void pui_obj_invalidate_area(pui_obj_t *, const pui_area_t *);
void pui_obj_get_coords(pui_obj_t *, pui_area_t *);
void pui_obj_set_size(pui_obj_t *, int, int);
void pui_obj_set_width(pui_obj_t *, int);
void pui_obj_set_height(pui_obj_t *, int);
void pui_obj_set_x(pui_obj_t *, int);
void pui_obj_align(pui_obj_t *, int, int, int);
void pui_obj_align_to(pui_obj_t *, pui_obj_t *, int, int, int);
#define pui_obj_set_pos(o, x, y) pui_obj_align(o, 0, x, y)
#define pui_obj_center(o) pui_obj_align(o, PUI_ALIGN_CENTER, 0, 0)
void pui_obj_add_flag(pui_obj_t *, int);
void pui_obj_clear_flag(pui_obj_t *, int);
bool pui_obj_has_flag(pui_obj_t *, int);
void pui_obj_add_state(pui_obj_t *, int);
void pui_obj_remove_style_all(pui_obj_t *);
void pui_obj_remove_local_style_prop(pui_obj_t *, int, int);
void pui_obj_move_background(pui_obj_t *);
void pui_obj_move_foreground(pui_obj_t *);
void pui_obj_set_user_data(pui_obj_t *, void *);
void *pui_obj_get_user_data(pui_obj_t *);
int pui_obj_get_child_cnt(pui_obj_t *);
pui_obj_t *pui_obj_get_child(pui_obj_t *, int);
extern const int pui_label_class, pui_canvas_class;
bool pui_obj_check_type(pui_obj_t *, const int *);
int pui_obj_get_style_opa(pui_obj_t *, int);
void pui_obj_set_style_text_font(pui_obj_t *, const pui_font_t *, int);
void pui_label_set_text(pui_obj_t *, const char *);
void pui_label_set_text_fmt(pui_obj_t *, const char *, ...);
#define pui_label_set_text_static pui_label_set_text
const char *pui_label_get_text(pui_obj_t *);
void pui_label_set_long_mode(pui_obj_t *, int);
void pui_line_set_points(pui_obj_t *, const pui_point_t *, int);
void pui_bar_set_range(pui_obj_t *, int, int);
void pui_bar_set_value(pui_obj_t *, int, int);
int pui_bar_get_value(pui_obj_t *);
#define pui_slider_set_range pui_bar_set_range
#define pui_slider_set_value pui_bar_set_value
#define pui_slider_get_value pui_bar_get_value
pui_obj_t *pui_qrcode_create(pui_obj_t *, int, pui_color_t, pui_color_t);
int pui_qrcode_update(pui_obj_t *, const void *, unsigned);
void pui_canvas_set_buffer(pui_obj_t *, void *, int, int, int);
void pui_canvas_fill_bg(pui_obj_t *, pui_color_t, int);
void pui_canvas_draw_rect(pui_obj_t *, int, int, int, int, const pui_draw_rect_dsc_t *);
void pui_canvas_draw_line(pui_obj_t *, const pui_point_t *, int, const pui_draw_line_dsc_t *);
void pui_canvas_draw_polygon(pui_obj_t *, const pui_point_t *, int, const pui_draw_rect_dsc_t *);
void pui_canvas_draw_arc(pui_obj_t *, int, int, int, int, int, const pui_draw_arc_dsc_t *);
void pui_canvas_draw_text(pui_obj_t *, int, int, int, const pui_draw_label_dsc_t *, const char *);
void pui_img_set_zoom(pui_obj_t *, int);
void pui_img_set_pivot(pui_obj_t *, int, int);
void pui_img_set_antialias(pui_obj_t *, bool);
unsigned pui_snapshot_buf_size_needed(pui_obj_t *, int);
int pui_snapshot_take_to_buf(pui_obj_t *, int, pui_img_dsc_t *, void *, size_t);
#include "widgets.h"
#define pui_draw_line pocket_scene_line
#define pui_draw_rect pocket_scene_rect
void pocket_scene_line(pui_draw_ctx_t *, const pui_draw_line_dsc_t *, const pui_point_t *,
                       const pui_point_t *);
void pocket_scene_rect(pui_draw_ctx_t *, const pui_draw_rect_dsc_t *, const pui_area_t *);
void pui_obj_set_style_bg_color(pui_obj_t *, pui_color_t, int);
void pui_obj_set_style_border_color(pui_obj_t *, pui_color_t, int);
void pui_obj_set_style_text_color(pui_obj_t *, pui_color_t, int);
void pui_obj_set_style_line_color(pui_obj_t *, pui_color_t, int);
void pui_obj_set_style_bg_opa(pui_obj_t *, int, int);
void pui_obj_set_style_border_opa(pui_obj_t *, int, int);
void pui_obj_set_style_border_side(pui_obj_t *, int, int);
void pui_obj_set_style_border_width(pui_obj_t *, int, int);
void pui_obj_set_style_line_rounded(pui_obj_t *, int, int);
void pui_obj_set_style_line_width(pui_obj_t *, int, int);
void pui_obj_set_style_opa(pui_obj_t *, int, int);
void pui_obj_set_style_pad_all(pui_obj_t *, int, int);
void pui_obj_set_style_radius(pui_obj_t *, int, int);
void pui_obj_set_style_shadow_width(pui_obj_t *, int, int);
void pui_obj_set_style_text_align(pui_obj_t *, int, int);
#ifdef __cplusplus
}
#endif
