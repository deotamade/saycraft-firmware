/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Starts four timed comparisons using the installed display driver. */
void orb_bench_init(void);

/** Returns whether the benchmark owns the conversation screen. */
bool orb_bench_running(void);

/**
 * Determines whether the current sample uses the old renderer or simulates an open microphone.
 * @param now Current monotonic microseconds.
 * @param reference Receives whether to use the old renderer.
 * @param listening Receives the simulated listening state.
 * @returns True while the comparison is running.
 */
bool orb_bench_step(int64_t now, bool *reference, bool *listening);

/**
 * Records an animation redraw before LVGL submits it to the driver.
 * @param duration_us Elapsed simulation and framebuffer rendering microseconds.
 */
void orb_bench_rendered(int64_t duration_us);
