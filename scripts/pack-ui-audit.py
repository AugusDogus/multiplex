#!/usr/bin/env python3
"""
Pack harvested Tear DST UI audit frames and 1:1 crops into crisp, small contact sheets
optimized for vision-model design review (2-4 frames per sheet, plus zero-downscale 1:1 crop sheets).
"""

from __future__ import annotations

import json
import math
import sys
from collections import defaultdict
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

BG = (14, 15, 18)
CARD_BG = (24, 26, 31)
BORDER = (56, 60, 70)
TEXT_PRIMARY = (238, 240, 245)
TEXT_MUTED = (156, 163, 175)
ACCENT = (110, 168, 254)


def load_font(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    candidates = [
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    ]
    for path in candidates:
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def load_mono(size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    candidates = [
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf",
    ]
    for path in candidates:
        if Path(path).exists():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def load_frame_timeline(record_dir: Path) -> list[dict]:
    """Read Tear's native frames.jsonl inside recordDir in chronological order."""
    frames_jsonl = record_dir / "frames.jsonl"
    timeline: list[dict] = []
    if not frames_jsonl.exists():
        return timeline
    for line in frames_jsonl.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        row = json.loads(line)
        rel = row.get("file")
        if isinstance(rel, str):
            timeline.append(
                {
                    "seq": int(row.get("seq", len(timeline))),
                    "tNs": int(row.get("tNs", 0)),
                    "label": str(row.get("label", "")),
                    "path": record_dir / rel,
                }
            )
    return timeline


def match_frame(timeline: list[dict], rec: dict) -> Path | None:
    """Resolve a manifest record to its bit-exact PNG from Tear's native frames.jsonl."""
    frame_label = str(rec.get("frameLabel", ""))
    rec_id = str(rec.get("id", ""))
    # 1. Exact explicit ctx.frame("audit:<id>") or automatic act capture label match.
    for row in timeline:
        if row["label"] == frame_label or f'"id":"{rec_id}"' in row["label"]:
            return row["path"]
    # 2. Tear skips pushing a duplicate PNG when the frame is byte-identical to the prior
    #    frame at the same or earlier virtual clock timestamp; pick the first frame at the
    #    latest timestamp <= tNs so a subsequent action at the same tick never steals it.
    raw_t = rec.get("tNs")
    if raw_t is not None:
        target_t = int(raw_t)
        best: Path | None = None
        best_t = -1
        for row in timeline:
            if row["tNs"] <= target_t:
                if row["tNs"] > best_t:
                    best = row["path"]
                    best_t = row["tNs"]
            else:
                break
        if best is not None:
            return best
    return None


def pack_frames_sheet(
    records: list[tuple[dict, Path]],
    out_path: Path,
    sheet_title: str,
    max_cols: int = 2,
    tile_w: int = 1040,
) -> tuple[int, int]:
    font_title = load_font(22)
    font_label = load_font(16)
    font_meta = load_mono(13)

    gap = 20
    pad = 24
    sheet_header_h = 46
    tile_header_h = 44

    # Mobile-only sheets fit 4 columns nicely at native 390px width without upscaling!
    all_mobile = all(r["viewport"]["width"] <= 480 for r, _ in records)
    if all_mobile:
        cols = min(len(records), 4)
        target_w = 390
    else:
        cols = min(len(records), max_cols)
        target_w = tile_w

    rendered_tiles: list[tuple[dict, Image.Image]] = []
    for rec, img_path in records:
        img = Image.open(img_path).convert("RGB")
        if img.width > target_w:
            scale = target_w / img.width
            img = img.resize((target_w, max(1, round(img.height * scale))), Image.Resampling.LANCZOS)
        rendered_tiles.append((rec, img))

    rows = math.ceil(len(rendered_tiles) / cols)
    col_widths = [0] * cols
    row_heights = [0] * rows
    for idx, (_, img) in enumerate(rendered_tiles):
        r, c = divmod(idx, cols)
        col_widths[c] = max(col_widths[c], img.width + 2)
        row_heights[r] = max(row_heights[r], img.height + tile_header_h + 2)

    total_w = pad * 2 + sum(col_widths) + gap * max(0, cols - 1)
    total_h = pad * 2 + sheet_header_h + sum(row_heights) + gap * max(0, rows - 1)

    canvas = Image.new("RGB", (total_w, total_h), BG)
    draw = ImageDraw.Draw(canvas)
    draw.text((pad, pad), sheet_title, fill=TEXT_PRIMARY, font=font_title)

    y = pad + sheet_header_h
    for r in range(rows):
        x = pad
        for c in range(cols):
            idx = r * cols + c
            if idx >= len(rendered_tiles):
                continue
            rec, img = rendered_tiles[idx]
            card_w = img.width + 2
            card_h = img.height + tile_header_h + 2
            draw.rectangle([x, y, x + card_w - 1, y + card_h - 1], fill=CARD_BG, outline=BORDER, width=1)
            draw.text((x + 12, y + 7), f"[{rec['id']}] {rec['label']}", fill=TEXT_PRIMARY, font=font_label)
            meta = f"step {rec['step']}  |  {rec['viewport']['width']}x{rec['viewport']['height']}  |  {rec['theme']}  |  {rec['pathname']}"
            draw.text((x + 12, y + 25), meta, fill=TEXT_MUTED, font=font_meta)
            canvas.paste(img, (x + 1, y + tile_header_h + 1))
            x += col_widths[c] + gap
        y += row_heights[r] + gap

    canvas.save(out_path, optimize=True)
    return canvas.size


def pack_crops_sheet(
    crops: list[tuple[str, Image.Image]],
    out_path: Path,
    sheet_title: str,
    max_width: int = 2100,
) -> tuple[int, int]:
    """Place 1:1 crops with ZERO downscaling in a clean shelf layout."""
    font_title = load_font(22)
    font_label = load_mono(14)

    gap = 20
    pad = 24
    sheet_header_h = 46
    tile_header_h = 30

    loaded = crops
    if not loaded:
        return (0, 0)

    # Shelf-pack at 1:1 native resolution.
    rows: list[list[tuple[str, Image.Image]]] = []
    current_row: list[tuple[str, Image.Image]] = []
    current_w = 0
    usable_w = max_width - pad * 2
    for item in loaded:
        w = max(item[1].width + 2, 260)
        if current_row and current_w + gap + w > usable_w:
            rows.append(current_row)
            current_row = [item]
            current_w = w
        else:
            current_w = w if not current_row else current_w + gap + w
            current_row.append(item)
    if current_row:
        rows.append(current_row)

    row_widths = [
        sum(max(img.width + 2, 260) for _, img in row) + gap * max(0, len(row) - 1) for row in rows
    ]
    row_heights = [max(img.height + tile_header_h + 2 for _, img in row) for row in rows]

    total_w = max(max(row_widths) + pad * 2, 640)
    total_h = pad * 2 + sheet_header_h + sum(row_heights) + gap * max(0, len(rows) - 1)

    canvas = Image.new("RGB", (total_w, total_h), BG)
    draw = ImageDraw.Draw(canvas)
    draw.text((pad, pad), sheet_title, fill=ACCENT, font=font_title)

    y = pad + sheet_header_h
    for row, rh in zip(rows, row_heights):
        x = pad
        for title, img in row:
            card_w = max(img.width + 2, 260)
            card_h = img.height + tile_header_h + 2
            draw.rectangle([x, y, x + card_w - 1, y + card_h - 1], fill=CARD_BG, outline=BORDER, width=1)
            draw.text((x + 10, y + 7), f"{title} ({img.width}x{img.height} 1:1)", fill=TEXT_PRIMARY, font=font_label)
            canvas.paste(img, (x + 1, y + tile_header_h + 1))
            x += card_w + gap
        y += rh + gap

    canvas.save(out_path, optimize=True)
    return canvas.size


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: pack-ui-audit.py <audit-dir>", file=sys.stderr)
        return 2
    audit_dir = Path(sys.argv[1])
    manifest_path = audit_dir / "manifest.jsonl"
    if not manifest_path.exists():
        print(f"manifest not found: {manifest_path}", file=sys.stderr)
        return 1

    records: list[tuple[dict, Path]] = []
    missing = 0
    seen: set[str] = set()
    dir_timelines: dict[str, list[dict]] = {}
    for line in manifest_path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        rec = json.loads(line)
        if rec["id"] in seen:
            continue
        seen.add(rec["id"])
        rec_dir = rec.get("recordDir")
        img_path: Path | None = None
        if isinstance(rec_dir, str):
            if rec_dir not in dir_timelines:
                dir_timelines[rec_dir] = load_frame_timeline(Path(rec_dir))
            img_path = match_frame(dir_timelines[rec_dir], rec)
        if img_path is None and isinstance(rec.get("file"), str):
            img_path = audit_dir / rec["file"]
        if img_path is None or not img_path.exists():
            print(f"warning: missing frame for {rec['id']} (tNs={rec.get('tNs')})", file=sys.stderr)
            missing += 1
            continue
        records.append((rec, img_path))

    by_group: dict[str, list[tuple[dict, Path]]] = defaultdict(list)
    for rec, img_path in records:
        by_group[rec["group"]].append((rec, img_path))

    sheets_dir = audit_dir / "sheets"
    sheets_dir.mkdir(parents=True, exist_ok=True)

    summary: list[dict] = []
    for group in sorted(by_group.keys()):
        items = by_group[group]
        chunk_size = 4
        desktop_items = [(r, p) for r, p in items if r["viewport"]["width"] > 480]
        mobile_items = [(r, p) for r, p in items if r["viewport"]["width"] <= 480]
        buckets: list[tuple[str, list[tuple[dict, Path]]]] = []
        if desktop_items and mobile_items:
            buckets.append((f"{group}-desktop", desktop_items))
            buckets.append((f"{group}-mobile", mobile_items))
        else:
            buckets.append((group, items))

        for bucket_name, bucket_items in buckets:
            chunks = [bucket_items[i : i + chunk_size] for i in range(0, len(bucket_items), chunk_size)]
            for idx, chunk in enumerate(chunks):
                suffix = f"-p{idx + 1}" if len(chunks) > 1 else ""
                name = f"{bucket_name}{suffix}.png"
                out_path = sheets_dir / name
                w, h = pack_frames_sheet(
                    chunk,
                    out_path,
                    sheet_title=f"Multiplex Web UI Audit · {bucket_name}{suffix} ({len(chunk)} screens)",
                )
                summary.append({"sheet": str(out_path), "width": w, "height": h, "count": len(chunk)})

    # Slice dedicated 1:1 close-up crops straight from Tear's bit-exact PNGs.
    chrome_crops: list[tuple[str, Image.Image]] = []
    player_crops: list[tuple[str, Image.Image]] = []
    for rec, img_path in records:
        crops = rec.get("crops", [])
        if not crops:
            continue
        full = Image.open(img_path).convert("RGB")
        for crop in crops:
            x0 = max(0, min(full.width - 1, int(crop["x"])))
            y0 = max(0, min(full.height - 1, int(crop["y"])))
            x1 = max(x0 + 1, min(full.width, x0 + int(crop["width"])))
            y1 = max(y0 + 1, min(full.height, y0 + int(crop["height"])))
            sliced = full.crop((x0, y0, x1, y1))
            entry = (f"{rec['id']} · {crop['name']}", sliced)
            if "player" in rec["id"]:
                player_crops.append(entry)
            else:
                chrome_crops.append(entry)

    if chrome_crops:
        out_path = sheets_dir / "90-crops-1x1-chrome-and-menus.png"
        w, h = pack_crops_sheet(chrome_crops, out_path, "1:1 Native Crops · Shell, Search, Menus & Dialogs")
        summary.append({"sheet": str(out_path), "width": w, "height": h, "count": len(chrome_crops)})
    if player_crops:
        out_path = sheets_dir / "91-crops-1x1-player-corners.png"
        w, h = pack_crops_sheet(player_crops, out_path, "1:1 Native Crops · Player Corners, Controls & Settings")
        summary.append({"sheet": str(out_path), "width": w, "height": h, "count": len(player_crops)})

    (audit_dir / "sheets-summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    for row in summary:
        print(f"  {Path(row['sheet']).name:42s} {row['width']}x{row['height']} ({row['count']} items)")
    if missing or not records:
        print(
            f"{missing} of {len(seen)} audit frames are missing; the sheets hold only the other {len(records)}. "
            "Run the audit again.",
            file=sys.stderr,
        )
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
