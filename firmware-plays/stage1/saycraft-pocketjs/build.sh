#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
set -eu

if [ "$#" -ne 3 ]; then
    printf '%s\n' 'Usage: build.sh POCKETJS_SOURCE QUICKJS_COMPONENT OUTPUT_DIR' >&2
    exit 2
fi
experiment=$(cd "$(dirname "$0")" && pwd)
baseline=$(cd "$experiment/../saycraft-agent" && pwd)
pocket_source=$(cd "$1" && pwd)
quickjs=$(cd "$2" && pwd)
region=${SAYCRAFT_MINIMAX_REGION:-intl}
case "$region" in
    intl) keys="$baseline/.runtime" ;;
    cn) keys="$baseline/.runtime/cn" ;;
    *) echo "Select intl or cn for SAYCRAFT_MINIMAX_REGION" >&2; exit 2 ;;
esac
case "${SAYCRAFT_VOICE_BENCH:-OFF}" in
    OFF) project=saycraft_quickjs ;;
    ON) project=saycraft_3d_test ;;
    *) echo "Select ON or OFF for SAYCRAFT_VOICE_BENCH" >&2; exit 2 ;;
esac
mkdir -p "$3"
output=$(cd "$3" && pwd)
case "$output/" in "$baseline/"*|"$pocket_source/"*|"$quickjs/"*) exit 2 ;; esac

port=${POCKETJS_SUGARAT_DIR:-"$experiment/../../pocketjs/devices/sugarat"}
port=$(cd "$port" && pwd)
crate="$output/renderer"
mkdir -p "$crate"
cp "$experiment/renderer/lib.rs" "$experiment/renderer/play.rs" "$experiment/renderer/diorama.rs" \
    "$experiment/renderer/spinner.rs" "$port/wide_stack.rs" "$port/input.rs" "$port/surface.rs" "$crate/"
"${SAYCRAFT_ASSET_PYTHON:-python3}" "$experiment/bake_boards.py" "$crate/boards.bin"
python3 - "$pocket_source" "$experiment/renderer/Cargo.toml.in" "$crate/Cargo.toml" <<'PYTHON'
import json
import sys
from pathlib import Path
source, template, output = sys.argv[1:]
escaped = json.dumps(source, ensure_ascii=False)[1:-1]
Path(output).write_text(Path(template).read_text().replace("@POCKET_SOURCE@", escaped))
PYTHON
vendor=$(rustc +esp --print sysroot)/lib/rustlib/src/rust/library/vendor
set --
if [ -d "$vendor" ]; then
    dependencies="$crate/vendor"
    if ! cargo +esp vendor --offline --manifest-path "$crate/Cargo.toml" "$dependencies" > /dev/null; then
        cargo +esp vendor --manifest-path "$crate/Cargo.toml" "$dependencies" > /dev/null
    fi
    for component in "$vendor"/*; do
        name=${component##*/}
        if [ ! -e "$dependencies/$name" ]; then ln -s "$component" "$dependencies/$name"; fi
    done
    set -- --offline --config 'source.crates-io.replace-with="esp-build-vendor"' \
        --config "source.esp-build-vendor.directory='$dependencies'"
fi
cargo +esp build "$@" --manifest-path "$crate/Cargo.toml" --target xtensa-esp32s3-none-elf \
    --release -Zbuild-std=core,alloc
archive="$crate/target/xtensa-esp32s3-none-elf/release/libsaycraft_pocket_raster.a"

stage="$output/source/firmware-plays/stage1/saycraft-pocketjs"
mkdir -p "$stage"
for sibling in grok-talk sugarat-fluid; do
    if [ ! -e "$stage/../$sibling" ]; then ln -s "$baseline/../$sibling" "$stage/../$sibling"; fi
done
if [ ! -e "$stage/../../sugarat-launcher" ]; then
    ln -s "$baseline/../../sugarat-launcher" "$stage/../../sugarat-launcher"
fi
rsync -a --delete --exclude /.git/ --exclude /build/ --exclude /.runtime/ --exclude /sdkconfig --exclude /sdkconfig.old "$baseline/" "$stage/"
cp "$experiment/pocket_scene.c" "$experiment/pocket_scene.h" "$experiment/pocket_components.js" "$stage/main/"
cp "$experiment/quickjs-prompt.txt" "$stage/main/"
cp "$experiment/sdkconfig.pocketjs.defaults" "$stage/"
patch -s -d "$stage" -p1 < "$experiment/saycraft.patch"
patch -s -d "$stage" -p1 < "$experiment/studio.patch"
python3 "$experiment/stage.py" "$stage" "$port"
python3 "$experiment/bake_models.py" "$stage/main/models.h"
if [ "${SAYCRAFT_SCENE_REPLAY:-OFF}" = ON ]; then
    cp -R "$experiment/replay" "$stage/"
fi
cp "$experiment/model_shading.h" "$stage/main/"
printf "2.1.8\n" > "$stage/version.txt"

# Reuse the baseline's exact managed dependencies when present.
codec="$stage/managed_components/espressif__esp_audio_codec"
websocket="$stage/managed_components/espressif__esp_websocket_client"
if grep -Eq '^version: [" ]*2[.]2[.]1[" ]*$' "$codec/idf_component.yml" 2>/dev/null &&
   grep -Eq '^version: [" ]*1[.]8[.]0[" ]*$' "$websocket/idf_component.yml" 2>/dev/null; then
    ln -s "$codec" "$stage/components/esp_audio_codec"
    ln -s "$websocket" "$stage/components/esp_websocket_client"
    export IDF_COMPONENT_MANAGER=0
fi

cd "$stage"
idf.py -B "$output/idf" "-DSDKCONFIG=$output/idf/sdkconfig" \
    '-DSDKCONFIG_DEFAULTS=sdkconfig.size;sdkconfig.quickjs.defaults;sdkconfig.pocketjs.defaults' \
    -DSAYCRAFT_JS_FIRMWARE=ON "-DSAYCRAFT_QUICKJS_COMPONENT_DIR=$quickjs" \
    "-DSAYCRAFT_MINIMAX_REGION=$region" -DSAYCRAFT_PRIVATE_TEST_KEY=OFF \
    "-DSAYCRAFT_MINIMAX_KEY_DIR=${SAYCRAFT_MINIMAX_KEY_DIR:-$keys}" \
    "-DSAYCRAFT_SCENE_REPLAY=${SAYCRAFT_SCENE_REPLAY:-OFF}" \
    "-DSAYCRAFT_RENDER_STATS=${SAYCRAFT_RENDER_STATS:-OFF}" \
    "-DSAYCRAFT_VOICE_BENCH=${SAYCRAFT_VOICE_BENCH:-OFF}" -DSAYCRAFT_SERVICE_BENCH=OFF -DSAYCRAFT_ORB_BENCH=OFF \
    "-DSAYCRAFT_POCKET_RASTER_ARCHIVE=$archive" build
python3 "$port/verify.py" "$output/idf"
cp "$output/idf/$project.bin" "$output/saycraft-pocketjs.bin"
