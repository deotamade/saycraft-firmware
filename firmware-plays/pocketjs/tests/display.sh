#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Run against the staged display component and the host PocketJS static library.
set -eu
out=$(cd "$1" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
port="$out/source/firmware-plays/stage1/saycraft-pocketjs/components/pocket_display"
lib=libsaycraft_pocket_raster.a
if [ -d "$out/launcher/components/pocket_display" ]; then
    port="$out/launcher/components/pocket_display"
    lib=libsugarat_launcher.a
fi
host="$out/check/display"
mkdir -p "$host/freertos"
cargo +stable rustc --manifest-path "$out/renderer/Cargo.toml" --offline --lib \
    --target-dir "$host/target" -- --cfg test
cat > "$host/esp_heap_caps.h" <<'HEADER'
#include <stdlib.h>
#define heap_caps_calloc(n,s,c) calloc(n,s)
#define heap_caps_malloc(s,c) malloc(s)
#define heap_caps_realloc(p,s,c) realloc(p,s)
HEADER
echo '#define ESP_LOGE(tag,...) fprintf(stderr,__VA_ARGS__)' > "$host/esp_log.h"
cat > "$host/esp_timer.h" <<'HEADER'
#include <stdint.h>
extern int64_t now;
#define esp_timer_get_time() now
HEADER
touch "$host/freertos/FreeRTOS.h"
echo '#define vTaskDelay(x) (now+=1000)' > "$host/freertos/task.h"
cc -g -fsanitize=address,undefined -I"$host" -I"$port" "$port"/*.c "$here/display.c" \
    "$host/target/debug/$lib" -o "$host/test"
"$host/test"
