# SPDX-License-Identifier: Apache-2.0
"""Stage the shared Sugarat board, Control Center and Wi-Fi UI into a private IDF project."""
from pathlib import Path
import re
import shutil


def replace(path, old, new):
    text = path.read_text()
    if old not in text:
        raise ValueError(f'{path}: missing {old}')
    path.write_text(text.replace(old, new))


def prepare(stage, badge, launcher):
    """Use the board callbacks on PocketJS, preserving the other firmware builds."""
    port = Path(__file__).parent
    components = stage / 'components'
    main = stage / 'main'
    assets = badge / 'lvgl/src'
    cmake = stage / 'CMakeLists.txt'
    replace(cmake, '"${badge}/lvgl"', '')
    roots = [main]
    for name in ['sdgoods_board', 'sdgoods_launcher', 'sugarat_wifi_ui']:
        source = launcher / 'components' if name == 'sugarat_wifi_ui' else badge
        root = components / name
        shutil.copytree(source / name, root)
        roots.append(root)
        replace(cmake, '"${' + ('launcher' if name == 'sugarat_wifi_ui' else 'badge') + '}/' + name + '"', '')
        replace(root / 'CMakeLists.txt', ' lvgl', ' pocket_display')
        (root / 'idf_component.yml').unlink(missing_ok=True)

    stage_display(components, assets, roots)


def stage_display(components, assets, roots):
    """Install the display port in a private project and migrate its board callers."""
    port = Path(__file__).parent
    # A connection change may replace the active screen during a gesture.
    # Keep every Control Center page on the same display-owned layer.
    control = components / 'sdgoods_launcher/src/sdgoods_cc.c'
    replace(control, "lv_obj_t *scr = lv_scr_act();", "lv_obj_t *scr = lv_layer_top();")

    # A network revision rebuilds only the safe area. The screen also owns the
    # pull-down gesture and any open system panels, which must survive scans.
    wifi = components / 'sugarat_wifi_ui/sugarat_wifi_ui.c'
    replace(wifi, "lv_obj_t *screen;", "lv_obj_t *screen, *content;")
    replace(wifi, "lv_obj_clean(u->screen);", "lv_obj_clean(u->content);")
    replace(wifi, "lv_obj_t *safe = lv_obj_create(u->screen);",
            "lv_obj_t *safe = lv_obj_create(u->content);")
    replace(wifi, "lv_obj_add_event_cb(u->screen, gesture, LV_EVENT_GESTURE, u);",
            """u->content = lv_obj_create(u->screen);
    lv_obj_remove_style_all(u->content);
    lv_obj_set_size(u->content, 360, 360);
    lv_obj_clear_flag(u->content, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(u->screen, gesture, LV_EVENT_GESTURE, u);""")

    display = components / 'pocket_display'
    display.mkdir()
    for path in port.glob('*.[ch]'):
        shutil.copy(path, display)
    shutil.copy(port / 'CMakeLists.txt', display)
    for size in (14, 20, 32):
        shutil.copy(assets / f'font/lv_font_montserrat_{size}.c', display / f'montserrat_{size}.c')
    roots.append(display)
    shutil.copy(assets / 'extra/libs/qrcode/qrcodegen.c', display)
    shutil.copy(assets / 'extra/libs/qrcode/qrcodegen.h', display)
    replace(display / 'qrcodegen.c', '#include "../../../misc/lv_assert.h"', '#include <assert.h>\n#define LV_ASSERT assert')
    for root in roots:
        for path in root.rglob('*'):
            if path.suffix not in ('.c', '.h', '.cpp'):
                continue
            text = re.sub(r'#include\s+[<"](?:[./]*lvgl.h|extra/others/snapshot/lv_snapshot.h)[>"]',
                          '#include "pocket_ui.h"', path.read_text())
            if root != display or path.name.startswith('montserrat_'):
                # Convert the archived board calls and generated bitmap descriptors.
                text = re.sub(r'\b_?lv_', 'pui_', text)
                text = re.sub(r'\bLV_', 'PUI_', text)
                text = text.replace('CONFIG_LV_', 'CONFIG_PUI_')
            path.write_text(text)
