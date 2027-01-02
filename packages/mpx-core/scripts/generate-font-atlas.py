#!/usr/bin/env python3
"""
Generate packages/mpx-core/include/mpx_font_atlas.h from system Inter fonts.

Rasterizes Inter Display / Inter into compact 8-bit alpha (I8) tight-packed
bitmaps with proportional glyph metrics, clean baselines, and descenders.
Budget: 641 KiB, including glyph metrics. GameCube, Wii and Dreamcast only take
the CRT sizes, less than a sixth of it.

Usage:
  python3 packages/mpx-core/scripts/generate-font-atlas.py
"""

from __future__ import annotations

import math
import os
import sys
import unicodedata
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path
from typing import List, Tuple

from PIL import Image, ImageDraw, ImageFont

FONT_PATH = "/usr/share/fonts/inter/InterVariable.ttf"

# Pixel size, weight, interlaced, icons. Sizes are the tier2/3/4 font tokens
# (MPX_TIER*_FONT_PX_*). Only the first group receives CRT filtering, and only
# the sizes that label controls carry the icon set.
FACES = [
    (20, 600, True, True),
    (29, 600, True, False),
    (20, 500, False, True),
    (23, 500, False, False),
    (26, 600, False, False),
    (28, 500, False, True),
    (39, 600, False, False),
    (43, 700, False, False),
    (65, 700, False, False),
]

# Character set:
#   0..94 : ASCII 0x20..0x7E
#   95    : U+00B7 middle dot '·'
#   96    : U+2026 ellipsis '…'
#   97    : U+2022 bullet '•'
#   98    : U+25B6 geometric play triangle '▶' (synthesized cleanly at supersample)
#   99    : U+2318 Multiplex Command logo '⌘' (Lucide Command path, supersampled SDF)
#   100   : U+203A single right-pointing angle quote '›' (shelf header chevron)
SPECIAL_CODEPOINTS: List[int] = [0x00B7, 0x2026, 0x2022, 0x25B6, 0x2318, 0x203A]

# Our own icons, drawn on a 24x24 grid with 2-unit round strokes. Codepoints are
# U+E000 plus the index, and must match MPX_ICON_* in mpx_core.h.
ICONS = [
    "search", "home", "library", "tv", "person", "people", "check", "bookmark",
    "bookmark_on", "more", "pause", "subtitles", "settings", "cross", "circle",
    "square", "star", "delete", "space", "lock", "grid", "server", "leave",
    "invite", "check_on", "filter", "left", "right", "up", "down", "film", "screen",
    "info", "again", "text", "music", "next", "previous", "playing", "pin", "recent",
    "missing",
]
ICON_BASE = 0xE000

# Letters no other glyph can stand in for.
EXTRA_LETTERS = "\u0131ßÆæŒœÞþðÐĐđØøŁł\u2014ƠơƯư"

# Accented letters are drawn as their plain letter and then its accent, so a
# hundred of them cost a handful of small bitmaps and their metrics.
ACCENTED = (
    "ÀÁÂÃÄÅÇÈÉÊËÌÍÎÏÑÒÓÔÕÖÙÚÛÜÝàáâãäåçèéêëìíîïñòóôõöùúûüýÿ"
    "ĀāĂăĄąĆćČčĎďĒēĖėĘęĚěĞğĢģĪīĮįİĶķĹĺĻļĽľŃńŅņŇňŌōŐőŔŕŘřŚśŞşŠšŢţŤťŪūŮůŰűŲųŴŵŶŷŸŹźŻżŽž"
    # Vietnamese.
    "ĨĩŨũẢảẺẻỈỉỎỏỦủỶỷẼẽỸỹẠạẸẹỊịỌọỤụỴỵỲỳỚớỜờỞởỠỡỢợỨứỪừỬửỮữỰự"
    "ẤấẦầẨẩẪẫẮắẰằẲẳẴẵẾếỀềỂểỄễỐốỒồỔổỖỗ"
    # Welsh, and Chinese in Latin letters.
    "ẀẁẂẃẄẅǍǎǏǐǑǒǓǔǕǖǗǘǙǚǛǜ"
)
CLEAR = "\u0300\u0301\u0302\u0303\u0304\u0306\u0307\u0308\u0309\u030a\u030b\u030c"
ATTACHED = "\u0327\u0328"
HORN, DOT_BELOW = "\u031b", "\u0323"


def stacked() -> dict[int, tuple[str, str, str]]:
    """Vietnamese letters with an accent above and a dot below, as a plain letter
    and the two accented ones that have them."""
    out = {}
    for cp in range(0x1EA0, 0x1EFA):
        ch = chr(cp)
        if ch in ACCENTED:
            continue
        plain, *marks = unicodedata.normalize("NFD", ch)
        assert marks[0] == DOT_BELOW, ch
        first, second = (unicodedata.normalize("NFC", plain + m) for m in marks)
        out[cp] = (plain, first, second)
    return out


STACKED = stacked()
MARK_BASE = 0xE100
GLYPH_COUNT = 95 + len(SPECIAL_CODEPOINTS) + len(ICONS) + len(EXTRA_LETTERS) + len(ACCENTED)


def base_letter(ch: str) -> str:
    """The plain letter under an accent. An i gives up its dot for one."""
    base = unicodedata.normalize("NFKD", ch)[0]
    if HORN in unicodedata.normalize("NFD", ch):
        return unicodedata.normalize("NFC", base + HORN)
    return "\u0131" if base == "i" and ch not in "įị" else base


def marks_of(ch: str) -> str:
    """Its accents. A horn is part of the letter."""
    return unicodedata.normalize("NFKD", ch)[1:].replace(HORN, "")


def draw_icon(name: str, px: int) -> Image.Image:
    """One icon as a supersampled px x px alpha image."""
    ss = 8
    k = px * ss / 24.0
    img = Image.new("L", (px * ss, px * ss), 0)
    d = ImageDraw.Draw(img)
    half = max(1.0, 24.0 / px * (1.05 if px >= 24 else 0.95))

    def dot(x: float, y: float, r: float = half, fill: int = 255) -> None:
        d.ellipse([(x - r) * k, (y - r) * k, (x + r) * k, (y + r) * k], fill=fill)

    def line(*pts: float, fill: int = 255) -> None:
        xy = list(zip(pts[::2], pts[1::2]))
        for (x0, y0), (x1, y1) in zip(xy, xy[1:]):
            steps = max(2, int(math.hypot(x1 - x0, y1 - y0) * 6))
            for i in range(steps + 1):
                t = i / steps
                dot(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t, fill=fill)

    def ring(x: float, y: float, r: float) -> None:
        dot(x, y, r + half)
        dot(x, y, r - half, 0)

    def box(x0: float, y0: float, x1: float, y1: float, r: float = 2.5) -> None:
        o = half
        d.rounded_rectangle([(x0 - o) * k, (y0 - o) * k, (x1 + o) * k, (y1 + o) * k], (r + o) * k, fill=255)
        d.rounded_rectangle([(x0 + o) * k, (y0 + o) * k, (x1 - o) * k, (y1 - o) * k], max(0.0, r - o) * k, fill=0)

    def solid(x0: float, y0: float, x1: float, y1: float, r: float = 1.0) -> None:
        d.rounded_rectangle([x0 * k, y0 * k, x1 * k, y1 * k], r * k, fill=255)

    def person(cx: float) -> None:
        ring(cx, 8, 3.6)
        d.arc([(cx - 7) * k, 14 * k, (cx + 7) * k, 28 * k], 180, 360, fill=255, width=int(2 * half * k))

    if name == "search":
        ring(10.5, 10.5, 6.5)
        line(15.5, 15.5, 21, 21)
    elif name == "home":
        line(3, 11, 12, 3.5, 21, 11)
        line(5.5, 10, 5.5, 20.5, 18.5, 20.5, 18.5, 10)
    elif name == "library":
        line(4, 4, 4, 20)
        line(9.5, 4, 9.5, 20)
        line(15, 5, 20, 19.5)
    elif name == "tv":
        box(3, 7, 21, 19.5)
        line(8, 2.5, 12, 6, 16, 2.5)
    elif name == "person":
        person(12)
    elif name == "people":
        person(8.5)
        ring(17.5, 9, 2.6)
        d.arc([13 * k, 14.5 * k, 23 * k, 26 * k], 250, 360, fill=255, width=int(2 * half * k))
    elif name == "check":
        line(4.5, 12.5, 10, 18, 20, 6.5)
    elif name in ("bookmark", "bookmark_on"):
        if name == "bookmark_on":
            d.polygon([(6 * k, 3.5 * k), (18 * k, 3.5 * k), (18 * k, 20.5 * k), (12 * k, 16 * k), (6 * k, 20.5 * k)], fill=255)
        line(6, 3.5, 18, 3.5, 18, 20.5, 12, 16, 6, 20.5, 6, 3.5)
    elif name == "more":
        for x in (5, 12, 19):
            dot(x, 12, 2.0)
    elif name == "pause":
        solid(6, 4.5, 10, 19.5)
        solid(14, 4.5, 18, 19.5)
    elif name == "subtitles":
        box(2.5, 5, 21.5, 19)
        line(6.5, 11, 12, 11)
        line(16, 11, 17.5, 11)
        line(6.5, 15, 8.5, 15)
        line(12.5, 15, 17.5, 15)
    elif name == "settings":
        for y, x in ((6, 15), (12, 8), (18, 15)):
            line(3.5, y, 20.5, y)
            dot(x, y, 3.0)
    elif name == "cross":
        line(5, 5, 19, 19)
        line(19, 5, 5, 19)
    elif name == "circle":
        ring(12, 12, 7.5)
    elif name == "square":
        box(5, 5, 19, 19, 0.5)
    elif name == "delete":
        line(8, 5, 21, 5, 21, 19, 8, 19, 2.5, 12, 8, 5)
        line(11.5, 9.5, 16.5, 14.5)
        line(16.5, 9.5, 11.5, 14.5)
    elif name == "space":
        line(3.5, 11, 3.5, 16.5, 20.5, 16.5, 20.5, 11)
    elif name == "lock":
        solid(5, 10.5, 19, 20.5, 2)
        d.arc([8 * k, 3 * k, 16 * k, 15 * k], 180, 360, fill=255, width=int(2 * half * k))
    elif name == "grid":
        for x in (3.5, 14):
            for y in (3.5, 14):
                box(x, y, x + 6.5, y + 6.5, 1.5)
    elif name == "server":
        box(3, 4, 21, 10.5)
        box(3, 13.5, 21, 20)
    elif name == "leave":
        line(10, 4, 4.5, 4, 4.5, 20, 10, 20)
        line(10, 12, 20.5, 12)
        line(16.5, 7.5, 20.8, 12, 16.5, 16.5)
    elif name == "invite":
        person(9.5)
        line(19, 6, 19, 13)
        line(15.5, 9.5, 22.5, 9.5)
    elif name == "check_on":
        dot(12, 12, 10)
        line(7.5, 12.5, 10.8, 15.8, 16.8, 8.6, fill=0)
    elif name == "filter":
        line(3.5, 7, 20.5, 7)
        line(7, 12, 17, 12)
        line(10.5, 17, 13.5, 17)
    elif name == "left":
        line(14.5, 6, 8.5, 12, 14.5, 18)
    elif name == "right":
        line(9.5, 6, 15.5, 12, 9.5, 18)
    elif name == "up":
        line(6, 14.5, 12, 8.5, 18, 14.5)
    elif name == "down":
        line(6, 9.5, 12, 15.5, 18, 9.5)
    elif name == "film":
        box(3, 4.5, 21, 19.5)
        for x in (8, 16):
            line(x, 4.5, x, 19.5)
        for x in (3, 16):
            line(x, 12, x + 5, 12)
    elif name == "screen":
        box(2.5, 4, 21.5, 16.5)
        line(8, 20.5, 16, 20.5)
    elif name == "info":
        ring(12, 12, 8.5)
        dot(12, 8, half * 1.25)
        line(12, 11.8, 12, 16.2)
    elif name == "again":
        turn = [math.radians(a) for a in range(-140, 171, 10)]
        line(*(v for a in turn for v in (12 + 8 * math.cos(a), 12.5 + 8 * math.sin(a))))
        line(5, 3, 5, 8, 10, 8)
    elif name == "text":
        line(4, 6, 20, 6)
        line(4, 12, 20, 12)
        line(4, 18, 13, 18)
    elif name == "music":
        line(9.5, 17.5, 9.5, 5.5, 20, 3.5, 20, 15.5)
        for x, y in ((6.8, 17.8), (17.3, 15.8)):
            d.ellipse([(x - 3.6) * k, (y - 2.9) * k, (x + 3.6) * k, (y + 2.9) * k], fill=255)
    elif name in ("next", "previous"):
        across = (lambda x: x) if name == "next" else (lambda x: 24 - x)
        d.polygon([(across(5) * k, 4.5 * k), (across(5) * k, 19.5 * k), (across(16.5) * k, 12 * k)], fill=255)
        line(across(18.5), 5.5, across(18.5), 18.5)
    elif name == "playing":
        for x, top in ((4.5, 12), (9.5, 5), (14.5, 9), (19.5, 14)):
            line(x, top, x, 19)
    elif name == "star":
        d.polygon(
            [
                ((12 + r * math.sin(math.radians(36 * i))) * k, (12.8 - r * math.cos(math.radians(36 * i))) * k)
                for i, r in enumerate((10.5, 4.6) * 5)
            ],
            fill=255,
        )
    elif name == "pin":
        solid(8, 3, 16, 5.5, 0.5)
        d.polygon([(9.5 * k, 5 * k), (14.5 * k, 5 * k), (15 * k, 10.5 * k), (18 * k, 14.5 * k), (6 * k, 14.5 * k), (9 * k, 10.5 * k)], fill=255)
        line(12, 14.5, 12, 20.5)
    elif name == "recent":
        ring(12, 12, 8.5)
        line(12, 7.5, 12, 12, 15, 14)
    elif name == "missing":
        box(7, 5, 17, 19, 1)
    else:
        raise ValueError(name)
    return img.resize((px, px), Image.Resampling.BOX)


def rasterize_icon(
    name: str, px_size: int, cap_height: int, deflicker: bool
) -> Tuple[int, int, int, int, int, bytes]:
    """Icons fill the em square and center on the capitals beside them."""
    img = draw_icon(name, px_size)
    if name == "missing":
        # A letter of a text, so it is as wide as one.
        img = img.crop(img.getbbox())
        w, h = img.size
        data = img.tobytes()
        if deflicker:
            rows = deflicker_480i_column([list(data[y * w : (y + 1) * w]) for y in range(h)])
            h, data = len(rows), bytes(v for row in rows for v in row)
        return (w, h, 1, -(cap_height + h) // 2, w + 3, data)
    rows = [[img.getpixel((x, y)) for x in range(px_size)] for y in range(px_size)]
    if deflicker:
        rows = deflicker_480i_column(rows, max_peak_delta=16)
    top = -(cap_height + len(rows)) // 2
    data = bytes(v for row in rows for v in row)
    return (px_size, len(rows), 0, top, px_size + max(2, px_size // 8), data)


def deflicker_480i_column(
    bitmap: List[List[int]],
    max_peak_delta: int = 16,
    lift_dot: bool = False,
    on_baseline: bool = False,
) -> List[List[int]]:
    """
    Guarantee zero 1-scanline isolated vertical peaks or valleys exceeding
    max_peak_delta for CRT 480i interlace safety, while preserving clean Inter
    letterforms and open dots on i/j. With on_baseline, the last input row sits
    on the baseline and shares its contrast upward only, so no ink drops below.
    """
    h = len(bitmap)
    if h == 0:
        return bitmap
    w = len(bitmap[0])
    # Pad top/bottom by 2 rows so strokes/dots can expand outward without clipping
    out = [[0] * w for _ in range(2)] + [row[:] for row in bitmap] + [[0] * w for _ in range(2)]
    ph = len(out)
    baseline_row = h + 1 if on_baseline else ph

    # Pass 0 (dotted glyphs only): expand narrow 1px gap under the dot of i/j by
    # shifting the entire dot upward 1px uniformly rather than filling the gap.
    if lift_dot:
        gap_y = -1
        for y in range(3, ph - 3):
            row_max = max(out[y])
            above_max = max(out[y - 1])
            below_max = max(out[y + 1])
            if row_max < 60 and above_max > 100 and below_max > 100:
                gap_y = y
                break
        if gap_y >= 3:
            for k in range(1, gap_y):
                out[k - 1] = out[k][:]
            out[gap_y - 1] = [0] * w

    # Convergent vertical peak & valley relaxation (strictly <= max_peak_delta)
    for _ in range(96):
        changed = False
        for x in range(w):
            for y in range(1, ph - 1):
                c = out[y][x]
                u = out[y - 1][x]
                d = out[y + 1][x]

                # Share excess contrast with the closer neighbour. Raising
                # both strokes and valleys fills small counters (e, s, a).
                peak = c - max(u, d) > max_peak_delta
                valley = min(u, d) - c > max_peak_delta
                if not (peak or valley):
                    continue
                above = (
                    y >= baseline_row
                    or abs(c - u) < abs(c - d)
                    or (u == d and y < ph // 2)
                )
                other = y - 1 if above else y + 1
                diff = c - out[other][x]
                shift = (abs(diff) - max_peak_delta + 1) // 2
                if valley:
                    shift = -shift
                out[y][x] -= shift
                out[other][x] += shift
                changed = True
        if not changed:
            break

    # Verify strict 480i convergence (zero isolated 1px peaks/valleys > max_peak_delta)
    for x in range(w):
        for y in range(1, ph - 1):
            c = out[y][x]
            u = out[y - 1][x]
            d = out[y + 1][x]
            assert not (c - u > max_peak_delta and c - d > max_peak_delta), (x, y, u, c, d)
            assert not (u - c > max_peak_delta and d - c > max_peak_delta), (x, y, u, c, d)

    return out


def rasterize_play_triangle(
    px_size: int, cap_height: int, deflicker: bool
) -> Tuple[int, int, int, int, int, bytes]:
    """Synthesize a razor-sharp supersampled Apple TV play triangle glyph."""
    ss = 8
    tri_h = max(6, int(round(px_size * 0.62)))
    # CRT: an even height gives the tip two scanlines, so it never flickers.
    # HD: sharing the cap height's parity centers the triangle exactly.
    if (tri_h - (0 if deflicker else cap_height)) & 1:
        tri_h += 1
    tri_w = max(5, int(round(tri_h * 0.85)))
    pad = 1
    cw = tri_w + pad * 2
    ch = tri_h + pad * 2

    img = Image.new("L", (cw * ss, ch * ss), 0)
    draw = ImageDraw.Draw(img)
    x0 = pad * ss  # On the pixel grid, for a hard vertical edge.
    y0 = pad * ss + ss * 0.2
    y1 = (pad + tri_h) * ss - ss * 0.2
    x1 = (pad + tri_w) * ss - ss * 0.3
    ym = (y0 + y1) * 0.5
    draw.polygon([(x0, y0), (x1, ym), (x0, y1)], fill=255)
    # Box coverage has no ringing. Mirror it, as polygon fill rounds unevenly.
    small = img.resize((cw, ch), Image.Resampling.BOX)
    rows = [
        [small.getpixel((x, min(y, ch - 1 - y))) for x in range(cw)]
        for y in range(ch)
    ]
    if deflicker:
        rows = deflicker_480i_column(rows, max_peak_delta=20)
        ch = len(rows)  # The filter pads the bitmap vertically.

    # Trim empty borders
    min_x, min_y = cw, ch
    max_x, max_y = -1, -1
    for y in range(ch):
        for x in range(cw):
            if rows[y][x] > 4:
                min_x = min(min_x, x)
                min_y = min(min_y, y)
                max_x = max(max_x, x)
                max_y = max(max_y, y)
    if max_x < min_x:
        return (0, 0, 0, 0, tri_w + 2, b"")

    w = max_x - min_x + 1
    h = max_y - min_y + 1
    data = bytearray()
    for y in range(min_y, max_y + 1):
        for x in range(min_x, max_x + 1):
            data.append(rows[y][x])

    # Place vertically centered on cap height
    bearing_x = 0
    bearing_y = -((cap_height + h) // 2)
    advance = w + max(2, px_size // 6)
    return (w, h, bearing_x, bearing_y, advance, bytes(data))


def dist_to_multiplex_logo_path(x: float, y: float) -> float:
    """
    Exact Euclidean distance to Lucide's Command looped-square SVG path
    in its native 24x24 viewBox:
      M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3
    Exploits exact 4-fold symmetry around (12, 12).
    """
    ax = abs(x - 12.0)
    ay = abs(y - 12.0)
    d_vert = math.hypot(ax - 3.0, max(0.0, ay - 6.0))
    d_horiz = math.hypot(max(0.0, ax - 6.0), ay - 3.0)
    d = d_vert if d_vert < d_horiz else d_horiz
    if ax >= 6.0 or ay >= 6.0:
        d_arc = abs(math.hypot(ax - 6.0, ay - 6.0) - 3.0)
        if d_arc < d:
            d = d_arc
    return d


def rasterize_multiplex_logo(
    px_size: int, cap_height: int, deflicker: bool
) -> Tuple[int, int, int, int, int, bytes]:
    """
    Supersample-rasterize the exact Lucide Command '⌘' Multiplex logo glyph
    with smooth rounded arcs and crisp 2px-equivalent stroke in 24x24 space.
    """
    # Map inked extent [2, 22] (20 viewBox units) to crisp optical logo size
    ink_px = max(12, int(round(px_size * 0.88)))
    if deflicker and (ink_px & 1) == 1:
        ink_px += 1
    pad = 1
    cw = ink_px + pad * 2
    ch = ink_px + pad * 2

    # Slightly reinforce stroke only on tiny 480i sizes (<22px) so horizontal bars
    # stay >= 2px solid without closing the 4 corner loop holes.
    stroke_half_vb = 1.08 if (deflicker and px_size <= 20) else 1.0
    # ViewBox coordinate range mapped across ink_px pixels: [2.0 - margin, 22.0 + margin]
    vb_span = 20.0 + (stroke_half_vb - 1.0) * 2.0
    vb_origin = 12.0 - vb_span * 0.5
    vb_per_px = vb_span / float(ink_px)

    ss = 8
    inv_ss2 = 1.0 / float(ss * ss)
    rows: List[List[int]] = [[0] * cw for _ in range(ch)]
    for py in range(ch):
        for px in range(cw):
            hits = 0
            for sy in range(ss):
                vy = vb_origin + ((py - pad) + (sy + 0.5) / ss) * vb_per_px
                for sx in range(ss):
                    vx = vb_origin + ((px - pad) + (sx + 0.5) / ss) * vb_per_px
                    if dist_to_multiplex_logo_path(vx, vy) <= stroke_half_vb:
                        hits += 1
            rows[py][px] = int(round(hits * inv_ss2 * 255.0))

    if deflicker:
        rows = deflicker_480i_column(rows, max_peak_delta=16)

    rh = len(rows)
    rw = len(rows[0]) if rh > 0 else 0
    min_x, min_y = rw, rh
    max_x, max_y = -1, -1
    for y in range(rh):
        for x in range(rw):
            if rows[y][x] > 3:
                min_x = min(min_x, x)
                min_y = min(min_y, y)
                max_x = max(max_x, x)
                max_y = max(max_y, y)
    if max_x < min_x:
        return (0, 0, 0, 0, ink_px + 2, b"")

    w = max_x - min_x + 1
    h = max_y - min_y + 1
    data = bytearray()
    for y in range(min_y, max_y + 1):
        for x in range(min_x, max_x + 1):
            data.append(rows[y][x])

    # Optically center vertically against the face cap height
    bearing_x = 0
    bearing_y = -int(round((cap_height + h) * 0.5))
    advance = w + max(2, px_size // 6)
    return (w, h, bearing_x, bearing_y, advance, bytes(data))


def rasterize_glyph_480i_tittle(
    font: ImageFont.FreeTypeFont, codepoint: int, px_size: int, ascent: int
) -> Tuple[int, int, int, int, int, bytes]:
    """
    Small 480i faces: Inter's tittle sits 1 scanline above the stem, and the
    interlace relaxation fills that 1-row valley, fusing 'i' into 'l'. Rebuild
    i/j from the dotless forms (U+0131 / U+0237) plus a synthesized 2-scanline
    dot that copies the stem's horizontal profile, separated by a hard 2-row
    gap. Two-row features are never single-scanline peaks or valleys, so the
    deflicker pass keeps the gap open.
    """
    dotless = "\u0131" if codepoint == ord("i") else "\u0237"
    advance = int(round(font.getlength(chr(codepoint))))
    margin = max(8, px_size // 2)
    cw = px_size * 3 + margin * 2
    ch_px = px_size * 3 + margin * 2
    base_x = margin + px_size // 2
    base_y = margin + ascent + px_size // 2

    img = Image.new("L", (cw, ch_px), 0)
    ImageDraw.Draw(img).text((base_x, base_y), dotless, fill=255, font=font, anchor="ls")
    bbox = img.getbbox()
    assert bbox is not None, f"dotless glyph for U+{codepoint:04X} has no ink"
    x0, y0, x1, y1 = bbox
    rows = [[img.getpixel((x, y)) for x in range(x0, x1)] for y in range(y0, y1)]

    # First fully inked stem row (skip the antialiased x-height edge) gives the
    # horizontal profile the dot reuses, so dot and stem share one width.
    profile = next(r for r in rows if max(r) >= 240)
    dot_h = 2
    gap_h = 2
    dot = [profile[:] for _ in range(dot_h)]
    gap = [[0] * len(profile) for _ in range(gap_h)]
    rows = deflicker_480i_column(dot + gap + rows)[2:-2]
    top = y0 - dot_h - gap_h

    w = len(profile)
    h = len(rows)
    data = bytearray()
    for r in rows:
        data.extend(r)
    bearing_x = max(0, x0 - base_x)
    bearing_y = top - base_y
    advance = max(advance, bearing_x + w)
    return (w, h, bearing_x, bearing_y, max(1, advance), bytes(data))


def rasterize_accent(
    font: ImageFont.FreeTypeFont,
    ch: str,
    px_size: int,
    base: Tuple[int, int, int, int, int, bytes],
    deflicker: bool,
    drawn: dict,
) -> Tuple[int, int, int, int, int, bytes]:
    """
    What an accented letter has over its plain one, placed back over that letter
    from the pen after it. Takes no room of its own. An accent that stands clear
    is drawn once per case and centered on every letter that takes it.
    """
    size = px_size * 4
    origin = (px_size, px_size * 2)
    layers = []
    for text in (ch, base_letter(ch)):
        img = Image.new("L", (size, size), 0)
        ImageDraw.Draw(img).text(origin, text, fill=255, font=font, anchor="ls")
        layers.append(img.tobytes())
    # The coverage that, drawn over the plain letter, gives the whole one.
    cover = [
        min(255, (c - b) * 255 // (255 - b)) if c > b + 12 else 0 for c, b in zip(*layers)
    ]
    rows = [cover[y * size : (y + 1) * size] for y in range(size)]
    marks = marks_of(ch)
    clear = ch not in "ďťľĽ" and marks[0] in CLEAR
    if marks == DOT_BELOW:
        rows[: origin[1]] = [[0] * size] * origin[1]
    if clear:
        # Below that, only the letter's own edges differ.
        letter_top = next(y for y in range(size) if max(layers[1][y * size : (y + 1) * size]) > 24)
        rows[letter_top:] = [[0] * size] * (size - letter_top)
    ys = [y for y in range(size) if max(rows[y]) > 24]
    xs = [x for x, column in enumerate(zip(*(rows[y] for y in ys))) if max(column) > 24]
    x0, x1, y0, y1 = xs[0], xs[-1] + 1, ys[0], ys[-1] + 1
    ink = [row[x0:x1] for row in rows[y0:y1]]
    left, top = x0 - origin[0], y0 - origin[1]
    advance = base[4]
    if deflicker and marks[0] in ATTACHED and ch != "ģ":
        # Filtered as one with its letter: what that has over the plain one.
        w, h, bx, by, _, data = rasterize_glyph(font, ord(ch), px_size, px_size, 0, True, False)
        pw, ph, px, py, _, letter = base

        def plain_at(x: int, y: int) -> int:
            x, y = x + bx - px, y + by - py
            return letter[y * pw + x] if 0 <= x < pw and 0 <= y < ph else 0

        ink = bytes(
            (t - b) * 255 // (255 - b) if (t := data[y * w + x]) > (b := plain_at(x, y)) else 0
            for y in range(h)
            for x in range(w)
        )
        # Only the tail: above the baseline the letter is already there.
        skip = max(0, -2 - by)
        rows = [list(ink[y * w : (y + 1) * w]) for y in range(skip, h)]
        rows, top = settle(base, rows, bx, by + skip)
        return (w, len(rows), bx - advance, top, 0, bytes(v for row in rows for v in row))
    if clear or marks == DOT_BELOW:
        first = drawn.setdefault((marks, ch.isupper()), ink)
        left += (len(ink[0]) - len(first[0])) // 2
        ink = first
    if deflicker:
        ink = deflicker_480i_column(ink, max_peak_delta=16)
        top -= 2
        while not any(ink[0]):
            ink, top = ink[1:], top + 1
        while not any(ink[-1]):
            ink = ink[:-1]
        # One dark line between the letter and its accent would flicker, so the
        # accent moves off until there are two.
        away = -1 if top + len(ink) / 2 < -px_size * 0.35 else 1
        for _ in range(4):
            if not flickers(base, ink, left, top):
                break
            top += away
        if flickers(base, ink, left, top):
            ink, top = settle(base, ink, left, top)
    data = bytes(v for row in ink for v in row)
    return (len(ink[0]), len(ink), left - advance, top, 0, data)


def settle(
    base: Tuple[int, int, int, int, int, bytes], ink: List[List[int]], left: int, top: int
) -> Tuple[List[List[int]], int]:
    """
    Evens out the accent, never the letter, until no scanline of the two stands
    alone. Returns the ink with a row more on each side, and its new top.
    """
    limit = 20
    w, h, bx, by, _, data = base
    ink = [[0] * len(ink[0]), *(row[:] for row in ink), [0] * len(ink[0])]
    top -= 1

    def letter(x: int, y: int) -> int:
        x, y = x + left - bx, y + top - by
        return data[y * w + x] if 0 <= x < w and 0 <= y < h else 0

    def seen(x: int, y: int) -> int:
        a = ink[y][x] if 0 <= y < len(ink) else 0
        return a + letter(x, y) * (255 - a) // 255

    def set_seen(x: int, y: int, want: int) -> None:
        if 0 <= y < len(ink):
            b = letter(x, y)
            ink[y][x] = max(0, min(255, (want - b) * 255 // max(1, 255 - b)))

    for _ in range(60):
        changed = False
        for x in range(len(ink[0])):
            for y in range(-1, len(ink) + 1):
                u, c, d = seen(x, y - 1), seen(x, y), seen(x, y + 1)
                if min(u, d) - c > limit:
                    set_seen(x, y, min(u, d) - limit)
                elif c - max(u, d) > limit:
                    set_seen(x, y, max(u, d) + limit)
                    if seen(x, y) - max(u, d) > limit:
                        set_seen(x, y - 1 if u >= d else y + 1, seen(x, y) - limit)
                else:
                    continue
                changed = True
        if not changed:
            break
    return ink, top


def flickers(
    base: Tuple[int, int, int, int, int, bytes], ink: List[List[int]], left: int, top: int
) -> bool:
    """Whether any scanline of a letter and its accent stands alone."""
    w, h, bx, by, _, data = base
    y0, y1 = min(by, top) - 1, max(by + h, top + len(ink)) + 1

    def at(x: int, y: int) -> int:
        b = data[(y - by) * w + x - bx] if bx <= x < bx + w and by <= y < by + h else 0
        a = ink[y - top][x - left] if left <= x < left + len(ink[0]) and top <= y < top + len(ink) else 0
        return a + b * (255 - a) // 255

    for x in range(left, left + len(ink[0])):
        column = [at(x, y) for y in range(y0, y1)]
        for u, c, d in zip(column, column[1:], column[2:]):
            if (c - u > 22 and c - d > 22) or (u - c > 22 and d - c > 22):
                return True
    return False


def rasterize_glyph(
    font: ImageFont.FreeTypeFont,
    codepoint: int,
    px_size: int,
    ascent: int,
    cap_height: int,
    deflicker: bool,
    icons: bool,
) -> Tuple[int, int, int, int, int, bytes]:
    if codepoint >= ICON_BASE:
        if not icons and ICONS[codepoint - ICON_BASE] != "missing":
            return (0, 0, 0, 0, 0, b"")
        return rasterize_icon(ICONS[codepoint - ICON_BASE], px_size, cap_height, deflicker)
    if codepoint == 0x25B6:
        return rasterize_play_triangle(px_size, cap_height, deflicker)
    if codepoint == 0x2318:
        return rasterize_multiplex_logo(px_size, cap_height, deflicker)

    if deflicker and px_size <= 16 and codepoint in (ord("i"), ord("j")):
        return rasterize_glyph_480i_tittle(font, codepoint, px_size, ascent)

    ch = chr(codepoint)
    advance = int(round(font.getlength(ch)))
    if codepoint == 0x20:
        return (0, 0, 0, 0, max(2, advance), b"")

    # Render onto a generous canvas anchored at baseline (anchor='ls')
    margin = max(8, px_size // 2)
    cw = px_size * 3 + margin * 2
    ch_px = px_size * 3 + margin * 2
    base_x = margin + px_size // 2
    base_y = margin + ascent + px_size // 2

    img = Image.new("L", (cw, ch_px), 0)
    draw = ImageDraw.Draw(img)
    draw.text((base_x, base_y), ch, fill=255, font=font, anchor="ls")

    bbox = img.getbbox()
    if bbox is None:
        return (0, 0, 0, 0, max(1, advance), b"")

    # Include a 1px margin so expansion doesn't clip. Glyphs standing on the
    # baseline end exactly there, which the deflicker pass must not cross.
    on_baseline = deflicker and bbox[3] == base_y
    x0 = max(0, bbox[0] - 1)
    y0 = max(0, bbox[1] - 1)
    x1 = min(cw, bbox[2] + 1)
    y1 = bbox[3] if on_baseline else min(ch_px, bbox[3] + 1)

    rows = [[img.getpixel((x, y)) for x in range(x0, x1)] for y in range(y0, y1)]
    y_pad = 0
    if deflicker:
        # At an 8px x-height, three horizontal strokes leave two single-row
        # counters. Give the one that identifies the letter (the bowl of a, the
        # upper counter of e and s) a second scanline, growing 1px above the
        # x-height so the baseline stays level.
        if ch in "aes" and bbox[3] - bbox[1] == 8:
            counter = 6 if ch == "a" else 3
            rows.insert(counter + 1, rows[counter][:])
            y0 -= 1
        lift_dot = codepoint in (ord("i"), ord("j"))
        rows = deflicker_480i_column(
            rows, max_peak_delta=16, lift_dot=lift_dot, on_baseline=on_baseline
        )
        y_pad = 2

    # Re-trim fully zero rows/cols
    rh = len(rows)
    rw = len(rows[0]) if rh > 0 else 0
    min_x, min_y = rw, rh
    max_x, max_y = -1, -1
    for y in range(rh):
        for x in range(rw):
            if rows[y][x] > 2:
                min_x = min(min_x, x)
                min_y = min(min_y, y)
                max_x = max(max_x, x)
                max_y = max(max_y, y)
    if max_x < min_x:
        return (0, 0, 0, 0, max(1, advance), b"")

    w = max_x - min_x + 1
    h = max_y - min_y + 1
    bearing_x = (x0 + min_x) - base_x
    bearing_y = (y0 - y_pad + min_y) - base_y  # negative = above baseline
    data = bytearray()
    for y in range(min_y, max_y + 1):
        for x in range(min_x, max_x + 1):
            data.append(rows[y][x])

    if deflicker:
        # Overlapping independently filtered columns can reintroduce
        # isolated peaks, e.g. the negative left bearing of t after f.
        bearing_x = max(0, bearing_x)
        advance = max(advance, bearing_x + w)
    return (w, h, bearing_x, bearing_y, max(1, advance), bytes(data))


def codepoints() -> List[int]:
    return (
        list(range(32, 127))
        + SPECIAL_CODEPOINTS
        + [ICON_BASE + i for i in range(len(ICONS))]
        + [ord(ch) for ch in EXTRA_LETTERS]
    )


def rasterize_face(face: Tuple[int, int, bool, bool]) -> Tuple[dict, list]:
    px_size, weight, deflicker, icons = face
    font = ImageFont.truetype(FONT_PATH, px_size)
    # InterVariable axes in file order: opsz (14..32), wght (100..900).
    font.set_variation_by_axes([min(px_size, 32), weight])
    ascent, descent = font.getmetrics()
    # Measure cap height on 'H' for optical vertical centering
    h_bbox = font.getbbox("H", anchor="ls")
    cap_height = max(1, -h_bbox[1]) if h_bbox else max(1, int(px_size * 0.72))
    plain = {
        chr(cp): rasterize_glyph(font, cp, px_size, ascent, cap_height, deflicker, icons)
        for cp in codepoints()
    }
    drawn: dict = {}
    accents = [
        rasterize_accent(font, ch, px_size, plain[base_letter(ch)], deflicker, drawn)
        for ch in ACCENTED
    ]
    if deflicker:
        for ch, (w, h, bx, by, _, data) in zip(ACCENTED, accents):
            base = plain[base_letter(ch)]
            ink = [list(data[y * w : (y + 1) * w]) for y in range(h)]
            if flickers(base, ink, bx + base[4], by):
                print(f"  WARNING: {ch} at {px_size}px keeps a lone scanline")
        for cp, (letter, first, second) in STACKED.items():
            base = plain[letter]
            for ch in (first, second):
                w, h, bx, by, _, data = accents[ACCENTED.index(ch)]
                ink = [list(data[y * w : (y + 1) * w]) for y in range(h)]
                if flickers(base, ink, bx + base[4], by):
                    print(f"  WARNING: {ch} in {chr(cp)} at {px_size}px keeps a lone scanline")
    metrics = {
        "ascent": ascent,
        "descent": descent,
        "cap_height": cap_height,
        "line_height": ascent + descent,
    }
    return metrics, [*plain.values(), *accents]


def main() -> int:
    repo_root = Path(__file__).resolve().parents[3]
    out_path = repo_root / "packages" / "mpx-core" / "include" / "mpx_font_atlas.h"

    if not os.path.exists(FONT_PATH):
        print(f"ERROR: font not found at {FONT_PATH}", file=sys.stderr)
        return 1

    assert len(codepoints()) + len(ACCENTED) == GLYPH_COUNT
    assert len(set(ACCENTED)) == len(ACCENTED)

    assert {crt for _, _, crt, _ in FACES} == {False, True}
    assert len({(px, crt) for px, _, crt, _ in FACES}) == len(FACES)
    alpha_blob = bytearray()
    face_records = []

    with ProcessPoolExecutor(max_workers=4) as pool:
        faces = list(pool.map(rasterize_face, FACES))
    for (px_size, weight, deflicker, _), (metrics, rasters) in zip(FACES, faces):
        name = f"inter_{px_size}_{weight}_{'sd' if deflicker else 'hd'}"
        face_start = len(alpha_blob)
        glyphs = []
        shared: dict = {}
        for w, h, bx, by, adv, pixels in rasters:
            # Accented letters share their accents. The rest keep their own.
            key = (w, h, pixels) if len(glyphs) >= len(codepoints()) else len(glyphs)
            if key not in shared:
                shared[key] = len(alpha_blob)
                alpha_blob.extend(pixels)
            glyphs.append((shared[key], w, h, bx, by, adv))
        face_bytes = len(alpha_blob) - face_start
        face_records.append(
            {**metrics, "name": name, "px_size": px_size, "deflicker": deflicker, "glyphs": glyphs, "end": len(alpha_blob)}
        )
        print(f"  Rasterized {name:14s}: {face_bytes:6d} B ({face_bytes / 1024.0:5.1f} KiB)")

    # Include padded glyph structs and face pointers on a 64-bit host.
    footprint = len(alpha_blob) + len(FACES) * (GLYPH_COUNT * 12 + 16)
    assert footprint <= 641 * 1024, f"Atlas exceeds 641 KiB: {footprint} bytes"
    total_kb = len(alpha_blob) / 1024.0
    print(f"  Atlas with metrics: {footprint} bytes ({footprint / 1024:.1f} KiB)")
    print(f"  TOTAL alpha atlas: {len(alpha_blob)} bytes ({total_kb:.1f} KiB)")

    lines: List[str] = []
    lines.append("/* GENERATED by packages/mpx-core/scripts/generate-font-atlas.py. DO NOT EDIT. */")
    lines.append("/*")
    lines.append(" * Multiplex Inter Display / Inter 8-bit Alpha (I8) Font Atlas")
    lines.append(" * Pure C11, zero-malloc, static const .rodata for console GPUs (GX/GS/NV2A/DX12).")
    lines.append(" * Define MPX_FONT_ATLAS_IMPLEMENTATION in exactly one translation unit (mpx_drawlist.c).")
    lines.append(" */")
    lines.append("#ifndef MPX_FONT_ATLAS_H")
    lines.append("#define MPX_FONT_ATLAS_H")
    lines.append("")
    lines.append('#include "mpx_cjk.h"')
    lines.append("")
    lines.append("#include <stddef.h>")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("#ifdef __cplusplus")
    lines.append('extern "C" {')
    lines.append("#endif")
    lines.append("")
    crt = [fr for fr in face_records if fr["deflicker"]]
    assert face_records[: len(crt)] == crt
    crt_bytes = crt[-1]["end"]
    lines.append("/* These only ever drive a CRT, and leave out the sizes for other screens. */")
    lines.append("#if defined(__DREAMCAST__) || defined(__GAMECUBE__) || defined(__WII__)")
    lines.append("#define MPX_FONT_CRT_ONLY 1")
    lines.append("#endif")
    lines.append("")
    lines.append("enum {")
    lines.append("#ifdef MPX_FONT_CRT_ONLY")
    lines.append(f"  MPX_FONT_FACE_COUNT = {len(crt)},")
    lines.append(f"  MPX_FONT_ATLAS_BYTES = {crt_bytes},")
    lines.append("#else")
    lines.append(f"  MPX_FONT_FACE_COUNT = {len(face_records)},")
    lines.append(f"  MPX_FONT_ATLAS_BYTES = {len(alpha_blob)},")
    lines.append("#endif")
    lines.append(f"  MPX_FONT_GLYPH_COUNT = {GLYPH_COUNT}")
    lines.append("};")
    lines.append("")
    lines.append("typedef struct MpxFontGlyph {")
    lines.append("  uint32_t offset;")
    lines.append("  uint8_t width;")
    lines.append("  uint8_t height;")
    lines.append("  int8_t bearing_x;")
    lines.append("  int8_t bearing_y;")
    lines.append("  uint8_t advance_px;")
    lines.append("} MpxFontGlyph;")
    lines.append("")
    lines.append("typedef struct MpxFontFace {")
    lines.append("  uint8_t px_size;")
    lines.append("  uint8_t ascent;")
    lines.append("  uint8_t descent;")
    lines.append("  uint8_t cap_height;")
    lines.append("  uint8_t line_height;")
    lines.append("  uint8_t deflicker_480i;")
    lines.append("  const MpxFontGlyph *glyphs;")
    lines.append("} MpxFontFace;")
    lines.append("")
    lines.append("/* Maps a Unicode codepoint to a glyph slot [0..MPX_FONT_GLYPH_COUNT-1]. */")
    lines.append("size_t mpx_font_atlas_slot(uint32_t codepoint);")
    lines.append("")
    lines.append("/* What to draw for one character of a text: a letter, a letter and its accents,")
    lines.append(" * or a letter of another alphabet as itself, drawn by mpx_cjk.h. Nothing for an")
    lines.append(" * emoji, and a box for a script the fonts do not have. Returns how many. */")
    lines.append("enum { MPX_FONT_SPELLING_MAX = 3 };")
    lines.append("size_t mpx_font_spell(uint32_t codepoint, uint32_t out[MPX_FONT_SPELLING_MAX]);")
    lines.append("")
    lines.append("/* The one character that a letter and a combining accent after it make, or 0. */")
    lines.append("uint32_t mpx_font_compose(uint32_t letter, uint32_t accent);")
    lines.append("")
    lines.append("/* How many pixels more than its room a text needs above and below, on a line")
    lines.append(" * of height h: a Vietnamese capital with two accents is taller than most, and")
    lines.append(" * Georgian goes deeper. Negative when there is room to spare. */")
    lines.append("void mpx_font_outgrows(const char *text, size_t len, uint8_t requested_px,")
    lines.append("                       uint8_t is_tier4, int32_t h, int32_t *over,")
    lines.append("                       int32_t *under);")
    lines.append("")
    lines.append("/* Decodes one UTF-8 codepoint, advancing *p up to end. */")
    lines.append("uint32_t mpx_utf8_next(const char **p, const char *end);")
    lines.append("")
    lines.append("/* Selects the crispest face and optional Q8.8 scale (256 = 1.0x). */")
    lines.append("const MpxFontFace *mpx_font_atlas_select(uint8_t requested_px,")
    lines.append("                                         uint8_t is_tier4,")
    lines.append("                                         uint16_t *out_scale_q8);")
    lines.append("")
    lines.append("/* Returns the packed 8-bit alpha (I8) bitmap buffer in .rodata. */")
    lines.append("const uint8_t *mpx_font_atlas_pixels(void);")
    lines.append("")
    lines.append("/* Measures proportional pixel width of a UTF-8 string at requested_px. */")
    lines.append("int32_t mpx_font_measure_text_px(const char *text, size_t len,")
    lines.append("                                 uint8_t requested_px, uint8_t is_tier4);")
    lines.append("")
    lines.append("#ifdef MPX_FONT_ATLAS_IMPLEMENTATION")
    lines.append("")

    # Emit glyph tables per face
    for fr in face_records:
        if fr is face_records[len(crt)]:
            lines.append("#ifndef MPX_FONT_CRT_ONLY")
        lines.append(f"static const MpxFontGlyph mpx_glyphs_{fr['name']}[MPX_FONT_GLYPH_COUNT] = {{")
        for off, w, h, bx, by, adv in fr["glyphs"]:
            lines.append(f"  {{{off}u, {w}u, {h}u, {bx}, {by}, {adv}u}},")
        lines.append("};")
        lines.append("")

    lines.append("#endif")
    lines.append("")
    lines.append("static const MpxFontFace mpx_font_faces[MPX_FONT_FACE_COUNT] = {")
    for fr in face_records:
        if fr is face_records[len(crt)]:
            lines.append("#ifndef MPX_FONT_CRT_ONLY")
        lines.append(
            f"  {{{fr['px_size']}u, {fr['ascent']}u, {fr['descent']}u, "
            f"{fr['cap_height']}u, {fr['line_height']}u, "
            f"{1 if fr['deflicker'] else 0}u, mpx_glyphs_{fr['name']}}},"
        )
    lines.append("#endif")
    lines.append("};")
    lines.append("")

    lines.append("static const uint8_t mpx_font_alpha_pixels[MPX_FONT_ATLAS_BYTES] = {")
    chunk_size = 16
    for first, last in ((0, crt_bytes), (crt_bytes, len(alpha_blob))):
        if first:
            lines.append("#ifndef MPX_FONT_CRT_ONLY")
        for i in range(first, last, chunk_size):
            hex_vals = ",".join(f"0x{b:02X}u" for b in alpha_blob[i : min(last, i + chunk_size)])
            lines.append(f"  {hex_vals},")
    lines.append("#endif")
    lines.append("};")
    lines.append("")

    # U+00C0..U+017F: the plain letter, and which accent goes over it plus one.
    accents = []
    for cp in range(0xC0, 0x180):
        ch = chr(cp)
        if ch in ACCENTED:
            accents.append((ord(base_letter(ch)), ACCENTED.index(ch) + 1))
        elif ch in EXTRA_LETTERS:
            accents.append((cp, 0))
        else:
            plain_ch = {"\u00d7": "x", "\u00f7": "/", "\u0126": "H", "\u0127": "h", "\u0138": "k",
                        "\u014a": "N", "\u014b": "n", "\u0149": "n", "\u0166": "T", "\u0167": "t"}.get(
                ch, unicodedata.normalize("NFKD", ch)[0])
            assert plain_ch.isascii(), hex(cp)
            accents.append((ord(plain_ch), 0))
    lines.append("static const struct {")
    lines.append("  uint16_t letter;")
    lines.append("  uint8_t accent; /* Index plus one; 0 is none. */")
    lines.append("} mpx_font_accents[] = {")
    for i in range(0, len(accents), 8):
        lines.append("    " + " ".join(f"{{{l}u, {m}u}}," for l, m in accents[i : i + 8]))
    lines.append("};")
    lines.append("")
    lines.append("/* Those past them, by codepoint, with up to two accents. */")
    lines.append("static const struct {")
    lines.append("  uint16_t codepoint, letter;")
    lines.append("  uint8_t accents[2]; /* The same. */")
    lines.append("} mpx_font_more[] = {")
    more = {ord(ch): (base_letter(ch), ch, "") for ch in ACCENTED if ord(ch) >= 0x180} | STACKED
    more |= {ord(ch): (ch, "", "") for ch in EXTRA_LETTERS if 0x180 <= ord(ch) < 0x2000}
    rows = [
        f"{{0x{cp:04X}u, {ord(letter)}u, {{{', '.join(f'{ACCENTED.index(c) + 1}u' if c else '0u' for c in taken)}}}}},"
        for cp, (letter, *taken) in sorted(more.items())
    ]
    for i in range(0, len(rows), 3):
        lines.append("    " + " ".join(rows[i : i + 3]))
    lines.append("};")
    lines.append("")
    lines.append("/* Letter, accent and what they make, in order. */")
    lines.append("static const uint16_t mpx_font_composed[][3] = {")
    pairs = []
    for cp in [*range(0xC0, 0x250), *range(0x370, 0x530), *range(0x1E00, 0x1F00)]:
        parts = unicodedata.decomposition(chr(cp)).split()
        if len(parts) == 2 and "<" not in parts[0]:
            pairs.append((int(parts[0], 16), int(parts[1], 16), cp))
        # Older Vietnamese text has the dot after the other accent.
        plain, *marks = unicodedata.normalize("NFD", chr(cp))
        if len(marks) == 2 and marks[0] == DOT_BELOW and marks[1] in "\u0302\u0306":
            pairs.append((ord(unicodedata.normalize("NFC", plain + marks[1])), ord(DOT_BELOW), cp))
    pairs.sort()
    for i in range(0, len(pairs), 4):
        lines.append("    " + " ".join(f"{{{a}u, {b}u, {c}u}}," for a, b, c in pairs[i : i + 4]))
    lines.append("};")
    lines.append("")
    first_extra = 95 + len(SPECIAL_CODEPOINTS) + len(ICONS)
    lines.append("enum {")
    lines.append(f"  MPX_FONT_ICONS = {len(ICONS)},")
    lines.append(f"  MPX_FONT_EXTRA_SLOT = {first_extra},")
    lines.append(f"  MPX_FONT_ACCENT_SLOT = {first_extra + len(EXTRA_LETTERS)},")
    lines.append(f"  MPX_FONT_MISSING = 0x{ICON_BASE + ICONS.index('missing'):X}")
    lines.append("};")
    lines.append("")
    lines.append("static const uint16_t mpx_font_extra[] = {"
                 + ", ".join(f"0x{ord(ch):04X}u" for ch in EXTRA_LETTERS) + "};")
    lines.append("")

    lines.append("""size_t mpx_font_atlas_slot(uint32_t codepoint) {
  static const uint16_t special[] = {0x00B7u, 0x2026u, 0x2022u,
                                     0x25B6u, 0x2318u, 0x203Au};
  if (codepoint >= 32u && codepoint <= 126u) {
    return (size_t)(codepoint - 32u);
  }
  for (size_t i = 0u; i < sizeof(special) / sizeof(special[0]); ++i) {
    if (codepoint == special[i]) {
      return 95u + i;
    }
  }
  if (codepoint >= 0xE000u && codepoint < 0xE000u + MPX_FONT_ICONS) {
    return (size_t)(codepoint - 0xE000u) + 101u;
  }
  for (size_t i = 0u; i < sizeof(mpx_font_extra) / sizeof(mpx_font_extra[0]);
       ++i) {
    if (codepoint == mpx_font_extra[i]) {
      return MPX_FONT_EXTRA_SLOT + i;
    }
  }
  if (codepoint >= 0xE100u &&
      codepoint < 0xE100u + (MPX_FONT_GLYPH_COUNT - MPX_FONT_ACCENT_SLOT)) {
    return MPX_FONT_ACCENT_SLOT + (size_t)(codepoint - 0xE100u);
  }
  return MPX_FONT_MISSING - 0xE000u + 101u;
}

/* Pictures, joiners and direction marks, which a title reads the same without. */
static int mpx_font_skips(uint32_t cp) {
  return cp < 32u || (cp >= 0x7Fu && cp < 0xA0u) || cp == 0xADu ||
         (cp >= 0x0300u && cp < 0x0370u) || (cp >= 0x200Bu && cp <= 0x200Fu) ||
         (cp >= 0x202Au && cp <= 0x202Eu) || (cp >= 0x2060u && cp <= 0x206Fu) ||
         (cp >= 0x2190u && cp <= 0x2BFFu) || (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
         cp == 0xFEFFu || (cp >= 0x1F000u && cp <= 0x1FAFFu) || cp >= 0xE0000u;
}

size_t mpx_font_spell(uint32_t cp, uint32_t out[MPX_FONT_SPELLING_MAX]) {
  out[0] = cp;
  if ((cp >= 32u && cp <= 126u) || cp == 0xB7u || cp == 0x25B6u ||
      cp == 0x2318u || cp == 0x2026u || cp == 0x2022u || cp == 0x203Au ||
      cp == 0x2014u || (cp >= 0xE000u && cp < 0xE200u) || mpx_cjk_has(cp)) {
    return 1u;
  }
  if (cp >= 0x1C90u && cp <= 0x1CBFu) { /* Georgian for headlines. */
    out[0] = cp - 0x1C90u + 0x10D0u;
    return 1u;
  }
  if (cp == 0x2015u || cp == 0x2500u) { /* Other codes for the same dash. */
    out[0] = 0x2014u;
    return 1u;
  }
  if (cp >= 0xC0u && cp < 0x180u) {
    out[0] = mpx_font_accents[cp - 0xC0u].letter;
    const uint32_t accent = mpx_font_accents[cp - 0xC0u].accent;
    out[1] = 0xE100u + accent - 1u;
    return accent != 0u ? 2u : 1u;
  }
  size_t low = 0u, high = sizeof(mpx_font_more) / sizeof(mpx_font_more[0]);
  while (low < high) {
    const size_t mid = (low + high) / 2u;
    if (mpx_font_more[mid].codepoint < cp) {
      low = mid + 1u;
    } else {
      high = mid;
    }
  }
  if (low < sizeof(mpx_font_more) / sizeof(mpx_font_more[0]) &&
      mpx_font_more[low].codepoint == cp) {
    size_t n = 1u;
    out[0] = mpx_font_more[low].letter;
    for (size_t i = 0u; i < 2u && mpx_font_more[low].accents[i] != 0u; ++i) {
      out[n++] = 0xE100u + mpx_font_more[low].accents[i] - 1u;
    }
    return n;
  }
  switch (cp) {
  case 0x218u: /* Romanian writes these with a comma. */
    return mpx_font_spell(0x15Eu, out);
  case 0x219u:
    return mpx_font_spell(0x15Fu, out);
  case 0x21Au:
    return mpx_font_spell(0x162u, out);
  case 0x21Bu:
    return mpx_font_spell(0x163u, out);
  case 0x00A0u:
  case 0x2002u:
  case 0x2003u:
  case 0x2009u:
  case 0x202Fu:
  case 0x3000u:
  case 0x3164u:
    out[0] = ' ';
    return 1u;
  case 0x2018u:
  case 0x2019u:
  case 0x02BCu:
    out[0] = 39u; /* Apostrophe. */
    return 1u;
  case 0x201Cu:
  case 0x201Du:
  case 0x201Eu:
    out[0] = '"';
    return 1u;
  case 0x2010u:
  case 0x2011u:
  case 0x2012u:
  case 0x2013u:
  case 0x2212u:
    out[0] = '-';
    return 1u;
  default:
    break;
  }
  if (mpx_font_skips(cp)) {
    return 0u;
  }
  out[0] = MPX_FONT_MISSING;
  return 1u;
}

uint32_t mpx_font_compose(uint32_t letter, uint32_t accent) {
  size_t low = 0u;
  size_t high = sizeof(mpx_font_composed) / sizeof(mpx_font_composed[0]);
  while (low < high) {
    const size_t mid = (low + high) / 2u;
    const uint16_t *row = mpx_font_composed[mid];
    if (row[0] == letter && row[1] == accent) {
      uint32_t spelled[MPX_FONT_SPELLING_MAX];
      (void)mpx_font_spell(row[2], spelled);
      return spelled[0] != MPX_FONT_MISSING ? row[2] : 0u;
    }
    if (row[0] < letter || (row[0] == letter && row[1] < accent)) {
      low = mid + 1u;
    } else {
      high = mid;
    }
  }
  return 0u;
}

void mpx_font_outgrows(const char *text, size_t len, uint8_t requested_px,
                       uint8_t is_tier4, int32_t h, int32_t *over,
                       int32_t *under) {
  uint16_t scale_q8 = 256u;
  const MpxFontFace *face =
      mpx_font_atlas_select(requested_px, is_tier4, &scale_q8);
  const int32_t cap = (face->cap_height * (int32_t)scale_q8 + 128) >> 8;
  /* Renderers round half a line either way. */
  const int32_t above = (h + cap) / 2, below = h - (h + cap + 1) / 2;
  const char *p = text;
  const char *end = text + len;
  *over = -above;
  *under = -below;
  while (p < end) {
    uint32_t spelled[MPX_FONT_SPELLING_MAX];
    const size_t n = mpx_font_spell(mpx_cjk_next(&p, end), spelled);
    for (size_t i = 0u; i < n; ++i) {
      int32_t up = 0, down = 0;
      if (mpx_cjk_has(spelled[i])) {
        mpx_cjk_reach(spelled[i], requested_px, &up, &down);
        if (is_tier4 && up > 0) { /* The filter for a CRT spreads a line. */
          ++up;
          ++down;
        }
      } else {
        const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(spelled[i])];
        up = (-g->bearing_y * (int32_t)scale_q8 + 255) / 256;
        down = ((g->bearing_y + g->height) * (int32_t)scale_q8 + 255) / 256;
      }
      *over = up - above > *over ? up - above : *over;
      *under = down - below > *under ? down - below : *under;
    }
  }
}

uint32_t mpx_utf8_next(const char **p, const char *end) {
  if (p == NULL || *p == NULL || *p >= end) {
    return 0u;
  }
  unsigned char b0 = (unsigned char)**p;
  (*p)++;
  if (b0 < 0x80u) {
    return (uint32_t)b0;
  }
  if ((b0 & 0xE0u) == 0xC0u && *p < end) {
    unsigned char b1 = (unsigned char)**p;
    (*p)++;
    return (((uint32_t)(b0 & 0x1Fu)) << 6) | (uint32_t)(b1 & 0x3Fu);
  }
  if ((b0 & 0xF0u) == 0xE0u && (*p + 1) < end) {
    unsigned char b1 = (unsigned char)(*p)[0];
    unsigned char b2 = (unsigned char)(*p)[1];
    (*p) += 2;
    return (((uint32_t)(b0 & 0x0Fu)) << 12) |
           (((uint32_t)(b1 & 0x3Fu)) << 6) | (uint32_t)(b2 & 0x3Fu);
  }
  if ((b0 & 0xF8u) == 0xF0u && (*p + 2) < end) {
    unsigned char b1 = (unsigned char)(*p)[0];
    unsigned char b2 = (unsigned char)(*p)[1];
    unsigned char b3 = (unsigned char)(*p)[2];
    (*p) += 3;
    return (((uint32_t)(b0 & 0x07u)) << 18) |
           (((uint32_t)(b1 & 0x3Fu)) << 12) |
           (((uint32_t)(b2 & 0x3Fu)) << 6) | (uint32_t)(b3 & 0x3Fu);
  }
  return (uint32_t)'?';
}

const MpxFontFace *mpx_font_atlas_select(uint8_t requested_px,
                                         uint8_t is_tier4,
                                         uint16_t *out_scale_q8) {
  const MpxFontFace *best = NULL;
  int nearest = 256;
  for (size_t i = 0; i < MPX_FONT_FACE_COUNT; ++i) {
    const MpxFontFace *face = &mpx_font_faces[i];
#ifdef MPX_FONT_CRT_ONLY
    is_tier4 = 1u;
#endif
    if (face->deflicker_480i != (is_tier4 != 0u)) {
      continue;
    }
    int delta = (int)requested_px - face->px_size;
    int distance = delta < 0 ? -delta : delta;
    if (distance < nearest) {
      best = face;
      nearest = distance;
      if (distance == 0) {
        break;
      }
    }
  }
  if (out_scale_q8 != NULL) {
    /* Never resample a filtered CRT face into isolated scanlines. */
    *out_scale_q8 = is_tier4 || requested_px == 0u
                        ? 256u
                        : (uint16_t)(((uint32_t)requested_px * 256u) / best->px_size);
  }
  return best;
}

const uint8_t *mpx_font_atlas_pixels(void) {
  return mpx_font_alpha_pixels;
}

int32_t mpx_font_measure_text_px(const char *text, size_t len,
                                 uint8_t requested_px, uint8_t is_tier4) {
  if (text == NULL || len == 0u) {
    return 0;
  }
  uint16_t scale_q8 = 256u;
  const MpxFontFace *face =
      mpx_font_atlas_select(requested_px, is_tier4, &scale_q8);
  const char *p = text;
  const char *end = text + len;
  int32_t total_q8 = 0;
  while (p < end) {
    uint32_t spelled[MPX_FONT_SPELLING_MAX];
    size_t n = mpx_font_spell(mpx_cjk_next(&p, end), spelled);
    for (size_t i = 0u; i < n; ++i) {
      if (mpx_cjk_has(spelled[i])) {
        total_q8 += 256 * mpx_cjk_advance(spelled[i], requested_px, is_tier4 != 0u);
        continue;
      }
      const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(spelled[i])];
      total_q8 += (int32_t)g->advance_px * (int32_t)scale_q8;
    }
  }
  return (total_q8 + 128) >> 8;
}
""")

    lines.append("#endif /* MPX_FONT_ATLAS_IMPLEMENTATION */")
    lines.append("")
    lines.append("#ifdef __cplusplus")
    lines.append("}")
    lines.append("#endif")
    lines.append("")
    lines.append("#endif /* MPX_FONT_ATLAS_H */")
    lines.append("")

    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Wrote {out_path} ({out_path.stat().st_size / 1024.0:.1f} KiB header)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
