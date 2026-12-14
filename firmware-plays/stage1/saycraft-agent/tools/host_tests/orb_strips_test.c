/* SPDX-License-Identifier: Apache-2.0 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "orb.h"

static uint16_t full[ORB_SIZE * ORB_SIZE];
static uint16_t partial[ORB_SIZE * ORB_SIZE];
static uint8_t status_mask[112 * 26];

static bool check_strips(orb_t *orb)
{
    orb_prepare(orb);
    orb_fill_rows_paired_stride(orb, full, 0, 0, ORB_SIZE, ORB_SIZE, ORB_SIZE);
    for (int y = 0; y < ORB_SIZE; y += 2) {
        int lo = 0, hi = ORB_SIZE;
        if (orb_clip_strip(orb, y, 2, &lo, &hi))
            orb_fill_rows_paired_stride(orb, partial + y * ORB_SIZE + lo, lo, y, hi, 2, ORB_SIZE);
    }
    return !memcmp(full, partial, sizeof(full));
}

static unsigned eye_region(int left, int right, int *x, int *y)
{
    unsigned count = 0;
    int sum_x = 0, sum_y = 0;
    for (int row = 65; row < 235; row++) {
        for (int col = left; col < right; col++) {
            const uint16_t p = full[row*ORB_SIZE + col];
            const uint16_t c = (uint16_t)(p>>8 | p<<8);
            const unsigned r = c>>11, g = (c>>5)&63, b = c&31;
            if (r > 2 || g < 5 || g > 12 || b < 4 || b > 8) continue;
            count++;
            sum_x += col;
            sum_y += row;
        }
    }
    if (count) {
        *x = sum_x / (int)count;
        *y = sum_y / (int)count;
    }
    return count;
}

static bool test_idle_look(orb_t *orb, const orb_overlay_t *status)
{
    const int frames[] = {15, 35, 65, 92, 115};
    int x[5], y[5];
    unsigned pose = 0;
    bool eyes_asymmetric = false;
    orb_set_size(orb, .76f, .012f);
    orb_set_tint(orb, 0x70cbb3, .8f);
    orb_set_status(orb, status);
    orb_set_idle_look(orb, true);
    for (int frame = 1; frame <= 150; frame++) {
        orb_update(orb, 1.0f / 30, ORB_IDLE, 0);
        if (!check_strips(orb)) return false;
        if (pose < 5 && frame == frames[pose]) {
            if (eye_region(70, 290, &x[pose], &y[pose]) < 500) return false;
            pose++;
        }
        if (frame == 136) {
            int left_x, left_y, right_x, right_y;
            const unsigned squint = eye_region(70, 155, &left_x, &left_y);
            const unsigned open = eye_region(155, 290, &right_x, &right_y);
            eyes_asymmetric = squint > 100 && open > 2*squint;
        }
    }
    orb_set_idle_look(orb, false);
    orb_set_status(orb, NULL);
    orb_set_size(orb, .96f, 0);
    for (int frame = 0; frame < 35; frame++) {
        orb_update(orb, 1.0f / 30, ORB_IDLE, 0);
        if (!check_strips(orb)) return false;
    }
    int idle_x, idle_y;
    return eyes_asymmetric && x[1]-x[0] > 25 && x[0]-x[2] > 25 &&
           y[0]-y[3] > 20 && y[4]-y[0] > 20 &&
           eye_region(70, 290, &idle_x, &idle_y) < 100;
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    uint8_t texture[ORB_TEX_BYTES];
    FILE *file = fopen(argv[1], "rb");
    if (!file || fread(texture, 1, sizeof(texture), file) != sizeof(texture)) return 2;
    fclose(file);
    const orb_params_t params = { .kick = 0.4f, .restore = 1.0f, .flow = 2.9f, .grain = 0.15f, .radius = 0.96f };
    orb_t *orb = orb_create(&params, texture, malloc, free, 123);
    if (!orb) return 2;
    orb_start_at_size(orb, 0.76f);
    if (!orb_at_size(orb, 0.76f) || orb_at_size(orb, 0.96f)) return 1;
    memset(status_mask, 231, sizeof(status_mask));
    const orb_overlay_t network_arc = { .x = 124, .y = 10, .w = 112, .h = 26,
                                        .opa = 255, .mask = status_mask };
    for (int frame = 0; frame < 80; frame++) {
        const bool connecting = frame < 8;
        const bool listening = frame >= 16 && frame < 34;
        const bool speaking = frame >= 42 && frame < 58;
        const bool compact = connecting || listening;
        orb_set_size(orb, compact ? 0.76f : 0.96f, compact ? 0.012f : 0);
        orb_set_tint(orb, connecting ? 0x669fe5 : 0x52e9d2, compact ? 0.8f : 0);
        orb_set_status(orb, connecting ? &network_arc : NULL);
        const orb_mode_t mode = listening ? ORB_LISTEN : (speaking ? ORB_SPEAK : ORB_IDLE);
        orb_update(orb, 1.0f / 30, mode, listening || speaking ? 0.65f : 0);
        if (!check_strips(orb)) {
            fprintf(stderr, "Dirty strip differs from full rendering at frame %d\n", frame);
            return 1;
        }
    }
    if (!orb_at_size(orb, 0.96f)) return 1;
    if (!test_idle_look(orb, &network_arc)) {
        fprintf(stderr, "Orb eyes did not follow the head turn or a strip kept stale pixels\n");
        return 1;
    }
    orb_destroy(orb);
    puts("Orb strips match across connection, listening, speaking, four-way head turns, and the one-eyed peek");
}
