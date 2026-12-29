#!/usr/bin/env python3
"""Makes the web app's font files, and prints the sizes of the stand-ins shown until they load.

    uv run --with fonttools --with brotli scripts/build-web-font.py InterVariable.ttf [Arial.ttf ArialBold.ttf]

`InterVariable.ttf` comes from Inter 4.1 (https://github.com/rsms/inter/releases/tag/v4.1), the file
the console letters are made from too. Its license ships with the app, in `public/licenses/inter`.
Liberation Sans is as wide as Arial, and will do in its place.
"""

import hashlib
import io
import sys
from pathlib import Path

from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

SOURCE_SHA256 = "4989b125924991b90d05b2d16e0e388c48f7d5bb8b30539bbf9c755278d0ccaf"
OUT = Path(__file__).resolve().parents[1] / "apps/web/src/fonts"
FEATURES = ["kern", "liga", "calt", "ccmp", "locl", "mark", "mkmk", "tnum", "case"]
# `styles/globals.css` gives the browser the same ranges, so that it fetches only what a page shows.
SCRIPTS = {
    "latin": "0-FF 131 152-153 2BB-2BC 2C6 2DA 2DC 304 308 329 2000-206F 20AC 2122 2190-2193 2212 2215 2318 FEFF FFFD",
    "latin-ext": "100-130 132-151 154-2BA 2BD-2C5 2C7-2CC 2CE-2D7 2DD-2FF 1D00-1DBF 1E00-1E9F 1EF2-1EFF 20A0-20AB 20AD-20C0 2113 2C60-2C7F A720-A7FF",
    "cyrillic": "301 400-52F 1C80-1C8A 2116 2DE0-2DFF A640-A69F",
    "greek": "370-3FF 1F00-1FFF",
}
# How often English uses a letter, per thousand, for the width of a line of ordinary text.
LETTERS = {
    " ": 180, "e": 103, "t": 75, "a": 65, "o": 62, "i": 57, "n": 57, "s": 53, "r": 50, "h": 50,
    "l": 33, "d": 33, "u": 23, "c": 22, "m": 20, "f": 20, "w": 17, "g": 16, "p": 15, "y": 14,
    "b": 13, "v": 8, "k": 6,
}  # fmt: skip


def span(part: str) -> range:
    first, _, last = part.partition("-")
    return range(int(first, 16), int(last or first, 16) + 1)


def width(font: TTFont) -> float:
    glyphs, advances = font.getBestCmap(), font["hmtx"]
    total = sum(share * advances[glyphs[ord(letter)]][0] for letter, share in LETTERS.items())
    return total / sum(LETTERS.values()) / font["head"].unitsPerEm


def inter(path: str, weight: float | tuple[int, int] = (400, 700)) -> TTFont:
    """The weights the app uses, and the letterforms for text."""
    font = TTFont(path, recalcTimestamp=False)
    font = instancer.instantiateVariableFont(font, {"opsz": 14, "wght": weight})
    # The subsetter trips over glyphs without variations unless it reads them from a file.
    written = io.BytesIO()
    font.save(written)
    return TTFont(written, recalcTimestamp=False)


def main() -> None:
    source, *arial = sys.argv[1:]
    if hashlib.sha256(Path(source).read_bytes()).hexdigest() != SOURCE_SHA256:
        sys.exit(f"{source} is not InterVariable.ttf from Inter 4.1. Nothing was written.")
    OUT.mkdir(exist_ok=True)
    for script, parts in SCRIPTS.items():
        options = subset.Options()
        options.flavor = "woff2"
        options.layout_features = FEATURES
        options.name_IDs = [0, 1, 2, 5, 13, 14]
        font = inter(source)
        subsetter = subset.Subsetter(options)
        subsetter.populate(unicodes=[code for part in parts.split() for code in span(part)])
        subsetter.subset(font)
        path = OUT / f"inter-{script}.woff2"
        subset.save_font(font, str(path), options)
        print(path.name, path.stat().st_size)
    # Each stands in for two weights, so it is as wide as the middle of them.
    for weight, stand_in in zip((450, 650), arial):
        font = inter(source, weight)
        size = width(font) / width(TTFont(stand_in))
        lines, em = font["hhea"], font["head"].unitsPerEm
        print(f"size-adjust: {size:.2%};")
        print(f"ascent-override: {lines.ascent / em / size:.2%};")
        print(f"descent-override: {-lines.descent / em / size:.2%};")


if __name__ == "__main__":
    main()
