#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Pack upstream StopWatch artwork into PocketJS texture formats."""

from pathlib import Path
import struct
import sys
import zlib

from PIL import Image

ART = Path(__file__).parent / "assets" / "stopwatch"
VIEWPORT = (0, 0, 466, 466)
BOARD_SIZE = (256, 256)


def pack_board(name):
    with Image.open(ART / name) as image:
        board = image.convert("RGB").crop(VIEWPORT).resize(BOARD_SIZE, Image.Resampling.LANCZOS)
    packed = bytearray()
    for red, green, blue in board.getdata():
        # The texture's PSP PSM_5650 places red in the low bits.
        value = (blue >> 3) << 11 | (green >> 2) << 5 | red >> 3
        packed.extend(struct.pack("<H", value))
    return packed


def pack_spinner_frame(name):
    with Image.open(ART / "spinner" / name) as image:
        pixels = image.convert("RGBA").resize((128, 128), Image.Resampling.NEAREST)
    colors = {}
    indices = bytearray()
    for pixel in pixels.getdata():
        indices.append(colors.setdefault(pixel, len(colors)))
    palette = b"".join(map(bytes, colors)).ljust(1024, b"\0")
    return palette + indices


out = Path(sys.argv[1])
assets = bytearray()
for board in ("maze-tray.png", "pinball-table.png", "tennis-court.png"):
    assets.extend(pack_board(board))
for sprite in ("tennis-net.png", "tennis-ball.png"):
    with Image.open(ART / sprite) as image:
        assets.extend(image.convert("RGBA").tobytes())
for frame in ("00", "02", "04", "06"):
    with Image.open(ART / f"tennis-near-{frame}.png") as image:
        assets.extend(image.convert("RGBA").resize((128, 64), Image.Resampling.LANCZOS).tobytes())
with Image.open(ART / "tennis-far-00.png") as image:
    assets.extend(image.convert("RGBA").tobytes())
for side in ("l", "r"):
    for frame in ("00", "05", "10"):
        with Image.open(ART / f"pinball-flip-{side}-{frame}.png") as image:
            assets.extend(image.convert("RGBA").tobytes())
with Image.open(ART / "tennis-ball.png") as image:
    # Remove the sprite's transparent margin so the visible ball fits its collider.
    pixels = image.convert("RGBA").crop((6, 6, 26, 26))
    assets.extend(pixels.resize((32, 32), Image.Resampling.LANCZOS).tobytes())
for name, crop, size in (
    ("wall_h_top", (8, 2, 56, 14), (64, 16)),
    ("wall_v_top", (2, 8, 14, 56), (16, 64)),
    ("post_top", (0, 0, 16, 16), (16, 16)),
    ("goal", (6, 6, 58, 58), (32, 32)),
    ("hole", None, (32, 32)),
):
    with Image.open(ART / f"maze-{name}.png") as image:
        sprite = image.convert("RGBA")
        if crop is not None:
            sprite = sprite.crop(crop)
        for red, green, blue, alpha in sprite.resize(size, Image.Resampling.LANCZOS).getdata():
            value = (alpha >> 4) << 12 | (blue >> 4) << 8 | (green >> 4) << 4 | red >> 4
            assets.extend(struct.pack("<H", value))
out.write_bytes(assets)
out.with_suffix(".zlib").write_bytes(zlib.compress(assets, level=9))

frames = [pack_spinner_frame(f"spin_{level}_{frame:02}.png")
          for level, count in enumerate((48, 40, 30, 15, 12, 12)) for frame in range(count)]
frames.append(pack_spinner_frame("hub.png"))
out.with_name("spinner.bin").write_bytes(b"".join(frames))
compressed = [zlib.compress(frame, level=9) for frame in frames]
offsets = [0]
for frame in compressed:
    offsets.append(offsets[-1] + len(frame))
out.with_name("spinner.zlib").write_bytes(struct.pack(f"<{len(offsets)}I", *offsets)
                                         + b"".join(compressed))
