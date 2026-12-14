/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/** Byte position and time of the next character in a UTF-8 reveal. */
typedef struct {
    size_t shown;
    int64_t next_us;
} saycraft_typewriter_t;

/**
 * Advance one Unicode code point at most.
 * @param writer Reveal position for the current text. Reset to zero on a new string.
 * @param text NUL-terminated UTF-8 text, unchanged during the reveal.
 * @param now Monotonic microseconds.
 * @returns The current prefix length in bytes, or zero when the label does not need a redraw.
 */
size_t saycraft_typewriter_step(saycraft_typewriter_t *writer, const char *text, int64_t now);
