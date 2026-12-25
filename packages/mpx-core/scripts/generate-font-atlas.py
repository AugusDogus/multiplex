#!/usr/bin/env python3
"""
Generate packages/mpx-core/include/mpx_font_atlas.h from system Inter fonts.

Rasterizes Inter Display / Inter into compact 8-bit alpha (I8) tight-packed
bitmaps with proportional glyph metrics, clean baselines, and descenders.
Budget: 450 KiB of GameCube's 24 MiB MEM1, including glyph metrics.

Usage:
  python3 packages/mpx-core/scripts/generate-font-atlas.py
"""

from __future__ import annotations

import math
import os
import sys
import unicodedata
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
    "square", "triangle", "delete", "space", "lock", "grid", "server", "leave",
    "invite", "check_on", "sort",
]
ICON_BASE = 0xE000
GLYPH_COUNT = 95 + len(SPECIAL_CODEPOINTS) + len(ICONS)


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
    elif name == "triangle":
        line(12, 4, 20.5, 18.5, 3.5, 18.5, 12, 4)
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
    elif name == "sort":
        line(7, 4, 7, 20)
        line(3.5, 16.5, 7, 20, 10.5, 16.5)
        line(14, 6.5, 21, 6.5)
        line(14, 12, 19, 12)
        line(14, 17.5, 17, 17.5)
    else:
        raise ValueError(name)
    return img.resize((px, px), Image.Resampling.BOX)


def rasterize_icon(
    name: str, px_size: int, cap_height: int, deflicker: bool
) -> Tuple[int, int, int, int, int, bytes]:
    """Icons fill the em square and center on the capitals beside them."""
    img = draw_icon(name, px_size)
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
        if not icons:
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


def main() -> int:
    repo_root = Path(__file__).resolve().parents[3]
    out_path = repo_root / "packages" / "mpx-core" / "include" / "mpx_font_atlas.h"

    if not os.path.exists(FONT_PATH):
        print(f"ERROR: font not found at {FONT_PATH}", file=sys.stderr)
        return 1

    codepoints = (
        list(range(32, 127))
        + SPECIAL_CODEPOINTS
        + [ICON_BASE + i for i in range(len(ICONS))]
    )
    assert len(codepoints) == GLYPH_COUNT

    assert {crt for _, _, crt, _ in FACES} == {False, True}
    assert len({(px, crt) for px, _, crt, _ in FACES}) == len(FACES)
    alpha_blob = bytearray()
    face_records = []

    for px_size, weight, deflicker, icons in FACES:
        c_name = f"inter_{px_size}_{weight}_{'sd' if deflicker else 'hd'}"
        font = ImageFont.truetype(FONT_PATH, px_size)
        # InterVariable axes in file order: opsz (14..32), wght (100..900).
        font.set_variation_by_axes([min(px_size, 32), weight])
        ascent, descent = font.getmetrics()
        # Measure cap height on 'H' for optical vertical centering
        h_bbox = font.getbbox("H", anchor="ls")
        cap_height = max(1, -h_bbox[1]) if h_bbox else max(1, int(px_size * 0.72))

        glyphs = []
        face_start = len(alpha_blob)
        for cp in codepoints:
            w, h, bx, by, adv, pixels = rasterize_glyph(
                font, cp, px_size, ascent, cap_height, deflicker, icons
            )
            offset = len(alpha_blob)
            alpha_blob.extend(pixels)
            glyphs.append((offset, w, h, bx, by, adv))

        face_bytes = len(alpha_blob) - face_start
        face_records.append(
            {
                "name": c_name,
                "px_size": px_size,
                "ascent": ascent,
                "descent": descent,
                "cap_height": cap_height,
                "line_height": ascent + descent,
                "deflicker": deflicker,
                "glyphs": glyphs,
                "bytes": face_bytes,
            }
        )
        print(
            f"  Rasterized {c_name:14s} ({px_size:2d}px, deflicker={int(deflicker)}): "
            f"{face_bytes:6d} B ({face_bytes / 1024.0:5.1f} KiB)"
        )

    # Include padded glyph structs and face pointers on a 64-bit host.
    footprint = len(alpha_blob) + len(FACES) * (GLYPH_COUNT * 12 + 16)
    assert footprint <= 450 * 1024, f"Atlas exceeds 450 KiB: {footprint} bytes"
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
    lines.append("#include <stddef.h>")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("#ifdef __cplusplus")
    lines.append('extern "C" {')
    lines.append("#endif")
    lines.append("")
    lines.append("enum {")
    lines.append(f"  MPX_FONT_FACE_COUNT = {len(face_records)},")
    lines.append(f"  MPX_FONT_GLYPH_COUNT = {GLYPH_COUNT},")
    lines.append(f"  MPX_FONT_ATLAS_BYTES = {len(alpha_blob)}")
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
        lines.append(f"static const MpxFontGlyph mpx_glyphs_{fr['name']}[MPX_FONT_GLYPH_COUNT] = {{")
        for off, w, h, bx, by, adv in fr["glyphs"]:
            lines.append(f"  {{{off}u, {w}u, {h}u, {bx}, {by}, {adv}u}},")
        lines.append("};")
        lines.append("")

    lines.append("static const MpxFontFace mpx_font_faces[MPX_FONT_FACE_COUNT] = {")
    for fr in face_records:
        lines.append(
            f"  {{{fr['px_size']}u, {fr['ascent']}u, {fr['descent']}u, "
            f"{fr['cap_height']}u, {fr['line_height']}u, "
            f"{1 if fr['deflicker'] else 0}u, mpx_glyphs_{fr['name']}}},"
        )
    lines.append("};")
    lines.append("")

    lines.append("static const uint8_t mpx_font_alpha_pixels[MPX_FONT_ATLAS_BYTES] = {")
    chunk_size = 16
    for i in range(0, len(alpha_blob), chunk_size):
        chunk = alpha_blob[i : i + chunk_size]
        hex_vals = ",".join(f"0x{b:02X}u" for b in chunk)
        lines.append(f"  {hex_vals},")
    lines.append("};")
    lines.append("")

    # Plain letter for U+00C0..U+017F, so accents never become question marks.
    special = {"\u00c6": "A", "\u00e6": "a", "\u00d0": "D", "\u00f0": "d", "\u00d8": "O",
               "\u00f8": "o", "\u00de": "P", "\u00fe": "p", "\u00df": "s", "\u00d7": "x",
               "\u00f7": "/", "\u0110": "D", "\u0111": "d", "\u0126": "H", "\u0127": "h",
               "\u0131": "i", "\u0138": "k", "\u0141": "L", "\u0142": "l", "\u014a": "N",
               "\u014b": "n", "\u0149": "n", "\u0152": "O", "\u0153": "o", "\u0166": "T", "\u0167": "t"}
    folded = "".join(
        special.get(chr(cp), unicodedata.normalize("NFKD", chr(cp))[0]) for cp in range(0xC0, 0x180)
    )
    assert folded.isascii() and '"' not in folded and "\\" not in folded, folded
    lines.append("static const char mpx_font_fold[] =")
    for i in range(0, len(folded), 64):
        lines.append(f'    "{folded[i : i + 64]}"' + (";" if i + 64 >= len(folded) else ""))
    lines.append("")

    lines.append("""size_t mpx_font_atlas_slot(uint32_t codepoint) {
  if (codepoint >= 32u && codepoint <= 126u) {
    return (size_t)(codepoint - 32u);
  }
  if (codepoint == 0x00B7u) {
    return 95u;
  }
  if (codepoint == 0x2026u) {
    return 96u;
  }
  if (codepoint == 0x2022u) {
    return 97u;
  }
  if (codepoint == 0x25B6u) {
    return 98u;
  }
  if (codepoint == 0x2318u) {
    return 99u;
  }
  if (codepoint == 0x203Au) {
    return 100u;
  }
  if (codepoint >= 0xE000u &&
      codepoint < 0xE000u + (MPX_FONT_GLYPH_COUNT - 101u)) {
    return (size_t)(codepoint - 0xE000u) + 101u;
  }
  /* Titles in other Latin languages keep their letters without the accents. */
  if (codepoint >= 0xC0u && codepoint < 0x180u) {
    return (size_t)(mpx_font_fold[codepoint - 0xC0u] - 32);
  }
  switch (codepoint) {
  case 0x00A0u:
    return 0u;
  case 0x2018u:
  case 0x2019u:
    return 39u - 32u; /* Apostrophe. */
  case 0x201Cu:
  case 0x201Du:
    return (size_t)('"' - 32);
  case 0x2010u:
  case 0x2011u:
  case 0x2012u:
  case 0x2013u:
  case 0x2014u:
  case 0x2212u:
    return (size_t)('-' - 32);
  default:
    break;
  }
  return (size_t)('?' - 32);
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
    uint32_t cp = mpx_utf8_next(&p, end);
    const MpxFontGlyph *g = &face->glyphs[mpx_font_atlas_slot(cp)];
    total_q8 += (int32_t)g->advance_px * (int32_t)scale_q8;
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
