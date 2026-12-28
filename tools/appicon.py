#!/usr/bin/env python3
"""Build Blodo's menu and window icons from the transparent Brisa artwork.

    python3 tools/appicon.py app/assets
"""
import struct
import sys
from pathlib import Path

from PIL import Image

SIZES = (16, 22, 24, 32, 48, 64, 128)


def icon(side):
    with Image.open(Path(__file__).resolve().parents[1] / "design" / "blodo-brisa.png") as source:
        return source.convert("RGBA").resize((side, side), Image.Resampling.LANCZOS)


def premultiplied(im):
    out = bytearray()
    for r, g, b, a in im.getdata():
        out += bytes((b * a // 255, g * a // 255, r * a // 255, a))
    return bytes(out)


if __name__ == "__main__":
    into = sys.argv[1] if len(sys.argv) > 1 else "app/assets"
    icon(256).save(f"{into}/icono.png", optimize=True)
    with open(f"{into}/icono.argb", "wb") as f:
        for side in SIZES:
            f.write(struct.pack("<I", side) + premultiplied(icon(side)))
