# SPDX-License-Identifier: Apache-2.0
"""Reject an IDF build that links the old renderer or omits the PocketJS backend."""
import json
from pathlib import Path
import re
import subprocess
import sys

build = Path(sys.argv[1])
project = json.loads((build / 'project_description.json').read_text())
if project['target'] != 'esp32s3':
    raise SystemExit('Only ESP32-S3 is supported')
components = project['build_components']
if 'pocket_display' not in components or any('lvgl' in name.lower() for name in components):
    raise SystemExit('Expected pocket_display without an LVGL component')
elf = build / project['app_elf']
symbols = subprocess.check_output(['xtensa-esp32s3-elf-nm', '--defined-only', elf], text=True)
if re.search(r'\s_?lv_\w+$', symbols, re.M):
    raise SystemExit('Unexpected LVGL symbols in firmware')
for name in ('pocket_input_press', 'pocket_rgb565_rect', 'pocket_rgb565_mask', 'pui_refr_now'):
    if not re.search(r'\s' + name + '$', symbols, re.M):
        raise SystemExit(f'Firmware lacks {name}')
print('Verified ESP32-S3 PocketJS display and input, no LVGL library or API symbols')
