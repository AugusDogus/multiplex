#!/usr/bin/env python3
"""
Pack multi-platform visual audit captures (Web, Desktop, Android, iOS, Consoles 480i/1080p)
into per-platform contact sheets AND side-by-side cross-platform drift comparison sheets.
"""

from __future__ import annotations

import json
import math
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

BG = (14, 15, 18)
CARD_BG = (24, 26, 31)
BORDER = (56, 60, 70)
TEXT_PRIMARY = (238, 240, 245)
TEXT_MUTED = (156, 163, 175)
ACCENT = (110, 168, 254)


def load_font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for path in (
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
    ):
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def load_mono(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    for path in (
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
    ):
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def pack_grid(
    entries: list[tuple[str, str, Path]],
    out_path: Path,
    sheet_title: str,
    max_cols: int = 2,
    tile_w: int = 1040,
    max_h: int = 920,
    accent_title: bool = False,
) -> tuple[int, int]:
    """Pack (title, meta, path) tiles into a uniform-height-capped crisp grid."""
    existing = [(t, m, p) for t, m, p in entries if p.exists()]
    if not existing:
        return (0, 0)

    font_title = load_font(22)
    font_label = load_font(15)
    font_meta = load_mono(12)

    gap = 20
    pad = 24
    sheet_header_h = 46
    tile_header_h = 42

    tiles: list[tuple[str, str, Image.Image]] = []
    for title, meta, path in existing:
        img = Image.open(path).convert("RGB")
        # Fit within (tile_w, max_h) preserving aspect ratio, never upscaling.
        scale = min(1.0, tile_w / img.width, max_h / img.height)
        if scale < 1.0:
            img = img.resize(
                (max(1, round(img.width * scale)), max(1, round(img.height * scale))),
                Image.Resampling.LANCZOS,
            )
        tiles.append((title, f"{meta}  |  {Image.open(path).size[0]}x{Image.open(path).size[1]}", img))

    cols = min(len(tiles), max_cols)
    rows = math.ceil(len(tiles) / cols)
    col_widths = [0] * cols
    row_heights = [0] * rows
    for idx, (_, _, img) in enumerate(tiles):
        r, c = divmod(idx, cols)
        col_widths[c] = max(col_widths[c], max(img.width + 2, 320))
        row_heights[r] = max(row_heights[r], img.height + tile_header_h + 2)

    total_w = pad * 2 + sum(col_widths) + gap * max(0, cols - 1)
    total_h = pad * 2 + sheet_header_h + sum(row_heights) + gap * max(0, rows - 1)

    canvas = Image.new("RGB", (total_w, total_h), BG)
    draw = ImageDraw.Draw(canvas)
    draw.text((pad, pad), sheet_title, fill=ACCENT if accent_title else TEXT_PRIMARY, font=font_title)

    y = pad + sheet_header_h
    for r in range(rows):
        x = pad
        for c in range(cols):
            idx = r * cols + c
            if idx >= len(tiles):
                continue
            title, meta, img = tiles[idx]
            card_w = col_widths[c]
            card_h = img.height + tile_header_h + 2
            draw.rectangle([x, y, x + card_w - 1, y + card_h - 1], fill=CARD_BG, outline=BORDER, width=1)
            draw.text((x + 10, y + 6), title, fill=TEXT_PRIMARY, font=font_label)
            draw.text((x + 10, y + 24), meta, fill=TEXT_MUTED, font=font_meta)
            img_x = x + (card_w - img.width) // 2
            canvas.paste(img, (img_x, y + tile_header_h + 1))
            x += col_widths[c] + gap
        y += row_heights[r] + gap

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path, optimize=True)
    return canvas.size


def resolve_web_frames(web_audit_dir: Path) -> dict[str, Path]:
    """Map Web audit state id -> native PNG path from Tear's frames.jsonl."""
    manifest = web_audit_dir / "manifest.jsonl"
    if not manifest.exists():
        return {}
    timelines: dict[str, list[dict]] = {}
    out: dict[str, Path] = {}
    for line in manifest.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        rec = json.loads(line)
        rec_dir = rec.get("recordDir")
        if not isinstance(rec_dir, str):
            continue
        if rec_dir not in timelines:
            tl: list[dict] = []
            fj = Path(rec_dir) / "frames.jsonl"
            if fj.exists():
                for fl in fj.read_text(encoding="utf-8").splitlines():
                    if not fl.strip():
                        continue
                    row = json.loads(fl)
                    tl.append(
                        {
                            "tNs": int(row.get("tNs", 0)),
                            "label": str(row.get("label", "")),
                            "path": Path(rec_dir) / row["file"],
                        }
                    )
            timelines[rec_dir] = tl
        tl = timelines[rec_dir]
        rec_id = str(rec["id"])
        flabel = str(rec.get("frameLabel", ""))
        matched: Path | None = None
        for row in tl:
            if row["label"] == flabel or f'"id":"{rec_id}"' in row["label"]:
                matched = row["path"]
                break
        if matched is None and rec.get("tNs") is not None:
            target_t = int(rec["tNs"])
            best_t = -1
            for row in tl:
                if row["tNs"] <= target_t:
                    if row["tNs"] > best_t:
                        matched = row["path"]
                        best_t = row["tNs"]
                else:
                    break
        if matched is not None and matched.exists():
            out[rec_id] = matched
    return out


def pack_platform_chunks(
    platform_name: str,
    files: list[Path],
    out_dir: Path,
    portrait: bool,
    summary: list[dict],
) -> None:
    files = sorted(f for f in files if f.exists())
    if not files:
        return
    chunk_size = 4
    cols = 4 if portrait else 2
    tile_w = 480 if portrait else 1040
    max_h = 1040 if portrait else 700
    for idx in range(0, len(files), chunk_size):
        chunk = files[idx : idx + chunk_size]
        part = f"-p{idx // chunk_size + 1}" if len(files) > chunk_size else ""
        out_path = out_dir / f"{platform_name}{part}.png"
        entries = [(f.stem, platform_name, f) for f in chunk]
        w, h = pack_grid(
            entries,
            out_path,
            sheet_title=f"Multiplex {platform_name.upper()} UI Audit{part} ({len(chunk)} screens)",
            max_cols=cols,
            tile_w=tile_w,
            max_h=max_h,
        )
        summary.append({"sheet": str(out_path), "width": w, "height": h, "count": len(chunk)})


def main() -> int:
    if len(sys.argv) < 3:
        print("usage: pack-platform-audit.py <platform-audit-dir> <web-audit-dir>", file=sys.stderr)
        return 2
    root = Path(sys.argv[1])
    web_dir = Path(sys.argv[2])
    sheets_dir = root / "sheets"
    sheets_dir.mkdir(parents=True, exist_ok=True)

    web = resolve_web_frames(web_dir)
    desktop_dir = root / "desktop"
    consoles_dir = root / "consoles"
    android_dir = root / "android"
    ios_dir = root / "ios"

    summary: list[dict] = []

    # 1. Per-platform sheets
    pack_platform_chunks("desktop", list(desktop_dir.glob("*.png")), sheets_dir, portrait=False, summary=summary)
    pack_platform_chunks(
        "consoles-480i", list(consoles_dir.glob("tier4-*.png")), sheets_dir, portrait=False, summary=summary
    )
    pack_platform_chunks(
        "consoles-1080p", list(consoles_dir.glob("tier2-*.png")), sheets_dir, portrait=False, summary=summary
    )
    pack_platform_chunks("android", list(android_dir.glob("*.png")), sheets_dir, portrait=True, summary=summary)
    pack_platform_chunks("ios", list(ios_dir.glob("*.png")), sheets_dir, portrait=True, summary=summary)

    # 2. Cross-platform side-by-side drift comparison sheets
    def pick(path: Path | None) -> Path:
        return path if path is not None else Path("/nonexistent")

    comparisons: list[tuple[str, str, list[tuple[str, str, Path]]]] = [
        (
            "compare-01-auth-and-pin.png",
            "Cross-Platform Compare · Sign-in & PIN Linking",
            [
                ("Web Desktop · Sign-in", "web", pick(web.get("01-connect-desktop-dark"))),
                ("Web Desktop · PIN", "web", pick(web.get("03-linking-pin-dark"))),
                ("Desktop (Rune) · Sign-in", "desktop", desktop_dir / "d-login.png"),
                ("Desktop (Rune) · PIN", "desktop", desktop_dir / "pin.png"),
                ("Android · Sign-in", "android", android_dir / "01-connect.png"),
                ("Android · PIN", "android", android_dir / "02-pin.png"),
                ("iOS · Sign-in", "ios", ios_dir / "01-connect.png"),
                ("iOS · PIN", "ios", ios_dir / "02-pin.png"),
                ("Consoles 1080p · PIN", "consoles", consoles_dir / "tier2-pin.png"),
            ],
        ),
        (
            "compare-02-home.png",
            "Cross-Platform Compare · Home (Stress Catalog)",
            [
                ("Web Desktop · Home", "web", pick(web.get("05-home-desktop-dark"))),
                ("Web Mobile · Home", "web-mobile", pick(web.get("28-mobile-home-dark"))),
                ("Desktop (Rune) · Home", "desktop", desktop_dir / "d-home.png"),
                ("Android · Home", "android", android_dir / "03-home.png"),
                ("iOS · Home", "ios", ios_dir / "03-home.png"),
                ("Consoles 1080p · Home", "consoles", consoles_dir / "tier2-home.png"),
            ],
        ),
        (
            "compare-03-library-and-more.png",
            "Cross-Platform Compare · Library & Multi-Server More",
            [
                ("Web · Movies Library", "web", pick(web.get("15-library-movies-grid"))),
                ("Web · Sidebar More", "web", pick(web.get("07-sidebar-more-servers"))),
                ("Desktop · Movies Library", "desktop", desktop_dir / "d-lib-library.png"),
                ("Desktop · Sidebar More", "desktop", desktop_dir / "d-sidebar-more.png"),
                ("Android · Library", "android", android_dir / "06-library.png"),
                ("iOS · Library", "ios", ios_dir / "06-library.png"),
            ],
        ),
        (
            "compare-04-detail.png",
            "Cross-Platform Compare · Movie Detail (115-char Stress Title)",
            [
                ("Web Desktop · Detail", "web", pick(web.get("18-detail-movie-long"))),
                ("Web Mobile · Detail", "web-mobile", pick(web.get("30-mobile-detail-long"))),
                ("Desktop (Rune) · Detail", "desktop", desktop_dir / "movie-long.png"),
                ("Android · Detail", "android", android_dir / "04-detail-movie.png"),
                ("iOS · Detail", "ios", ios_dir / "04-detail-movie.png"),
                ("Consoles 1080p · Detail", "consoles", consoles_dir / "tier2-detail.png"),
            ],
        ),
        (
            "compare-05-player.png",
            "Cross-Platform Compare · Video Player Chrome",
            [
                ("Web Desktop · Player", "web", pick(web.get("19-player-solo-long-title"))),
                ("Web Mobile · Player", "web-mobile", pick(web.get("31-mobile-player-dark"))),
                ("Desktop (Rune) · Player", "desktop", desktop_dir / "d-player.png"),
                ("Android · Player", "android", android_dir / "05-player.png"),
                ("iOS · Player", "ios", ios_dir / "05-player.png"),
                ("Consoles 1080p · Player", "consoles", consoles_dir / "tier2-player.png"),
            ],
        ),
        (
            "compare-06-watch-together.png",
            "Cross-Platform Compare · Watch Together Room & Home Row",
            [
                ("Web · Lobby", "web", pick(web.get("23-watch-together-lobby"))),
                ("Desktop (Rune) · Room", "desktop", desktop_dir / "d-lobby.png"),
                ("Android · Room Sheet", "android", android_dir / "08-room.png"),
                ("Android · Home Room Row", "android", android_dir / "09-home-with-room.png"),
                ("iOS · Room", "ios", ios_dir / "08-room.png"),
                ("Consoles 1080p · Room", "consoles", consoles_dir / "tier2-room.png"),
            ],
        ),
        (
            "compare-07-light-mode.png",
            "Cross-Platform Compare · Light Mode",
            [
                ("Web Desktop · Home Light", "web", pick(web.get("06-home-desktop-light"))),
                ("Desktop (Rune) · Home Light", "desktop", desktop_dir / "d-home-light.png"),
                ("Android · Home Light", "android", android_dir / "10-home-light.png"),
                ("iOS · Home Light", "ios", ios_dir / "09-home-light.png"),
            ],
        ),
    ]

    for filename, title, entries in comparisons:
        existing = [e for e in entries if e[2].exists()]
        if not existing:
            continue
        out_path = sheets_dir / filename
        w, h = pack_grid(
            existing,
            out_path,
            sheet_title=f"{title} ({len(existing)} platforms)",
            max_cols=3,
            tile_w=720,
            max_h=680,
            accent_title=True,
        )
        summary.append({"sheet": str(out_path), "width": w, "height": h, "count": len(existing)})

    (root / "sheets-summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    for row in summary:
        print(f"  {Path(row['sheet']).name:36s} {row['width']}x{row['height']} ({row['count']} items)")
    if not summary:
        print(f"no captures found under {root} or {web_dir}; nothing was packed", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
