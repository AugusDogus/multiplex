#!/usr/bin/env python3
"""
Generate letters as compact outlines, which mpx_cjk.c draws at whatever size is
asked: packages/mpx-core/src/mpx_cjk.c.bin for Chinese, Japanese and Korean, and
mpx_cjk.c.letters.bin for the other alphabets that the font atlas does not have.

Usage:
  python3 packages/mpx-core/scripts/generate-cjk-outlines.py [cjk | letters]

Downloads the fonts of FONTS (all SIL OFL 1.1, packages/mpx-core/fonts) to the
user's cache, and refuses any other file. Only outlines are read and only
integers are written, so the same script and fonts give the same bytes
everywhere. Needs fontTools.

What is in mpx_cjk.c.bin:
  - every ideograph of U+4E00..U+9FA5, which is all of GBK and contains JIS X
    0208, GB 2312, Big5 and KS X 1001, and the later ones of JIS X 0213
  - all 11172 modern Hangul syllables
  - kana, bopomofo, Hangul letters, and the punctuation and symbols of the
    Japanese, Chinese and Korean standards that Inter does not draw

An ideograph is drawn as Japan writes it if JIS X 0208 has it, else as China
does if GB 2312 has it, else as Taiwan does. Those that China writes differently
(GB 2312) and the everyday ones that Taiwan does (Big5 level 1) are there a
second time, for text in those languages.

Layout, all little-endian:
  "MPXCJK01", then u32: grid, glyphs, runs, china, taiwan, china's own, taiwan's
  own, older, and the byte offsets of all of those after glyphs, then of codes,
  blocks, lengths and bits.
  runs     u32 first codepoint, u16 count, u16 index of its first glyph
  china    u16 codepoints, sorted; their glyphs follow those of the runs
  taiwan   the same, after those
  own      u16 codepoints that only simplified, or only traditional Chinese
           writes, which tell what language a text is
  older    the same for those Japan and Taiwan write and China does not
  codes    46 canonical Huffman codes: u16 count per length 1..15, then i16
           symbols in order
  blocks   u32 byte offset in bits of every 32nd glyph
  lengths  u8 length of every glyph, in units of 2 bytes

What is in mpx_cjk.c.letters.bin: Greek, Cyrillic, Armenian, Georgian, the Latin
letters and the symbols that Inter has and the atlas does not, in the three
weights of the atlas. Layout:
  "MPXABC01", then u32: grid, letters, runs, and the byte offsets of runs,
  advances, reaches, codes, blocks, lengths and bits.
  advances u8 of every glyph, in 1/128 em
  reaches  u8 of every letter, how far it goes above the baseline in any weight,
           and then of every letter, how far below, in 1/128 em
  The rest is as above. Glyphs are all letters in one weight, then in the next.
"""

from __future__ import annotations

import hashlib
import heapq
import math
import os
import struct
import sys
import urllib.request
import zipfile
from collections import Counter
from multiprocessing import Pool
from pathlib import Path

# Where each font is: the download, the file in it, and the SHA-256 of the font.
FONTS = {
    "cjk": (
        "https://github.com/notofonts/noto-cjk/raw/Sans2.004/Sans/OTC/NotoSansCJK-Medium.ttc",
        None,
        "197d5e1e019faca33a4d55931c7d68b8056f3b97cb862049f5cb8de9efdfb8ce",
    ),
    "inter": (
        "https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip",
        "InterVariable.ttf",
        "4989b125924991b90d05b2d16e0e388c48f7d5bb8b30539bbf9c755278d0ccaf",
    ),
    "armenian": (
        "https://github.com/notofonts/armenian/releases/download/NotoSansArmenian-v2.008/NotoSansArmenian-v2.008.zip",
        "NotoSansArmenian/unhinted/slim-variable-ttf/NotoSansArmenian[wght].ttf",
        "e979dfaed56ddb4bfd05121958b25425eb7593253d64b6b3654c77c11c5cda94",
    ),
    "georgian": (
        "https://github.com/notofonts/georgian/releases/download/NotoSansGeorgian-v2.005/NotoSansGeorgian-v2.005.zip",
        "NotoSansGeorgian/unhinted/slim-variable-ttf/NotoSansGeorgian[wght].ttf",
        "42f4a8bf4fe0af8afd91ee3c19e81e14f1bc74ddbd9b6a59a4182f67a596adb4",
    ),
}
OUT = Path(__file__).resolve().parents[1] / "src" / "mpx_cjk.c.bin"
OUT_LETTERS = OUT.with_name("mpx_cjk.c.letters.bin")

# Units per em of the stored outlines, and how far the baseline is below their
# origin in 1/1000 em, so that nothing is above it.
GRID, BASELINE = 128, 1080
LETTER_GRID, LETTER_BASELINE = 256, 960
# What mpx_cjk.c has room for around a letter, in 1/1000 em.
LETTER_ROOM = (-105, -250, 1105, LETTER_BASELINE)
REGIONS = {"jp": 0, "kr": 1, "cn": 2, "tw": 3}
# The weights of the atlas: text, headings and all text on a CRT, and titles.
WEIGHTS = {"text": (500, 24), "heading": (600, 24), "title": (700, 32)}

# What a contour does next. LIKE says it has the shape of one at an earlier bit.
START, H, V, LINE, CURVE, END, LIKE = range(7)
# Which code a number is written in depends on what came before it: an outline
# goes on much as it was going. Must match mpx_cjk.c.
AFTER = 0  # + kind: the next kind
START_X, START_Y = 5, 6
ALONG = 7  # H, or V two later; + 1 once the contour has had one
LINE_X, LINE_Y = 11, 12
TURN_X = 13  # + last kind
TURN_Y = 18  # + 4 * last kind + size of the x before
LEAVE_X, LEAVE_Y = 38, 42  # + size of the same number in the first half
CODES = 46
BACK = 999  # As far as the last H, or V, the other way.
LIKE_BITS = 25


def decodable(encoding: str) -> set[int]:
    """Every character of a two-byte character set."""
    out = set()
    for a in range(0x81, 0xFF):
        for b in range(0x40, 0xFF):
            try:
                text = bytes((a, b)).decode(encoding)
            except UnicodeDecodeError:
                continue
            if len(text) == 1:
                out.add(ord(text))
    return out


def characters() -> tuple[dict[int, str], *tuple[list[int], ...]]:
    """Codepoints with the region that draws them, those drawn again, and those of
    one kind of Chinese alone."""
    jis = decodable("euc_jp")
    gb = decodable("gb2312")
    big5 = decodable("big5")
    korean = decodable("euc_kr")
    han = set(range(0x4E00, 0x9FA6))
    han |= {c for c in decodable("cp932") | decodable("euc_jis_2004") if 0x3400 <= c <= 0xFAFF
            and not 0xA000 <= c < 0xF900}
    region = {
        c: "jp" if c in jis else "cn" if c in gb else "tw" if c in big5 else "jp" for c in han
    }
    symbols = {
        c
        for c in jis | gb | korean | decodable("cp932")
        if (0x2100 <= c < 0x2500 or 0x25A0 <= c < 0x2700 or 0x3000 <= c < 0x3400)
    }
    symbols |= set(range(0x3041, 0x3097)) | set(range(0x309B, 0x3100)) | set(range(0x31F0, 0x3200))
    symbols |= set(range(0x3105, 0x3130)) | set([*range(0x3131, 0x3164), *range(0x3165, 0x318F)])
    symbols |= set(range(0xFF01, 0xFF5F)) | set(range(0xFF61, 0xFFA0)) | {0xFFE0, 0xFFE1, 0xFFE5, 0xFFE6}
    # A space is not drawn, and a minus and the play mark are Inter's.
    symbols -= {0x3000, 0x3164, 0x2212, 0x25B6}
    region.update({c: "jp" for c in symbols})
    region.update({c: "cn" for c in range(0x3105, 0x3130)})
    region.update({c: "kr" for c in [*range(0x3131, 0x3164), *range(0x3165, 0x318F)]})
    region.update({c: "kr" for c in range(0xAC00, 0xD7A4)})
    china = sorted(c for c in gb if 0x4E00 <= c < 0xA000 and region.get(c) != "cn")
    # Big5 puts the everyday characters first, up to 0xC67E.
    everyday = {c for c in big5 if chr(c).encode("big5") <= b"\xc6\x7e"}
    taiwan = sorted(c for c in everyday if 0x4E00 <= c < 0xA000 and region.get(c) != "tw")
    ideograph = lambda chars: sorted(c for c in chars if 0x4E00 <= c < 0xA000)
    own = (gb - jis - big5, everyday - jis - gb, (everyday & jis) - gb)
    return region, china, taiwan, *map(ideograph, own)


def in_atlas() -> set[int]:
    """What the atlas draws itself, or stands in for."""
    from importlib import util

    spec = util.spec_from_file_location("atlas", Path(__file__).with_name("generate-font-atlas.py"))
    sys.dont_write_bytecode = True
    atlas = util.module_from_spec(spec)
    spec.loader.exec_module(atlas)
    drawn = {ord(c) for c in atlas.ACCENTED + atlas.EXTRA_LETTERS} | set(atlas.STACKED)
    return drawn | set(atlas.SPECIAL_CODEPOINTS) | set(range(0x0218, 0x021C))


def in_cjk() -> set[int]:
    """What mpx_cjk.c.bin has."""
    data = OUT.read_bytes()
    count, at = struct.unpack_from("<I", data, 8 + 4 * 2)[0], struct.unpack_from("<I", data, 8 + 4 * 8)[0]
    runs = struct.iter_unpack("<IHH", data[at : at + 8 * count])
    return {c for first, n, _ in runs for c in range(first, first + n)}


def letters() -> dict[int, str]:
    """Codepoints outside mpx_cjk.c.bin with the font that draws them."""
    inter = [
        (0x00A1, 0x00BF),  # Latin-1 symbols
        (0x00D7, 0x00D7), (0x00F7, 0x00F7),
        (0x0180, 0x02AF),  # Latin Extended-B and phonetic letters
        (0x0370, 0x03FF),  # Greek
        (0x0400, 0x0482), (0x048A, 0x052F),  # Cyrillic, without its combining marks
        (0x1E00, 0x1EFF),  # Latin Extended Additional
        (0x1F00, 0x1FFF),  # Polytonic Greek
        (0x2020, 0x2021), (0x2030, 0x2034), (0x203B, 0x203D), (0x2042, 0x2044), (0x2047, 0x2049),
        (0x2070, 0x209C),  # Superscripts and subscripts
        (0x20A0, 0x20BF),  # Currencies
        (0x2100, 0x218B), (0x2200, 0x22FF), (0x25A0, 0x27BF),
    ]
    out = {c: "inter" for first, last in inter for c in range(first, last + 1)}
    out |= {c: "armenian" for c in [*range(0x0531, 0x0590), *range(0xFB13, 0xFB18)]}
    out |= {c: "georgian" for c in range(0x10D0, 0x1100)}
    # A minus and the play mark are the atlas's, as are a soft hyphen and a dot.
    drop = in_atlas() | in_cjk() | {0x00AD, 0x00B7, 0x2212, 0x25B6}
    return {c: f for c, f in out.items() if c not in drop}


def font_file(name: str) -> Path:
    url, member, sha256 = FONTS[name]
    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache")) / "multiplex"
    path = cache / f"{sha256[:16]}-{Path(member or url).name}"
    if not path.exists():
        cache.mkdir(parents=True, exist_ok=True)
        print(f"Downloading {url}")
        part = path.with_suffix(".part")
        urllib.request.urlretrieve(url, part)
        if member is not None:
            with zipfile.ZipFile(part) as archive:
                data = archive.read(member)
            part.write_bytes(data)
        part.rename(path)
    found = hashlib.sha256(path.read_bytes()).hexdigest()
    if found != sha256:
        sys.exit(f"{path} is not the {name} font asked for (sha256 {found}). Delete it and run again.")
    return path


# ---- Outlines ---------------------------------------------------------------

_fonts: dict = {}


def open_cjk(path: str) -> None:
    from fontTools.ttLib import TTCollection

    collection = TTCollection(path, lazy=True)
    for name, index in REGIONS.items():
        font = collection.fonts[index]
        _fonts[name] = (font.getGlyphSet(), font.getBestCmap(), 1000, GRID, BASELINE)


def open_letters(paths: dict[str, str]) -> None:
    from fontTools.ttLib import TTFont

    for name, path in paths.items():
        font = TTFont(path)
        axes = {axis.axisTag for axis in font["fvar"].axes}
        for weight, (wght, opsz) in WEIGHTS.items():
            at = {tag: value for tag, value in (("wght", wght), ("opsz", opsz)) if tag in axes}
            _fonts[name, weight] = (
                font.getGlyphSet(location=at),
                font.getBestCmap(),
                font["head"].unitsPerEm,
                LETTER_GRID,
                LETTER_BASELINE,
            )


def gridded(p: tuple[float, float], em: int, grid: int, baseline: int) -> tuple[int, int]:
    """Font units, y up, to grid units, y down."""
    return (
        (round(p[0]) * grid * 2 + em) // (2 * em),
        ((baseline * em // 1000 - round(p[1])) * grid * 2 + em) // (2 * em),
    )


def split(p0, p1, p2, p3):
    """One cubic as quadratics, in font units: one if it is close, else two."""
    miss = max(abs(p3[i] - 3 * p2[i] + 3 * p1[i] - p0[i]) for i in (0, 1)) * 0.0481
    if miss <= 8:
        yield tuple((3 * (p1[i] + p2[i]) - p0[i] - p3[i]) / 4 for i in (0, 1)), p3
        return
    mid = lambda a, b: tuple((a[i] + b[i]) / 2 for i in (0, 1))
    a, b, c = mid(p0, p1), mid(p1, p2), mid(p2, p3)
    d, e = mid(a, b), mid(b, c)
    f = mid(d, e)
    yield from split(p0, a, d, f)
    yield from split(f, e, c, p3)


def straighten(segments):
    """Curves and corners less than half a unit from a line become the line."""
    out: list = []
    for s in segments:
        if len(s) == 4:
            x, y = s[0] + s[2], s[1] + s[3]
            chord = x * x + y * y
            off, along = s[0] * y - s[1] * x, s[0] * x + s[1] * y
            if chord and off * off <= chord and 0 <= along <= chord:
                s = (x, y)
        if len(s) == 2 and out and len(out[-1]) == 2:
            last = out[-1]
            x, y = last[0] + s[0], last[1] + s[1]
            chord = x * x + y * y
            off, along = last[0] * y - last[1] * x, last[0] * x + last[1] * y
            if chord and 4 * off * off <= chord and 0 <= along <= chord:
                out[-1] = (x, y)
                continue
        out.append(s)
    return tuple(out)


def outline(job):
    """A glyph as contours: a start, then segments relative to where it is."""
    from fontTools.pens.basePen import decomposeQuadraticSegment
    from fontTools.pens.recordingPen import DecomposingRecordingPen

    glyphs, names, *scale = _fonts[job[0]]
    grid = lambda p: gridded(p, *scale)
    pen = DecomposingRecordingPen(glyphs)
    glyphs[names[job[1]]].draw(pen)
    contours = []
    points: list = []
    now = (0.0, 0.0)
    for op, args in pen.value:
        if op == "moveTo":
            now = args[0]
            points = [(None, grid(now))]
        elif op == "lineTo":
            now = args[0]
            points.append((None, grid(now)))
        elif op == "curveTo":
            for middle, end in split(now, *args):
                points.append((grid(middle), grid(end)))
            now = args[-1]
        elif op == "qCurveTo":
            for middle, end in decomposeQuadraticSegment(args):
                points.append((grid(middle), grid(end)))
            now = args[-1]
        elif op in ("closePath", "endPath"):
            contours.append(points)
        else:
            raise ValueError(op)
    done = []
    for points in contours:
        # Leave out steps of nothing, and close with an explicit last segment.
        nodes = [points[0][1]]
        steps = []
        for middle, end in points[1:] + [(None, points[0][1])]:
            if end != nodes[-1]:
                steps.append((middle, end))
                nodes.append(end)
        if len(steps) < 2:
            continue
        # The same shape starts at the same corner wherever it is used.
        first = min(range(len(steps)), key=lambda i: (nodes[i][1], nodes[i][0]))
        steps = steps[first:] + steps[:first]
        at = start = nodes[first]
        segments = []
        for middle, end in steps:
            if middle is None:
                segments.append((end[0] - at[0], end[1] - at[1]))
            else:
                segments.append((middle[0] - at[0], middle[1] - at[1], end[0] - middle[0], end[1] - middle[1]))
            at = end
        if len(segments[-1]) == 2:
            segments.pop()  # A closing line goes without saying.
        done.append((start, straighten(segments)))
    done.sort()
    return done


# ---- Coding -----------------------------------------------------------------


def lengths(counts: Counter) -> dict[int, int]:
    """Huffman code lengths, none over 15."""
    scale = 1
    while True:
        heap = [(max(1, n // scale), s, (s,)) for s, n in sorted(counts.items())]
        heapq.heapify(heap)
        depth = dict.fromkeys(counts, 0 if len(heap) > 1 else 1)
        while len(heap) > 1:
            a, b = heapq.heappop(heap), heapq.heappop(heap)
            for s in a[2] + b[2]:
                depth[s] += 1
            heapq.heappush(heap, (a[0] + b[0], min(a[1], b[1]), a[2] + b[2]))
        if max(depth.values()) <= 15:
            return depth
        scale *= 2


def canonical(depth: dict[int, int]):
    order = sorted(depth, key=lambda s: (depth[s], s))
    codes, code, last = {}, 0, 0
    for s in order:
        code <<= depth[s] - last
        last = depth[s]
        codes[s] = (code, last)
        code += 1
    per = [sum(1 for s in order if depth[s] == n) for n in range(1, 16)]
    return codes, struct.pack(f"<15H{len(order)}h", *per, *order)


def size_of(n: int) -> int:
    return 0 if n == 0 else 1 if abs(n) < 4 else 2 if abs(n) < 10 else 3


def spell(contour) -> list[tuple[int, int]]:
    """A contour's segments as (code, symbol)."""
    out = []
    before = START
    last: dict = {}
    for s in contour:
        kind = CURVE if len(s) == 4 else H if s[1] == 0 else V if s[0] == 0 else LINE
        out.append((AFTER + before, kind))
        if kind in (H, V):
            n = s[0] if kind == H else s[1]
            code = ALONG + 2 * (kind - H) + (kind in last)
            out.append((code, BACK if n == -last.get(kind, 0) else n))
            last[kind] = n
        elif kind == LINE:
            out += [(LINE_X, s[0]), (LINE_Y, s[1])]
        else:
            # The second half counts onward from the first, so mostly up.
            a, b, c, d = s
            out += [
                (TURN_X + before, a),
                (TURN_Y + 4 * before + size_of(a), b),
                (LEAVE_X + size_of(a), -c if a < 0 else c),
                (LEAVE_Y + size_of(b), -d if b < 0 else d),
            ]
        before = kind
    out.append((AFTER + before, END))
    return out


def encode(glyphs):
    """The codes, blocks, lengths and bits of the layout above."""
    # Shapes that come back are written once, if that is shorter.
    seen: set = set()
    plan = []
    counts = [Counter() for _ in range(CODES)]
    for contours in glyphs:
        row = []
        x = y = 0
        for start, shape in contours:
            word = spell(shape)
            again = shape in seen and len(word) > 7
            seen.add(shape)
            counts[START_X][start[0] - x] += 1
            counts[START_Y][start[1] - y] += 1
            x, y = start
            if again:
                counts[AFTER][LIKE] += 1
            else:
                for code, symbol in word:
                    counts[code][symbol] += 1
            row.append((start, shape, word, again))
        plan.append(row)
    coded = [canonical(lengths(c or Counter([0]))) for c in counts]

    bits: list[str] = []
    size = 0
    where: dict = {}
    sizes = []

    def put(value: int, width: int) -> None:
        nonlocal size
        bits.append(format(value, f"0{width}b"))
        size += width

    for row in plan:
        begin = size
        put(len(row), 6)
        x = y = 0
        for start, shape, word, again in row:
            put(*coded[START_X][0][start[0] - x])
            put(*coded[START_Y][0][start[1] - y])
            x, y = start
            if again:
                put(*coded[AFTER][0][LIKE])
                put(where[shape], LIKE_BITS)
            else:
                where.setdefault(shape, size)
                for code, symbol in word:
                    put(*coded[code][0][symbol])
        if size % 16:
            put(0, -size % 16)
        assert (size - begin) // 16 < 256
        sizes.append((size - begin) // 16)
    assert size < 1 << LIKE_BITS
    text = "".join(bits)
    packed = b"".join(
        int(text[i : i + 80000], 2).to_bytes(len(text[i : i + 80000]) // 8, "big")
        for i in range(0, size, 80000)
    )

    return [
        b"".join(t for _, t in coded),
        struct.pack(f"<{(len(sizes) + 31) // 32}I", *(2 * sum(sizes[:i]) for i in range(0, len(sizes), 32))),
        bytes(sizes),
        packed,
    ]


def runs_of(chars: list[int]) -> bytes:
    runs = []
    for i, c in enumerate(chars):
        if runs and runs[-1][0] + runs[-1][1] == c:
            runs[-1][1] += 1
        else:
            runs.append([c, 1, i])
    return b"".join(struct.pack("<IHH", *r) for r in runs)


def write(path: Path, magic: bytes, numbers: list[int], parts: list[bytes], what: str) -> None:
    head = 8 + 4 * (len(numbers) + len(parts))
    offsets = []
    body = b""
    for part in parts:
        body += b"\0" * (-(head + len(body)) % 4)
        offsets.append(head + len(body))
        body += part
    data = magic + struct.pack(f"<{len(numbers) + len(parts)}I", *numbers, *offsets) + body
    path.write_bytes(data)
    print(f"{path.name}: {len(data)} bytes. {what} sha256 {hashlib.sha256(data).hexdigest()}")


def write_cjk() -> None:
    region, china, taiwan, *own = characters()
    with Pool(4, open_cjk, (str(font_file("cjk")),)) as pool:
        base, china, taiwan = pool.apply(_lookup, ((region, china, taiwan),))
        jobs = [(region[c], c) for c in base] + [("cn", c) for c in china] + [("tw", c) for c in taiwan]
        glyphs = pool.map(outline, jobs, 128)
    lists = [china, taiwan, *own]
    runs = runs_of(base)
    write(
        OUT,
        b"MPXCJK01",
        [GRID, len(glyphs), len(runs) // 8, *map(len, lists)],
        [runs, *(struct.pack(f"<{len(chars)}H", *chars) for chars in lists), *encode(glyphs)],
        f"{len(base)} characters, {len(china)} again for China and {len(taiwan)} for Taiwan.",
    )


def write_letters() -> None:
    fonts = letters()
    paths = {name: str(font_file(name)) for name in sorted(set(fonts.values()))}
    with Pool(4, open_letters, (paths,)) as pool:
        fits = pool.map(_measure, sorted(fonts.items()), 64)
        base = [c for c, advances, *_ in fits if advances]
        glyphs = pool.map(outline, [((fonts[c], w), c) for w in WEIGHTS for c in base], 64)
    tall = [c for c, advances, *_ in fits if advances == []]
    print("too large, left out:", " ".join(f"U+{c:04X}" for c in tall))
    fits = [f for f in fits if f[1]]
    advances = bytes(f[1][i] for i in range(len(WEIGHTS)) for f in fits)
    reaches = bytes(f[i] for i in (2, 3) for f in fits)
    runs = runs_of(base)
    write(
        OUT_LETTERS,
        b"MPXABC01",
        [LETTER_GRID, len(base), len(runs) // 8],
        [runs, advances, reaches, *encode(glyphs)],
        f"{len(base)} letters in {len(WEIGHTS)} weights.",
    )


def _measure(job):
    """How wide a letter is in each weight, and how far it goes up and down. No
    widths if there is no room for it, or None if it is not in its font."""
    from fontTools.pens.boundsPen import BoundsPen

    c, name = job
    advances = []
    up = down = 0
    for weight in WEIGHTS:
        glyphs, names, em, *_ = _fonts[name, weight]
        if c not in names:
            return c, None
        pen = BoundsPen(glyphs)
        glyphs[names[c]].draw(pen)
        if pen.bounds is None:
            return c, None
        x0, y0, x1, y1 = (v * 1000 / em for v in pen.bounds)
        if x0 < LETTER_ROOM[0] or y0 < LETTER_ROOM[1] or x1 > LETTER_ROOM[2] or y1 > LETTER_ROOM[3]:
            return c, []
        up = max(up, math.ceil(y1 * 128 / 1000))
        down = max(down, math.ceil(-y0 * 128 / 1000))
        advances.append((round(glyphs[names[c]].width) * 256 + em) // (2 * em))
    return c, advances, up, down


def _lookup(job):
    """Leaves out what the font lacks, and second forms that look the same."""
    region, china, taiwan = job
    base = sorted(c for c, r in region.items() if c in _fonts[r][1])
    missing = sorted(set(region) - set(base))
    if missing:
        print("not in the font:", " ".join(f"U+{c:04X}" for c in missing))
    differ = lambda c, r: _fonts[r][1].get(c) != _fonts[region[c]][1].get(c) and c in _fonts[r][1]
    return base, [c for c in china if differ(c, "cn")], [c for c in taiwan if differ(c, "tw")]


def main() -> int:
    what = sys.argv[1:] or ["cjk", "letters"]
    if "cjk" in what:
        write_cjk()
    if "letters" in what:
        write_letters()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
