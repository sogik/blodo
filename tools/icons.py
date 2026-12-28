#!/usr/bin/env python3
"""Draws the explorer's icon font: every icon is a halftone, one square of ink per dot.

The recipe is the one Blood's own site uses (site/Halftone.ts): a staggered grid, odd rows moved
half a step, and the light at each point sets the side of its square. A lit icon has two layers,
the ink and its shine, so the app can tint each one; an unlit icon has one.

    python3 tools/icons.py app/assets/iconos.ttf
"""
import math
import sys

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen

EM = 1000


def norm(v):
    size = math.sqrt(sum(c * c for c in v)) or 1.0
    return tuple(c / size for c in v)


LIGHT = norm((-0.55, -0.75, 0.75))
HALF = norm((LIGHT[0], LIGHT[1], LIGHT[2] + 1))


def dot(a, b):
    return max(0.0, sum(x * y for x, y in zip(a, b)))


def shade(n, ambient=0.20):
    """Light and shine of a surface that faces n."""
    return ambient + 0.88 * dot(n, LIGHT), dot(n, HALF) ** 26


# Every shape maps a point of the square [-1, 1]² to (light, shine), or to None outside itself.

def box(u, v, left, top, right, bottom, r):
    """Whether a point is in a box with round corners."""
    if not (left <= u <= right and top <= v <= bottom):
        return False
    x = max(left + r - u, u - right + r, 0)
    y = max(top + r - v, v - bottom + r, 0)
    return x * x + y * y <= r * r


def folder(u, v):
    """The back with its tab, and the front over it."""
    if box(u, v, -0.95, -0.24, 0.95, 0.78, 0.12):
        return shade(norm((u * 0.45, (v - 0.27) * 0.6, 1.0)))
    tab = box(u, v, -0.95, -0.74, -0.16 + max(0.0, v + 0.74), 0.0, 0.12)
    if v < -0.30 and (tab or box(u, v, -0.95, -0.50, 0.86, 0.0, 0.10)):
        return shade(norm((u * 0.45, 0.55, 1.0)))
    return None


def sphere(u, v, r=0.80):
    q = (u * u + v * v) / (r * r)
    return None if q > 1 else shade((u / r, v / r, math.sqrt(1 - q)))


def ring(u, v, big=0.60, small=0.27):
    d = math.hypot(u, v)
    q = (d - big) / small
    if abs(q) > 1:
        return None
    return shade((u / d * q, v / d * q, math.sqrt(1 - q * q)))


# Files are drawn dot by dot: a halftone of eleven dots cannot say "picture" or "disc" clearly.
# `#` is a whole dot and `:` a quarter of one, which is a single pixel at the size of a row.
DRAWN = {
    "page": """
        ..#####....
        ..#####:...
        ..#####::..
        ..########.
        ..#::::::#.
        ..########.
        ..#::::::#.
        ..########.
        ..#:::####.
        ..########.
        ..########.
    """,
    "picture": """
        ...........
        ###########
        #:::::::::#
        #:##::::::#
        #:##::#:::#
        #::::###::#
        #:#:#####:#
        ###########
        ###########
        ###########
        ...........
    """,
    "film": """
        ..#........
        ..###......
        ..#####....
        ..#######..
        ..########.
        ..#########
        ..########.
        ..#######..
        ..#####....
        ..###......
        ..#........
    """,
    "note": """
        ....#######
        ....#######
        ....#.....#
        ....#.....#
        ....#.....#
        ....#.....#
        ..###...###
        .####..####
        .####..####
        ..##....##.
        ...........
    """,
    "code": """
        ...........
        ...........
        ...#...#...
        ..##...##..
        .##.....##.
        ##.......##
        .##.....##.
        ..##...##..
        ...#...#...
        ...........
        ...........
    """,
    "box": """
        ...........
        ###########
        ###########
        ...........
        .#########.
        .###:::###.
        .#########.
        .#########.
        .#########.
        .#########.
        ...........
    """,
    "disc": """
        ...#####...
        .#######:#.
        .######::#.
        ######:::##
        ####...####
        ####...####
        ####...####
        ##:::######
        .#::######.
        .#:#######.
        ...#####...
    """,
    "pulse": """
        ...........
        ....#......
        ....##.....
        ...###.....
        ...#.#.....
        ####.#.####
        .....#.#...
        .....###...
        .....##....
        ......#....
        ...........
    """,
    # A page torn in two: a link that leads nowhere.
    "broken": """
        ..#####....
        ..#####:...
        ..#####::..
        ..###.####.
        ..#....##..
        ...........
        ...#.....#.
        ..###...##.
        ..####.###.
        ..########.
        ..########.
    """,
    "folder": """
        ...........
        .####......
        ######.....
        ##########.
        #:::::::::.
        ###########
        ###########
        ###########
        ###########
        .#########.
        ...........
    """,
}


def drawn(name):
    """Squares (x, y, side) in the em, y down, of one of the shapes above."""
    rows = DRAWN[name].split()
    step = EM / len(rows)
    out = []
    for j, row in enumerate(rows):
        for i, c in enumerate(row):
            if c == "#":
                out.append(((i + 0.5) * step, (j + 0.5) * step, step))
            elif c == ":":
                out.append(((i + 0.25) * step, (j + 0.25) * step, step / 2))
    return out


def halftone(shape, steps, gain=1.0, flat=None):
    """Squares (x, y, side) in the em, y down, for the ink and for its shine."""
    step = EM / steps
    ink, shine = [], []
    for j in range(steps):
        for i in range(-1, steps + 1):
            x = (i + 0.5 + (0.5 if j % 2 else 0.0)) * step
            y = (j + 0.5) * step
            hit = shape(2 * x / EM - 1, 2 * y / EM - 1)
            if hit is None:
                continue
            light, spec = hit
            light = min(1.0, light * gain) if flat is None else flat * (0.55 + 0.45 * min(1.0, light))
            if light >= 0.10:
                ink.append((x, y, step * min(1.0, light)))
            if spec > 0.26:
                shine.append((x, y, step * min(1.0, spec * 1.15)))
    return ink, shine


def vial(steps_x, steps_y, wave):
    """The edge of the blood in a vial: solid at the left, gone at the right."""
    step = EM / steps_y
    out = []
    for j in range(steps_y):
        for i in range(steps_x):
            x = (i + 0.5 + (0.5 if j % 2 else 0.0)) * step
            y = (j + 0.5) * step
            far = (i + 0.5) / steps_x + wave * math.sin(j * 1.9 + 0.7)
            light = 1.12 - far * 1.05
            if light >= 0.12:
                out.append((x, y, step * min(1.0, light)))
    return out


def glyph(squares):
    pen = TTGlyphPen(None)
    for x, y, side in squares:
        a, b = round(x - side / 2), round(x + side / 2)
        c, d = round(EM - y - side / 2), round(EM - y + side / 2)
        if b <= a or d <= c:
            continue
        pen.moveTo((a, c))
        pen.lineTo((a, d))
        pen.lineTo((b, d))
        pen.lineTo((b, c))
        pen.closePath()
    return pen.glyph()


SMALL = 11  # dots across a row icon: at 22 px each takes two whole pixels, so it stays sharp
LARGE = 44  # dots across the one an empty folder shows

def icons():
    """(code point, name, squares), in the order app/theme.blood names them."""
    ink, shine = halftone(ring, SMALL)
    yield 0xE002, "ring", ink
    yield 0xE003, "ring.shine", shine
    yield 0xE010, "sphere", halftone(sphere, SMALL, 0.92)[0]
    for at, name in enumerate(DRAWN):
        yield 0xE011 + at, name, drawn(name)
    yield 0xE022, "hero.unlit", halftone(folder, LARGE, flat=0.44)[0]
    yield 0xE023, "tide", vial(12, 5, 0.06)


def build(path):
    listed = list(icons())
    order = [".notdef"] + [name for _, name, _ in listed]
    fb = FontBuilder(EM, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap({cp: name for cp, name, _ in listed})
    glyphs = {".notdef": TTGlyphPen(None).glyph()}
    widths = {".notdef": (EM, 0)}
    for _, name, squares in listed:
        glyphs[name] = glyph(squares)
        wide = 2400 if name == "tide" else EM
        widths[name] = (wide, round(min((x - s / 2 for x, _, s in squares), default=0)))
    fb.setupGlyf(glyphs)
    fb.setupHorizontalMetrics(widths)
    fb.setupHorizontalHeader(ascent=EM, descent=0, lineGap=0)
    fb.setupNameTable({"familyName": "Explorer Icons", "styleName": "Regular"})
    fb.setupOS2(sTypoAscender=EM, sTypoDescender=0, sTypoLineGap=0, usWinAscent=EM, usWinDescent=0,
                sCapHeight=EM, sxHeight=EM)
    fb.setupPost()
    # The same input always gives the same file.
    fb.font["head"].created = fb.font["head"].modified = 0
    fb.font.recalcTimestamp = False
    fb.save(path)
    return listed


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "app/assets/iconos.ttf"
    for cp, name, squares in build(out):
        print(f"U+{cp:04X} {name:12} {len(squares):5} dots")
