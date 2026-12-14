# SPDX-License-Identifier: Apache-2.0
"""Build a private copy of the board services with PocketJS as the display backend."""
from pathlib import Path
import shutil
import sys

stage = Path(sys.argv[1])
port = Path(sys.argv[2])
main = stage / 'main'
badge = stage.parent / 'grok-talk/components'
launcher = stage.parents[1] / 'sugarat-launcher'
assets = badge / 'lvgl/src'


sys.dont_write_bytecode = True
sys.path.insert(0, str(port))
from stage_board import prepare, replace

shutil.copy(launcher / 'main/brand/ink_type.c', main)
shutil.copy(launcher / "main/brand/ink_type.h", main)
for path in (assets / 'extra/libs/sjpg').glob('tjpgd*.[ch]'):
    shutil.copy(path, main)
replace(main / 'tjpgd.h', '#include "../../../lv_conf_internal.h"', '#define PUI_USE_SJPG 1')
replace(main / 'lookup.c', 'src/extra/libs/sjpg/tjpgd.h', 'tjpgd.h')
build = main / 'CMakeLists.txt'
text = build.read_text()
sources = ['ink_type.c', 'tjpgd.c']
build.write_text(text[:text.index('target_sources(${COMPONENT_LIB} PRIVATE "${launcher_brand}')] +
                 'target_sources(${COMPONENT_LIB} PRIVATE ' + ' '.join(sources) + ')\n' +
                 'target_include_directories(${COMPONENT_LIB} PRIVATE "${launcher_brand}")\n' +
                 text[text.index('# Keep credentials'):])
prepare(stage, badge, launcher)
