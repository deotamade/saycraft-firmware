// SPDX-License-Identifier: Apache-2.0
#pragma once
enum { PUI_EVENT_ALL=60, PUI_EVENT_DRAW_POST, PUI_EVENT_PRESS_LOST, PUI_LABEL_LONG_WRAP,
PUI_ALIGN_BOTTOM_LEFT, PUI_ALIGN_TOP_LEFT, PUI_FLEX_FLOW_ROW, PUI_FLEX_ALIGN_CENTER,
PUI_FLEX_ALIGN_END, PUI_IMG_CF_ALPHA_1BIT, PUI_IMG_CF_ALPHA_4BIT, PUI_IMG_CF_INDEXED_8BIT, PUI_IMG_CF_RGB565A8 };
enum {PUI_OBJ_FLAG_EVENT_BUBBLE=32,PUI_OBJ_FLAG_GESTURE_BUBBLE=64,PUI_OBJ_FLAG_SCROLL_CHAIN=128};
#define PUI_SIZE_CONTENT (-1)
#define PUI_COORD_MAX 32767
#define PUI_IMG_ZOOM_NONE 256
#define PUI_IMG_PX_SIZE_ALPHA_BYTE 3
#define PUI_CANVAS_BUF_SIZE_TRUE_COLOR(w,h) ((w)*(h)*2)
#define pui_color_darken(c,v) pui_color_mix(pui_color_black(),c,v)
#define pui_color_lighten(c,v) pui_color_mix(pui_color_white(),c,v)
#define pui_layer_sys pui_layer_top
#define pui_img_create(p) pocket_node(p,image_kind)
#define pui_img_cache_invalidate_src(src) ((void)(src))
typedef int pui_flex_flow_t;
typedef struct {const pui_font_t *font; pui_color_t color;bool has_color;} pui_style_t;
#define pui_style_init(s) (*(s)=(pui_style_t){0})
#define pui_style_set_text_font(s,f) ((s)->font=(f))
#define pui_style_set_text_color(s,c) ((s)->color=(c),(s)->has_color=true)
void pui_obj_add_style(pui_obj_t*,const pui_style_t*,int);
extern const int pui_img_class;
void pui_img_set_src(pui_obj_t*,const void*);
void pui_disp_trig_activity(pui_disp_drv_t*);
void pui_obj_set_y(pui_obj_t*,int);
void pui_obj_clear_state(pui_obj_t*,int);
int pui_obj_get_style_translate_x(pui_obj_t*,int);
pui_color_t pui_obj_get_style_bg_color(pui_obj_t*,int);
void pui_obj_set_flex_flow(pui_obj_t*,int);
void pui_obj_set_flex_align(pui_obj_t*,int,int,int);
void pocket_rotated_glyph(pui_draw_ctx_t*,int,int,int,const uint8_t*,int,int,uint32_t,uint8_t);
void pui_obj_set_style_translate_x(pui_obj_t*,int,int);
void pui_obj_set_style_max_width(pui_obj_t*,int,int);
void pui_obj_set_style_text_letter_space(pui_obj_t*,int,int);
void pui_obj_set_style_img_opa(pui_obj_t*,int,int);
void pui_obj_set_style_img_recolor_opa(pui_obj_t*,int,int);
void pui_obj_set_style_outline_width(pui_obj_t*,int,int);
void pui_obj_set_style_outline_opa(pui_obj_t*,int,int);
void pui_obj_set_style_outline_pad(pui_obj_t*,int,int);
void pui_obj_set_style_pad_bottom(pui_obj_t*,int,int);
void pui_obj_set_style_pad_column(pui_obj_t*,int,int);
void pui_obj_set_style_clip_corner(pui_obj_t*,int,int);
void pui_obj_set_style_img_recolor(pui_obj_t*,pui_color_t,int);
void pui_obj_set_style_outline_color(pui_obj_t*,pui_color_t,int);
#define PUI_SYMBOL_LIST            "\xEF\x80\x8B" /*61451, 0xF00B*/
#define PUI_SYMBOL_OK              "\xEF\x80\x8C" /*61452, 0xF00C*/
#define PUI_SYMBOL_SETTINGS        "\xEF\x80\x93" /*61459, 0xF013*/
#define PUI_SYMBOL_HOME            "\xEF\x80\x95" /*61461, 0xF015*/
#define PUI_SYMBOL_DOWNLOAD        "\xEF\x80\x99" /*61465, 0xF019*/
#define PUI_SYMBOL_REFRESH         "\xEF\x80\xA1" /*61473, 0xF021*/
#define PUI_SYMBOL_MUTE            "\xEF\x80\xA6" /*61478, 0xF026*/
#define PUI_SYMBOL_VOLUME_MAX      "\xEF\x80\xA8" /*61480, 0xF028*/
#define PUI_SYMBOL_LEFT            "\xEF\x81\x93" /*61523, 0xF053*/
#define PUI_SYMBOL_RIGHT           "\xEF\x81\x94" /*61524, 0xF054*/
#define PUI_SYMBOL_EYE_CLOSE       "\xEF\x81\xB0" /*61552, 0xF070*/
#define PUI_SYMBOL_WIFI            "\xEF\x87\xAB" /*61931, 0xF1EB*/
#define PUI_SYMBOL_EDIT            "\xEF\x8C\x84" /*62212, 0xF304*/
#define PUI_SYMBOL_BACKSPACE       "\xEF\x95\x9A" /*62810, 0xF55A*/
