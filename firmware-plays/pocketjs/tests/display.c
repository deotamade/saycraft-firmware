// SPDX-License-Identifier: Apache-2.0
#include "pocket_ui.h"
#include <assert.h>
#include <stdio.h>
int64_t now;
static int px, presses, clicks, down, dx, reads;
static uint16_t sample;
static void flush(pui_disp_drv_t *d, const pui_area_t *a, pui_color_t *p) {
    px += pui_area_get_width(a) * pui_area_get_height(a);
    sample = p[pui_area_get_width(a) * pui_area_get_height(a) / 2 + 10].full;
    pui_disp_flush_ready(d);
}
static void contact(pui_indev_drv_t *d, pui_indev_data_t *p) {
    reads++;
    p->point = (pui_point_t){125 + dx, 125};
    p->state = down;
}
static void click(pui_event_t *e) { clicks++; }
static void press(pui_event_t *e) { presses++; }
static void tick(int pressed) {
    px = 0;
    now += 35000;
    down = pressed;
    pui_timer_handler();
}
static pui_obj_t *row;
static void highlight(pui_event_t *e) { pui_press_feedback(row); }

static void taps(void) {
    pui_obj_t *root = pui_obj_create(NULL);
    pui_scr_load(root);
    row = pui_obj_create(root);
    pui_obj_set_pos(row, 100, 100);
    pui_obj_set_size(row, 50, 50);
    pui_obj_clear_flag(row, PUI_OBJ_FLAG_CLICKABLE);
    pui_obj_add_event_cb(root, highlight, PUI_EVENT_PRESSED, NULL);
    pui_obj_add_event_cb(root, click, PUI_EVENT_CLICKED, NULL);
    tick(0);
    int initial = clicks, count = reads;
    down = 1;
    now += 9000;
    pui_timer_handler();
    assert(reads == count);
    now += 1000;
    pui_timer_handler();
    assert(reads == count + 1 && sample != 0xffff && clicks == initial);
    dx = 14;
    down = 0;
    now += 10000;
    pui_timer_handler();
    assert(sample == 0xffff && clicks == initial + 1);
    dx = 0;
    tick(1);
    dx = 16;
    now += 10000;
    pui_timer_handler();
    assert(sample == 0xffff);
    dx = 0;
    tick(0);
    assert(clicks == initial + 1);
    tick(1);
    pui_obj_del(row);
    pui_scr_load(pui_obj_create(NULL));
    tick(0);
    assert(clicks == initial + 1);
    assert(!pui_tap_moved(14, 0, PUI_TAP_SLOP));
    assert(pui_tap_moved(11, 11, PUI_TAP_SLOP));
}

static int completed;
static void move(void *obj, int32_t x) { pui_obj_set_style_translate_x(obj, x, 0); }
static void finish(pui_anim_t *anim) { completed++; }

static void transitions(void) {
    pui_obj_t *panel = pui_obj_create(pui_scr_act());
    pui_anim_t a = {.var=panel, .exec=move, .ready=finish, .from=0, .to=100, .duration=140};
    pui_anim_start(&a);
    tick(0);
    assert(pui_obj_get_style_translate_x(panel, 0) == 25);
    now += 200000;
    tick(0);
    assert(completed == 1 && pui_obj_get_style_translate_x(panel, 0) == 100);
    pui_anim_start(&a);
    pui_anim_start(&a);
    assert(pui_anim_count_running() == 1);
    pui_obj_del(panel);
    now += 200000;
    tick(0);
    assert(completed == 1 && !pui_anim_count_running());
}

static unsigned background_draws;
static void observe(pui_event_t *event) { background_draws++; }

static void pages(void) {
    static uint16_t frame[360][360];
    pui_img_dsc_t shot;
    pui_obj_t *root = pui_obj_create(NULL);
    pui_scr_load(root);
    pui_obj_t *base = pui_obj_create(root);
    pui_obj_set_size(base, 360, 360);
    pui_obj_set_style_bg_color(base, pui_color_black(), 0);
    pui_obj_add_event_cb(base, observe, PUI_EVENT_DRAW_MAIN, NULL);
    pui_obj_t *sheet = pui_obj_create(root);
    pui_obj_set_size(sheet, 360, 360);
    pui_obj_set_style_translate_x(sheet, 99, 0);
    pui_obj_t *row = pui_obj_create(sheet);
    pui_obj_set_size(row, 130, 40);
    pui_obj_set_style_radius(row, 20, 0);
    pui_obj_set_style_border_width(row, 2, 0);
    pui_obj_set_style_border_color(row, pui_color_black(), 0);
    pui_obj_set_style_bg_color(row, pui_color_hex(0xff0000), 0);
    assert(pui_snapshot_take_to_buf(root, PUI_IMG_CF_TRUE_COLOR, &shot, frame, sizeof frame) == PUI_RES_OK);
    assert(background_draws == 1 && frame[100][98] == 0 && frame[100][99] == 0xffff);
    assert(frame[0][99] == 0xffff && frame[20][100] == 0 && frame[20][102] == pui_color_hex(0xff0000).full);
    pui_obj_set_style_translate_x(sheet, 0, 0);
    assert(pui_snapshot_take_to_buf(root, PUI_IMG_CF_TRUE_COLOR, &shot, frame, sizeof frame) == PUI_RES_OK);
    assert(background_draws == 1 && frame[100][0] == 0xffff);
    pui_obj_set_style_bg_opa(sheet, 128, 0);
    assert(pui_snapshot_take_to_buf(root, PUI_IMG_CF_TRUE_COLOR, &shot, frame, sizeof frame) == PUI_RES_OK);
    assert(background_draws == 2 && frame[100][0] != 0 && frame[100][0] != 0xffff);
}

static void blend_channels(void) {
    pui_color_t red = pui_color_hex(0xff0000), cyan = pui_color_hex(0x00ffff);
    for (int i = 0; i < 256; i++) {
        unsigned c = __builtin_bswap16(pui_color_mix(red, cyan, i).full);
        int k = i + (i >> 7);
        assert((c >> 11) == (31 * k + 128) / 256);
        assert(((c >> 5) & 63) == (63 * (256 - k) + 128) / 256);
        assert((c & 31) == (31 * (256 - k) + 128) / 256);
    }
}

int main(void) {
    static uint16_t buf[360 * 360];
    pui_init();
    pui_disp_draw_buf_t b = {.buf1 = buf, .size = 360 * 360};
    pui_disp_drv_t d = {.draw_buf = &b, .flush_cb = flush};
    pui_disp_drv_register(&d);
    pui_scr_load(pui_obj_create(NULL));
    pui_indev_drv_t pointer = {.read_cb = contact, .scroll_limit = 15};
    pui_indev_drv_register(&pointer);
    pui_obj_t *button = pui_btn_create(pui_layer_top());
    pui_obj_set_size(button, 50, 50);
    pui_obj_set_pos(button, 100, 100);
    pui_obj_set_style_bg_color(button, pui_color_hex(0xff0000), PUI_STATE_PRESSED);
    pui_obj_add_event_cb(button, press, PUI_EVENT_PRESSED, NULL);
    pui_obj_add_event_cb(button, click, PUI_EVENT_CLICKED, NULL);
    tick(0);
    assert(px == 129600);
    tick(0);
    assert(px == 0);
    tick(1);
    assert(px == 2500 && presses == 1 && clicks == 0 && sample == pui_color_hex(0xff0000).full);
    tick(0);
    assert(px == 2500 && clicks == 1 && sample != pui_color_hex(0xff0000).full);
    pui_scr_load(pui_obj_create(NULL));
    tick(0);
    tick(1);
    tick(0);
    assert(clicks == 2);
    pui_obj_del(button);
    tick(0);
    tick(1);
    tick(0);
    assert(clicks == 2);
    taps();
    transitions();
    pages();
    blend_channels();
    printf("PASS 10ms sampling, tap drift, drag cancellation, press/release 2500 pixels each, idle 0, full 129600, overlay survives screen change, "
           "deletion removes hit, page clipping, animation timing and RGB565 blending\n");
}
