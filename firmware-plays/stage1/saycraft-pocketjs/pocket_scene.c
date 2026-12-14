// SPDX-License-Identifier: Apache-2.0
#include "pocket_scene.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "miniz.h"
#include "sdgoods_lcd.h"
#ifdef SAYCRAFT_VOICE_BENCH
#include "esp_log.h"
#include "esp_timer.h"
#endif

enum { PLAY_SIDE = 360, PRESENT_ROWS = 16 };

extern bool pocket_rgb565_layer(const target_t *target, int16_t x, int16_t y, uint16_t side,
                                const orb_t *orb, void (*fill)(const orb_t *, uint16_t *, int, int, int, int, int));
extern bool saycraft_play_draw(pocket_play_t *play, uint8_t *pixels, const int16_t area[4],
                              const int16_t clip[4], bool swap);
extern bool saycraft_play_arcade_damage(const pocket_play_t *play, size_t index, int16_t rect[4]);

/* The gameplay draw callbacks run serially on the display task. */
static uint8_t *present_pixels;

void pocket_scene_damage_region(pui_area_t *damage, pui_obj_t *object, const pui_area_t *area)
{
    pui_area_t bounds, changed;
    pui_obj_get_coords(object, &bounds);
    if (area) {
        if (!pui_area_intersect(&changed, &bounds, area)) return;
    } else {
        changed = bounds;
    }
    if (!damage) pui_obj_invalidate_area(object, &changed);
    else if (damage->x1 > damage->x2 || damage->y1 > damage->y2) *damage = changed;
    else {
        pui_area_t joined;
        pui_area_join(&joined, damage, &changed);
        *damage = joined;
    }
}

void pocket_scene_arcade_score(const pocket_play_t *play, pui_draw_ctx_t *draw)
{
    uint32_t readout[3];
    if (saycraft_play_arcade_readout(play, readout)) {
        const pui_area_t areas[] = {{110, 31, 249, 76}, {82, 282, 175, 318}, {184, 282, 277, 318}};
        const char *const captions[] = {"RPM", "SPINS", "BEST RPM"};
        for (size_t i = 0; i < 3; i++) {
            char value[16];
            snprintf(value, sizeof(value), "%lu", (unsigned long)readout[i]);
            pui_area_t number = areas[i], caption = areas[i];
            number.y2 -= 15;
            caption.y1 = number.y2 + 1;
            pocket_scene_text(draw, value, &pui_font_montserrat_20, &number, false, 0xf0f8ed, PUI_OPA_COVER);
            pocket_scene_text(draw, captions[i], &pui_font_montserrat_14, &caption, false, 0x71829e, PUI_OPA_COVER);
        }
        return;
    }
    char score[24];
    snprintf(score, sizeof(score), "SCORE  %lu", (unsigned long)readout[0]);
    const pui_area_t area = {70, 26, 290, 53};
    pocket_scene_text(draw, score, &pui_font_montserrat_20, &area, false, 0xf0f8ed, PUI_OPA_COVER);
}

static bool present_rect(const int16_t rect[4], pocket_scene_band_fn paint, void *context)
{
    /* The display task owns this buffer. The panel driver waits for each strip. */
    if (!present_pixels)
        present_pixels = heap_caps_malloc(PLAY_SIDE * PRESENT_ROWS * sizeof(uint16_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!present_pixels) return false;
    for (int y = rect[1]; y < rect[3];) {
        const int bottom = PUI_MIN(y + PRESENT_ROWS, rect[3]);
        const size_t count = (size_t)(rect[2] - rect[0]) * (bottom - y);
        memset(present_pixels, 0, count * sizeof(uint16_t));
        pui_area_t band = { rect[0], y, rect[2] - 1, bottom - 1 };
        pui_draw_ctx_t draw = {.buf = present_pixels, .buf_area = &band, .clip_area = &band};
        if (!paint(&draw, context)) return false;
        if (sdgoods_lcd_draw_bitmap_safe(rect[0], y, rect[2], bottom, present_pixels) != ESP_OK)
            return false;
        y = bottom;
    }
    return true;
}

static bool paint_arcade_band(pui_draw_ctx_t *draw, void *context)
{
    pocket_play_t *play = context;
    const pui_area_t *band = draw->buf_area;
    const int16_t rect[] = {band->x1, band->y1, band->x2 + 1, band->y2 + 1};
    if (!saycraft_play_draw(play, draw->buf, rect, rect, PUI_COLOR_16_SWAP)) return false;
    pocket_scene_arcade_score(play, draw);
    return true;
}

bool pocket_scene_present_view(const pui_area_t *area, pocket_scene_band_fn paint, void *context)
{
    const int16_t rect[] = {area->x1, area->y1, area->x2 + 1, area->y2 + 1};
    const bool sent = present_rect(rect, paint, context);
#ifdef SAYCRAFT_VOICE_BENCH
    if (sent) {
        static int64_t last;
        const int64_t now = esp_timer_get_time();
        if (now - last >= 1000000) {
            ESP_LOGI("pocket-present", "view=%dx%d", rect[2] - rect[0], rect[3] - rect[1]);
            last = now;
        }
    }
#endif
    return sent;
}

bool pocket_scene_present_arcade(pocket_play_t *play)
{
    int16_t rect[4];
#ifdef SAYCRAFT_VOICE_BENCH
    static int64_t stats_since;
    static unsigned frames, pixels;
#endif
    for (size_t i = 0; saycraft_play_arcade_damage(play, i, rect); i++) {
        if (!present_rect(rect, paint_arcade_band, play)) return false;
#ifdef SAYCRAFT_VOICE_BENCH
        pixels += (rect[2] - rect[0]) * (rect[3] - rect[1]);
#endif
    }
#ifdef SAYCRAFT_VOICE_BENCH
    const int64_t now = esp_timer_get_time();
    if (!stats_since) stats_since = now;
    frames++;
    if (now - stats_since >= 1000000) {
        ESP_LOGI("pocket-present", "frames=%u pixels=%u elapsed_ms=%ld",
                 frames, pixels, (long)((now - stats_since) / 1000));
        stats_since = now;
        frames = pixels = 0;
    }
#endif
    return true;
}

void pocket_scene_invalidate_arcade(const pocket_play_t *play, pui_obj_t *surface)
{
    pui_area_t origin;
    pui_obj_get_coords(surface, &origin);
    int16_t rect[4];
    for (size_t i = 0; saycraft_play_arcade_damage(play, i, rect); i++) {
        const pui_area_t area = {
            origin.x1 + rect[0], origin.y1 + rect[1],
            origin.x1 + rect[2] - 1, origin.y1 + rect[3] - 1,
        };
        pui_obj_invalidate_area(surface, &area);
    }
}

/* The decoder and its output use PSRAM to keep them off the display stack. */
bool saycraft_pocket_inflate(const uint8_t *input, size_t input_size, uint8_t *output, size_t output_size)
{
    tinfl_decompressor *decoder = heap_caps_malloc(sizeof(*decoder), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!decoder) return false;
    tinfl_init(decoder);
    size_t consumed = input_size, produced = output_size;
    const tinfl_status status = tinfl_decompress(decoder, input, &consumed, output, output, &produced,
        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    heap_caps_free(decoder);
    return status == TINFL_STATUS_DONE && consumed == input_size && produced == output_size;
}

void pocket_scene_paint(pocket_play_t *play, pui_draw_ctx_t *draw)
{
    const pui_area_t *buffer = draw->buf_area, *clip = draw->clip_area;
    const int16_t area[] = {buffer->x1, buffer->y1, buffer->x2 + 1, buffer->y2 + 1};
    const int16_t bounds[] = {clip->x1, clip->y1, clip->x2 + 1, clip->y2 + 1};
    saycraft_play_draw(play, draw->buf, area, bounds, PUI_COLOR_16_SWAP);
}

void pocket_scene_orb(pui_draw_ctx_t *draw, const orb_t *orb, const pui_area_t *area)
{
    const target_t out = pocket_target(draw);
    const int x = area->x1 - draw->buf_area->x1, y = area->y1 - draw->buf_area->y1;
    if (!pocket_rgb565_layer(&out, x, y, ORB_SIZE, orb, orb_fill_base)) return;
    uint32_t rgb;
    const orb_overlay_t *s = orb_caption(orb, &rgb);
    if (s->mask && s->opa && x+s->x < out.clip[2] && x+s->x+s->w > out.clip[0] &&
        y+s->y < out.clip[3] && y+s->y+s->h > out.clip[1])
        pocket_rgb565_mask(&out, s->mask, x+s->x, y+s->y, s->w, s->h, rgb, s->opa);
}
