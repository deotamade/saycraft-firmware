# SPDX-License-Identifier: Apache-2.0
"""Embed static tool guidance and app source into a generated C header."""
from pathlib import Path
import sys
import zlib

arguments = sys.argv[1:]
raw = arguments[0] == "--raw"
if raw:
    arguments = arguments[1:]
target = Path(arguments[0])
lines = []
for argument in arguments[1:]:
    name, path = argument.split("=", 1)
    source = Path(path).read_bytes()
    packed = source + b"\0" if raw else zlib.compress(source, level=9)
    lines.append(f"#define {name}_SIZE {len(source)}")
    lines.append(f"static const unsigned char {name}[] = {{")
    for offset in range(0, len(packed), 16):
        lines.append("    " + ", ".join(f"0x{b:02x}" for b in packed[offset:offset + 16]) + ",")
    lines.append("};")
target.write_text("\n".join(lines) + "\n")
