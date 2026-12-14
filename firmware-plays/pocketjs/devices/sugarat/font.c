// SPDX-License-Identifier: Apache-2.0
#include "pocket_ui.h"

uint32_t pui_txt_encoded_next(const char *text, uint32_t *index) {
    const unsigned char *s = (const unsigned char *)text;
    unsigned i = index ? *index : 0, c = s[i];
    if (!c)
        return 0;
    i++;
    if (c >= 128) {
        int n = c >= 240 ? 3 : c >= 224 ? 2 : c >= 192 ? 1 : 0;
        c = n ? c & (127 >> (n + 1)) : 0xfffd;
        while (n--) {
            if ((s[i] & 192) != 128) {
                c = 0xfffd;
                break;
            }
            c = c * 64 + (s[i++] & 63);
        }
    }
    if (index)
        *index = i;
    return c;
}

// Only the display task measures text and reads the resident bitmap atlases.
static unsigned lookup(const pui_font_t *f, uint32_t cp) {
    static struct entry {
        const pui_font_t *f;
        uint32_t cp;
        unsigned id;
    } cache[128];
    struct entry *e = &cache[cp % 128];
    if (e->f == f && e->cp == cp)
        return e->id;
    const pui_font_fmt_txt_dsc_t *d = f->dsc;
    unsigned id = 0;
    for (int i = 0; i < d->cmap_num; i++) {
        const pui_font_fmt_txt_cmap_t *m = d->cmaps + i;
        unsigned offset = cp - m->range_start;
        if (offset >= m->range_length)
            continue;
        if (!m->unicode_list)
            id = m->glyph_id_start + offset;
        else {
            unsigned lo = 0, hi = m->list_length;
            while (lo < hi) {
                unsigned mid = (lo + hi) / 2;
                if (m->unicode_list[mid] < offset)
                    lo = mid + 1;
                else
                    hi = mid;
            }
            if (lo < m->list_length && m->unicode_list[lo] == offset)
                id = m->glyph_id_start + lo;
        }
        break;
    }
    *e = (struct entry){f, cp, id};
    return id;
}
bool pui_font_get_glyph_dsc(const pui_font_t *f, pui_font_glyph_dsc_t *out, uint32_t cp, uint32_t next) {
    for (; f; f = f->fallback) {
        unsigned id = lookup(f, cp);
        if (!id)
            continue;
        const pui_font_fmt_txt_dsc_t *d = f->dsc;
        const pui_font_fmt_txt_glyph_dsc_t *g = d->glyph_dsc + id;
        int advance = g->adv_w;
        if (d->kern_classes && next) {
            const pui_font_fmt_txt_kern_classes_t *k = d->kern_dsc;
            int a = k->left_class_mapping[id], b = k->right_class_mapping[lookup(f, next)];
            if (a && b)
                advance += (k->class_pair_values[(a - 1) * k->right_class_cnt + b - 1] * d->kern_scale) >> 4;
        }
        *out = (pui_font_glyph_dsc_t){(advance + 8) >> 4, g->box_w, g->box_h, g->ofs_x, g->ofs_y, d->bpp, f};
        return true;
    }
    return false;
}
const uint8_t *pui_font_get_glyph_bitmap(const pui_font_t *f, uint32_t cp) {
    unsigned id = lookup(f, cp);
    return id && f->dsc->glyph_bitmap ? f->dsc->glyph_bitmap + f->dsc->glyph_dsc[id].bitmap_index : NULL;
}
int pui_txt_get_width(const char *s, size_t n, const pui_font_t *f, int gap, int flags) {
    int w = 0;
    for (uint32_t i = 0; i < n && s[i];) {
        uint32_t cp = pui_txt_encoded_next(s, &i);
        pui_font_glyph_dsc_t g;
        if (pui_font_get_glyph_dsc(f, &g, cp, i < n ? pui_txt_encoded_next(s + i, NULL) : 0))
            w += g.adv_w + gap;
    }
    return w ? w - gap : 0;
}
void pui_txt_get_size(pui_point_t *p, const char *s, const pui_font_t *f, int gap, int line, int width,
                      int flags) {
    *p = (pui_point_t){pui_txt_get_width(s, strlen(s), f, gap, flags), f->line_height};
}
