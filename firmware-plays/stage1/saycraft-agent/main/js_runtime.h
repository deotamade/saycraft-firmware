/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SAYCRAFT_JS_SOURCE_PREFIX "// saycraft-js\n"

typedef struct saycraft_js_guest saycraft_js_guest_t;

/** Evaluates app source in a fresh guest. The caller owns the returned guest. */
saycraft_js_guest_t *saycraft_js_guest_open(const char *source);

/** Releases the guest and its heap. Accepts NULL. */
void saycraft_js_guest_close(saycraft_js_guest_t *guest);
