/* SPDX-License-Identifier: Apache-2.0 */
#include "orb_bench.h"

#include <inttypes.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"

enum {
    CASE_COUNT = 4,
    WARM_US = 1200000,
    SAMPLE_US = 4500000,
    HISTOGRAM_MS = 256,
};

static const char *const names[] = {
    "before-idle", "after-idle", "before-listening", "after-listening",
};

static int64_t start_us, last_present_us, render_total_us, gap_total_us;
static uint32_t active_case, rendered, presents, pixels, long_frames, max_ms;
static uint16_t gaps[HISTOGRAM_MS];
static bool collecting, pending;

static void report(void)
{
    const unsigned count = presents > 0 ? presents - 1 : 0;
    unsigned accumulated = 0;
    unsigned p95 = 0;
    for (; p95 < HISTOGRAM_MS - 1; p95++) {
        accumulated += gaps[p95];
        if (accumulated * 100 >= count * 95) break;
    }
    const int64_t fps100 = gap_total_us ? (100000000LL * count) / gap_total_us : 0;
    ESP_LOGI("orb-ab",
             "%s frames=%" PRIu32 " fps100=%" PRId64 " p95_ms=%u max_ms=%" PRIu32
             " long_over_50ms=%" PRIu32 " pixels_per_frame=%" PRIu32 " render_mean_us=%" PRId64,
             names[active_case], presents, fps100, p95, max_ms, long_frames,
             presents ? pixels / presents : 0, rendered ? render_total_us / rendered : 0);
}

static void present(lv_disp_drv_t *driver, uint32_t elapsed, uint32_t area)
{
    (void)driver;
    (void)elapsed;
    if (!pending || !collecting) return;
    pending = false;
    const int64_t now = esp_timer_get_time();
    presents++;
    pixels += area;
    if (last_present_us) {
        const int64_t elapsed_us = now - last_present_us;
        const uint32_t ms = (uint32_t)((elapsed_us + 500) / 1000);
        gap_total_us += elapsed_us;
        gaps[ms < HISTOGRAM_MS ? ms : HISTOGRAM_MS - 1]++;
        if (elapsed_us > 50000) long_frames++;
        if (ms > max_ms) max_ms = ms;
    }
    last_present_us = now;
}

void orb_bench_init(void)
{
    lv_disp_get_default()->driver->monitor_cb = present;
    start_us = esp_timer_get_time();
}

bool orb_bench_running(void)
{
    return start_us != 0 && active_case < CASE_COUNT;
}

bool orb_bench_step(int64_t now, bool *reference, bool *listening)
{
    if (active_case >= CASE_COUNT) return false;
    const int64_t elapsed = now - start_us;
    if (elapsed >= WARM_US + SAMPLE_US) {
        report();
        collecting = false;
        pending = false;
        active_case++;
        if (active_case >= CASE_COUNT) {
            lv_disp_get_default()->driver->monitor_cb = NULL;
            ESP_LOGI("orb-ab", "comparison complete");
            return false;
        }
        memset(gaps, 0, sizeof(gaps));
        rendered = presents = pixels = long_frames = max_ms = 0;
        render_total_us = gap_total_us = last_present_us = 0;
        start_us = now;
    } else {
        collecting = elapsed >= WARM_US;
    }
    *reference = active_case % 2 == 0;
    *listening = active_case >= 2;
    return true;
}

void orb_bench_rendered(int64_t duration_us)
{
    if (!collecting) return;
    pending = true;
    rendered++;
    render_total_us += duration_us;
}
