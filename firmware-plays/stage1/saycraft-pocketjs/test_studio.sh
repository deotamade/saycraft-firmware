#!/bin/sh
# Run the staged QuickJS parser and C rasterizer without a badge.
set -eu
out=$1
qjs=$2
main="$out/source/firmware-plays/stage1/saycraft-pocketjs/main"
cjson="$IDF_PATH/components/json/cJSON"
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$out/check"
cd "$out/check"
for source in quickjs dtoa libregexp libunicode; do
    if [ ! -f "$source.o" ] || [ "$qjs/$source.c" -nt "$source.o" ]; then
        cc -std=gnu11 -O2 -DNDEBUG -D_GNU_SOURCE -D__STDC_NO_ATOMICS__=1 -I"$qjs" -c "$qjs/$source.c" -o "$source.o"
    fi
done
cc -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -DSAYCRAFT_JS_FIRMWARE=1 \
    -I"$out/idf/esp-idf/main" -I"$main" -I"$cjson" -I"$qjs" "$here/test_studio.c" \
    "$main/js_runtime.c" "$main/js_view.c" "$main/js_maze.c" "$main/js_3d.c" "$main/decide.c" \
    "$cjson/cJSON.c" quickjs.o dtoa.o libregexp.o libunicode.o -lm -o studio
./studio "$here/windmill.js"
cc -std=c11 -O2 -I"$main/orb" "$main/../tools/host_tests/orb_strips_test.c" "$main/orb/orb.c" -lm -o orb
./orb "$main/orb/orb_texture.bin"
