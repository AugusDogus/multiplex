#!/usr/bin/env python3
"""Fetch a real Plex Media Server catalog & artwork bundle for mpx-host-sim.

Authenticates against plex.tv using a token from MPX_PLEX_TOKEN (or stdin when
--stdin-token is passed), verifies an owned PMS via /identity over HTTPS
without sending any token to /identity, fetches newest Movies, TV Shows/Anime,
Live TV channels, Music/Audiobooks, and Photos, and writes:

  - <out_dir>/manifest.tsv
  - <out_dir>/tex_<id>.rgba  (LE uint32 width, LE uint32 height, RGBA8888 pixels)

Security: never logs, prints, or writes any Plex token or tokenized URL.
"""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import io
import json
import os
from pathlib import Path
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid
import xml.etree.ElementTree as ET
from typing import Any

from PIL import Image, ImageOps


PLEX_USER_URL = "https://clients.plex.tv/api/v2/user"
PLEX_RESOURCES_URL = "https://clients.plex.tv/api/v2/resources?includeHttps=1&includeRelay=1"
TOGETHER_ROOMS_URL = "https://together.plex.tv/rooms"
SHELF_DEFAULTS = (
    (0, "movie", "Movies"),
    (1, "show", "TV Shows"),
    (2, "livetv", "Live TV"),
    (3, "artist", "Music"),
    (4, "photo", "Photos"),
)
MAX_ITEMS_PER_SHELF = 6
MAX_IMAGE_BYTES = 16 * 1024 * 1024
DARK_CANVAS_RGBA = (20, 20, 20, 255)


def sanitize_tsv(value: str, max_len: int = 240) -> str:
    cleaned = " ".join(value.replace("\t", " ").replace("\r", " ").replace("\n", " ").split())
    if len(cleaned) > max_len:
        cleaned = cleaned[: max_len - 1].rstrip() + "…"
    return cleaned


def build_headers(client_id: str, token: str | None, accept: str = "application/json") -> dict[str, str]:
    headers = {
        "Accept": accept,
        "X-Plex-Product": "Multiplex",
        "X-Plex-Version": "2.0.0",
        "X-Plex-Platform": "Linux",
        "X-Plex-Device": "HostSim",
        "X-Plex-Device-Name": "Multiplex Console Host-Sim",
        "X-Plex-Client-Identifier": client_id,
    }
    if token:
        headers["X-Plex-Token"] = token
    return headers


def safe_url_label(url: str) -> str:
    parsed = urllib.parse.urlsplit(url)
    return f"{parsed.scheme}://{parsed.netloc}{parsed.path}"


def http_get_bytes(
    url: str,
    headers: dict[str, str],
    timeout: float,
    max_bytes: int = MAX_IMAGE_BYTES,
) -> bytes:
    req = urllib.request.Request(url, headers=headers, method="GET")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = resp.read(max_bytes + 1)
            if len(data) > max_bytes:
                raise RuntimeError(f"Response from {safe_url_label(url)} exceeded {max_bytes} bytes")
            return data
    except urllib.error.HTTPError as exc:
        raise RuntimeError(f"HTTP {exc.code} for {safe_url_label(url)}") from None
    except urllib.error.URLError as exc:
        raise RuntimeError(f"Network error for {safe_url_label(url)}: {exc.reason}") from None


def http_get_json(url: str, headers: dict[str, str], timeout: float) -> Any:
    raw = http_get_bytes(url, headers=headers, timeout=timeout, max_bytes=8 * 1024 * 1024)
    try:
        return json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise RuntimeError(f"Invalid JSON from {safe_url_label(url)}: {exc}") from None


def verify_pms_identity(base_uri: str, expected_machine_id: str, client_id: str, timeout: float) -> bool:
    """Verify /identity machineIdentifier over HTTPS without sending any token."""
    parsed = urllib.parse.urlsplit(base_uri)
    if parsed.scheme != "https" or not parsed.netloc:
        return False
    url = f"{parsed.scheme}://{parsed.netloc}/identity"
    # Explicitly pass token=None so credentials are never sent before verification.
    headers = build_headers(client_id, token=None, accept="application/json")
    try:
        raw = http_get_bytes(url, headers=headers, timeout=min(timeout, 4.0), max_bytes=256 * 1024)
    except RuntimeError:
        return False

    observed: str | None = None
    try:
        payload = json.loads(raw.decode("utf-8"))
        mc = payload.get("MediaContainer") if isinstance(payload, dict) else None
        if isinstance(mc, dict) and isinstance(mc.get("machineIdentifier"), str):
            observed = mc["machineIdentifier"]
    except (UnicodeDecodeError, json.JSONDecodeError):
        try:
            root = ET.fromstring(raw)
            mid = root.attrib.get("machineIdentifier")
            if isinstance(mid, str):
                observed = mid
        except ET.ParseError:
            return False

    return observed == expected_machine_id


def discover_server(
    resources: list[dict[str, Any]],
    account_token: str,
    client_id: str,
    timeout: float,
) -> tuple[str, str, str]:
    """Select owned server first, verify /identity over HTTPS, return (name, uri, token)."""
    servers = [
        res
        for res in resources
        if isinstance(res, dict)
        and "server" in str(res.get("provides", "")).split(",")
        and isinstance(res.get("clientIdentifier"), str)
        and res["clientIdentifier"]
    ]
    servers.sort(key=lambda r: (not bool(r.get("owned")), str(r.get("name", ""))))

    for server in servers:
        machine_id = str(server["clientIdentifier"])
        name = str(server.get("name") or "Plex Media Server")
        server_token = str(server.get("accessToken") or account_token)
        raw_conns = server.get("connections")
        if not isinstance(raw_conns, list):
            continue

        https_conns = [
            c
            for c in raw_conns
            if isinstance(c, dict)
            and isinstance(c.get("uri"), str)
            and c["uri"].startswith("https://")
        ]
        # Prefer non-relay local, then non-relay remote, then relay.
        https_conns.sort(key=lambda c: (bool(c.get("relay")), not bool(c.get("local"))))

        for conn in https_conns:
            uri = str(conn["uri"]).rstrip("/")
            if verify_pms_identity(uri, machine_id, client_id, timeout):
                return name, uri, server_token

    raise RuntimeError("No reachable HTTPS Plex Media Server passed /identity machineIdentifier verification")


def format_duration_ms(duration_ms: Any) -> str:
    if not isinstance(duration_ms, (int, float)) or duration_ms <= 0:
        return ""
    total_mins = int(round(duration_ms / 60000.0))
    if total_mins <= 0:
        return ""
    hours, mins = divmod(total_mins, 60)
    if hours > 0:
        return f"{hours}h {mins:02d}m"
    return f"{mins}m"


def format_resolution(item: dict[str, Any]) -> str:
    media_list = item.get("Media")
    if not isinstance(media_list, list) or not media_list:
        return ""
    first = media_list[0]
    if not isinstance(first, dict):
        return ""
    res = first.get("videoResolution")
    if isinstance(res, str) and res:
        if res.lower() == "4k":
            return "4K"
        if res.isdigit():
            return f"{res}p"
        return res.upper()
    return ""


def first_genre(item: dict[str, Any]) -> str:
    genres = item.get("Genre")
    if isinstance(genres, list) and genres:
        first = genres[0]
        if isinstance(first, dict) and isinstance(first.get("tag"), str):
            return first["tag"]
    return ""


def compute_progress(item: dict[str, Any], media_type: str) -> int:
    if media_type == "show":
        leaf = item.get("leafCount")
        viewed = item.get("viewedLeafCount")
        if isinstance(leaf, (int, float)) and leaf > 0 and isinstance(viewed, (int, float)) and viewed > 0:
            return max(0, min(100, int(round((viewed / leaf) * 100.0))))
        return 0
    dur = item.get("duration")
    offset = item.get("viewOffset")
    if isinstance(dur, (int, float)) and dur > 0 and isinstance(offset, (int, float)) and offset > 0:
        return max(0, min(100, int(round((offset / dur) * 100.0))))
    return 0


def format_library_item(item: dict[str, Any], media_type: str) -> tuple[str, str, str, str, int]:
    title = sanitize_tsv(str(item.get("title") or "Untitled"), 47)
    year = str(item["year"]) if isinstance(item.get("year"), int) else ""
    dur = format_duration_ms(item.get("duration"))
    genre = first_genre(item)
    res = format_resolution(item)
    synopsis = sanitize_tsv(str(item.get("summary") or ""), 200)
    progress = compute_progress(item, media_type)

    if media_type == "movie":
        sub_parts = [p for p in (year, dur) if p]
        meta_parts = [p for p in (year, genre, dur, res or "Direct Play") if p]
    elif media_type == "show":
        seasons = item.get("childCount")
        episodes = item.get("leafCount")
        count_str = ""
        if isinstance(seasons, int) and seasons > 0:
            count_str = f"{seasons} Season" if seasons == 1 else f"{seasons} Seasons"
        elif isinstance(episodes, int) and episodes > 0:
            count_str = f"{episodes} Episodes"
        sub_parts = [p for p in (year, count_str) if p]
        meta_parts = [p for p in ("Series", year, genre, count_str) if p]
    elif media_type == "artist":
        parent = sanitize_tsv(str(item.get("parentTitle") or ""), 32)
        sub_parts = [p for p in (parent or genre or year, "Audio") if p]
        meta_parts = [p for p in ("Music", genre, year) if p]
    else:
        sub_parts = [p for p in (year, "Photo") if p]
        meta_parts = [p for p in ("Photos", year, "Direct") if p]

    subtitle = sanitize_tsv(" · ".join(sub_parts) if sub_parts else "Plex Library", 47)
    meta = sanitize_tsv(" · ".join(meta_parts) if meta_parts else subtitle, 71)
    return title, subtitle, meta, synopsis, progress


def is_safe_pms_path(path: str) -> bool:
    if not path or not path.startswith("/") or path.startswith("//"):
        return False
    if "\\" in path or "x-plex-token" in path.lower():
        return False
    return True


def fetch_pms_image(
    server_uri: str,
    server_token: str,
    client_id: str,
    art_path: str,
    width: int,
    height: int,
    timeout: float,
) -> Image.Image | None:
    if is_safe_pms_path(art_path):
        query = urllib.parse.urlencode(
            {
                "width": str(width),
                "height": str(height),
                "minSize": "1",
                "upscale": "1",
                "url": art_path,
            }
        )
        url = f"{server_uri}/photo/:/transcode?{query}"
        headers = build_headers(client_id, server_token, accept="image/jpeg, image/png, image/webp")
    elif art_path.startswith("https://") and "x-plex-token" not in art_path.lower():
        # External EPG channel logos: never attach any Plex token.
        url = art_path
        headers = {"Accept": "image/jpeg, image/png, image/webp"}
    else:
        return None

    try:
        raw = http_get_bytes(url, headers=headers, timeout=timeout, max_bytes=MAX_IMAGE_BYTES)
        with Image.open(io.BytesIO(raw)) as opened:
            return opened.convert("RGBA")
    except Exception:
        return None


def write_rgba_file(out_path: Path, img: Image.Image, target_size: tuple[int, int]) -> None:
    fitted = ImageOps.fit(img.convert("RGBA"), target_size, method=Image.Resampling.LANCZOS)
    bg = Image.new("RGBA", target_size, DARK_CANVAS_RGBA)
    composited = Image.alpha_composite(bg, fitted)
    w, h = composited.size
    header = struct.pack("<II", w, h)
    tmp_path = out_path.with_suffix(".rgba.tmp")
    tmp_path.write_bytes(header + composited.tobytes())
    tmp_path.replace(out_path)


def poster_size_for_shelf(shelf_idx: int) -> tuple[int, int]:
    if shelf_idx in (0, 1):
        return (200, 300)
    if shelf_idx == 3:
        return (240, 240)
    return (320, 180)


def fetch_live_tv_channels(
    server_uri: str,
    server_token: str,
    client_id: str,
    timeout: float,
) -> list[dict[str, Any]]:
    headers = build_headers(client_id, server_token)
    try:
        dvrs_json = http_get_json(f"{server_uri}/livetv/dvrs", headers=headers, timeout=timeout)
    except RuntimeError:
        return []

    mc = dvrs_json.get("MediaContainer") if isinstance(dvrs_json, dict) else None
    dvrs = mc.get("Dvr") if isinstance(mc, dict) else None
    if not isinstance(dvrs, list):
        return []

    channels: list[dict[str, Any]] = []
    seen_ids: set[str] = set()
    for dvr in dvrs:
        if not isinstance(dvr, dict):
            continue
        lineup = dvr.get("lineup")
        if not isinstance(lineup, str) or not lineup:
            continue
        query = urllib.parse.urlencode({"lineup": lineup})
        try:
            ch_json = http_get_json(
                f"{server_uri}/livetv/epg/channels?{query}",
                headers=headers,
                timeout=timeout,
            )
        except RuntimeError:
            continue
        ch_mc = ch_json.get("MediaContainer") if isinstance(ch_json, dict) else None
        raw_channels = ch_mc.get("Channel") if isinstance(ch_mc, dict) else None
        if not isinstance(raw_channels, list):
            continue
        for ch in raw_channels:
            if not isinstance(ch, dict):
                continue
            cid = str(ch.get("id") or ch.get("key") or ch.get("identifier") or ch.get("title") or "")
            if not cid or cid in seen_ids:
                continue
            seen_ids.add(cid)
            channels.append(ch)

    # Prefer channels with logos and channel numbers first.
    channels.sort(
        key=lambda c: (
            0 if isinstance(c.get("thumb"), str) and c["thumb"] else 1,
            0 if (c.get("vcn") or c.get("channelVcn")) else 1,
        )
    )
    return channels[:MAX_ITEMS_PER_SHELF]


def fetch_together_room(
    room_id: str,
    account_token: str,
    client_id: str,
    timeout: float,
) -> dict[str, Any]:
    encoded_id = urllib.parse.quote(room_id, safe="")
    url = f"{TOGETHER_ROOMS_URL}/{encoded_id}"
    headers = build_headers(client_id, account_token)
    payload = http_get_json(url, headers=headers, timeout=timeout)
    if not isinstance(payload, dict) or not isinstance(payload.get("id"), str):
        raise RuntimeError(f"Unexpected together.plex.tv room payload for {room_id!r}")
    return payload


def resolve_shelf_heading(
    matched_sections: list[dict[str, Any]],
    selected_entries: list[tuple[dict[str, Any], str]],
    default_title: str,
) -> str:
    """Return an honest shelf heading without mislabeling pooled sections.

    When items come from multiple Plex sections (e.g. Anime + TV Shows), label
    the pooled shelf with the shared category default ("TV Shows") rather than
    arbitrarily adopting matched_sections[0]'s title.
    """
    contributing = {sec_title for _, sec_title in selected_entries if sec_title}
    if len(contributing) == 1:
        return sanitize_tsv(next(iter(contributing)), 31) or default_title
    if len(contributing) > 1:
        return default_title
    if len(matched_sections) == 1:
        only_title = sanitize_tsv(str(matched_sections[0].get("title") or ""), 31)
        if only_title:
            return only_title
    return default_title


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Fetch a live Plex Media Server bundle for apps/consoles/host-sim."
    )
    parser.add_argument("out_dir", help="Output directory for manifest.tsv and tex_<id>.rgba files")
    parser.add_argument(
        "--stdin-token",
        action="store_true",
        help="Read Plex token from stdin instead of MPX_PLEX_TOKEN environment variable",
    )
    parser.add_argument(
        "--client-id",
        default=None,
        help="Optional X-Plex-Client-Identifier (defaults to a random UUID)",
    )
    parser.add_argument(
        "--room-id",
        default=None,
        help="Optional together.plex.tv Watch Together room ID to load live room seats",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=10.0,
        help="HTTP timeout in seconds (default: 10.0)",
    )
    args = parser.parse_args()

    if args.stdin_token:
        account_token = sys.stdin.read().strip()
    else:
        account_token = os.environ.get("MPX_PLEX_TOKEN", "").strip()

    if not account_token:
        print(
            "ERROR: Plex token missing. Set MPX_PLEX_TOKEN or pass --stdin-token.",
            file=sys.stderr,
        )
        return 1

    client_id = args.client_id or f"mpx-host-sim-{uuid.uuid4()}"
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    account_headers = build_headers(client_id, account_token)
    try:
        user_json = http_get_json(PLEX_USER_URL, headers=account_headers, timeout=args.timeout)
        resources_json = http_get_json(PLEX_RESOURCES_URL, headers=account_headers, timeout=args.timeout)
    except RuntimeError as exc:
        print(f"ERROR: plex.tv authentication failed: {exc}", file=sys.stderr)
        return 1

    user_name = "Viewer"
    if isinstance(user_json, dict):
        user_name = sanitize_tsv(
            str(user_json.get("title") or user_json.get("username") or "Viewer"),
            48,
        )

    if not isinstance(resources_json, list):
        print("ERROR: unexpected /api/v2/resources response shape", file=sys.stderr)
        return 1

    try:
        server_name, server_uri, server_token = discover_server(
            resources_json, account_token, client_id, args.timeout
        )
    except RuntimeError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    server_name = sanitize_tsv(server_name, 48)
    pms_headers = build_headers(client_id, server_token)

    try:
        sections_json = http_get_json(f"{server_uri}/library/sections", headers=pms_headers, timeout=args.timeout)
    except RuntimeError as exc:
        print(f"ERROR: failed to list library sections: {exc}", file=sys.stderr)
        return 1

    sec_mc = sections_json.get("MediaContainer") if isinstance(sections_json, dict) else None
    raw_sections = sec_mc.get("Directory") if isinstance(sec_mc, dict) else None
    sections_by_type: dict[str, list[dict[str, Any]]] = {}
    if isinstance(raw_sections, list):
        for sec in raw_sections:
            if not isinstance(sec, dict):
                continue
            stype = str(sec.get("type") or "")
            if stype:
                sections_by_type.setdefault(stype, []).append(sec)

    shelf_headings: dict[int, str] = {idx: default_title for idx, _, default_title in SHELF_DEFAULTS}
    shelf_items: dict[int, list[dict[str, Any]]] = {idx: [] for idx, _, _ in SHELF_DEFAULTS}

    for shelf_idx, plex_type, default_title in SHELF_DEFAULTS:
        if plex_type == "livetv":
            channels = fetch_live_tv_channels(server_uri, server_token, client_id, args.timeout)
            for idx, ch in enumerate(channels):
                vcn = str(ch.get("vcn") or ch.get("channelVcn") or "").strip()
                call_sign = sanitize_tsv(str(ch.get("callSign") or ""), 20)
                raw_title = sanitize_tsv(str(ch.get("title") or call_sign or f"Channel {idx + 1}"), 47)
                title = sanitize_tsv(f"CH {vcn} {call_sign or raw_title}".strip(), 47) if vcn else raw_title
                subtitle = sanitize_tsv(call_sign or raw_title, 47)
                meta = sanitize_tsv(f"Live TV · {raw_title}", 71)
                poster_id = (shelf_idx + 1) * 100 + (idx + 1)
                backdrop_id = poster_id + 1000
                thumb = ch.get("thumb") if isinstance(ch.get("thumb"), str) else ""
                shelf_items[shelf_idx].append(
                    {
                        "title": title,
                        "subtitle": subtitle,
                        "meta": meta,
                        "synopsis": "",
                        "progress": 0,
                        "poster_id": poster_id,
                        "backdrop_id": backdrop_id,
                        "thumb": thumb,
                        "art": thumb,
                    }
                )
            continue

        matched_sections = sections_by_type.get(plex_type, [])

        collected: list[tuple[dict[str, Any], str]] = []
        seen_keys: set[str] = set()
        for sec in matched_sections[:4]:
            sec_key = urllib.parse.quote(str(sec.get("key") or ""), safe="")
            if not sec_key:
                continue
            sec_title = sanitize_tsv(str(sec.get("title") or default_title), 31)
            path = (
                f"/library/sections/{sec_key}/all"
                f"?sort=addedAt:desc&X-Plex-Container-Start=0&X-Plex-Container-Size={MAX_ITEMS_PER_SHELF}"
            )
            try:
                data = http_get_json(f"{server_uri}{path}", headers=pms_headers, timeout=args.timeout)
            except RuntimeError:
                continue
            mc = data.get("MediaContainer") if isinstance(data, dict) else None
            meta_list = mc.get("Metadata") if isinstance(mc, dict) else None
            if not isinstance(meta_list, list):
                continue
            for item in meta_list:
                if not isinstance(item, dict):
                    continue
                rk = str(item.get("ratingKey") or item.get("key") or item.get("title") or "")
                if not rk or rk in seen_keys:
                    continue
                seen_keys.add(rk)
                collected.append((item, sec_title))

        collected.sort(
            key=lambda entry: (
                int(entry[0].get("addedAt"))
                if isinstance(entry[0].get("addedAt"), (int, float))
                else 0
            ),
            reverse=True,
        )
        selected = collected[:MAX_ITEMS_PER_SHELF]
        shelf_headings[shelf_idx] = resolve_shelf_heading(
            matched_sections, selected, default_title
        )
        for idx, (item, _sec_title) in enumerate(selected):
            title, subtitle, meta, synopsis, progress = format_library_item(item, plex_type)
            poster_id = (shelf_idx + 1) * 100 + (idx + 1)
            backdrop_id = poster_id + 1000
            thumb = item.get("thumb") if isinstance(item.get("thumb"), str) else ""
            art = item.get("art") if isinstance(item.get("art"), str) else ""
            shelf_items[shelf_idx].append(
                {
                    "title": title,
                    "subtitle": subtitle,
                    "meta": meta,
                    "synopsis": synopsis,
                    "progress": progress,
                    "poster_id": poster_id,
                    "backdrop_id": backdrop_id,
                    "thumb": thumb,
                    "art": art,
                }
            )

    # Identify featured item (first item on first non-empty shelf, preferring Movies).
    featured_item: dict[str, Any] | None = None
    for shelf_idx in range(5):
        if shelf_items[shelf_idx]:
            featured_item = shelf_items[shelf_idx][0]
            break

    # Queue image downloads: posters for every item + backdrops (1280x720 featured, 640x360 others).
    download_jobs: list[tuple[int, str, tuple[int, int]]] = []
    for shelf_idx in range(5):
        psize = poster_size_for_shelf(shelf_idx)
        for item in shelf_items[shelf_idx]:
            if item["thumb"]:
                download_jobs.append((item["poster_id"], item["thumb"], psize))
            art_src = item["art"]
            if not art_src and item is featured_item and item["thumb"]:
                art_src = item["thumb"]
            if art_src:
                bsize = (1280, 720) if item is featured_item else (640, 360)
                download_jobs.append((item["backdrop_id"], art_src, bsize))

    written_textures = 0

    def _run_job(job: tuple[int, str, tuple[int, int]]) -> bool:
        tex_id, src_path, size = job
        img = fetch_pms_image(
            server_uri,
            server_token,
            client_id,
            src_path,
            size[0],
            size[1],
            args.timeout,
        )
        if img is None:
            return False
        write_rgba_file(out_dir / f"tex_{tex_id}.rgba", img, size)
        return True

    with ThreadPoolExecutor(max_workers=6) as pool:
        futures = [pool.submit(_run_job, job) for job in download_jobs]
        for fut in as_completed(futures):
            try:
                if fut.result():
                    written_textures += 1
            except Exception:
                pass

    lines: list[str] = [f"SERVER\t{server_name}\t{user_name}"]
    for shelf_idx in range(5):
        lines.append(f"SHELF\t{shelf_idx}\t{sanitize_tsv(shelf_headings[shelf_idx], 31)}")
    for shelf_idx in range(5):
        for item in shelf_items[shelf_idx]:
            lines.append(
                "\t".join(
                    (
                        "ITEM",
                        str(shelf_idx),
                        item["title"],
                        item["subtitle"],
                        item["meta"],
                        item["synopsis"],
                        str(item["progress"]),
                        str(item["poster_id"]),
                        str(item["backdrop_id"]),
                    )
                )
            )
    live_room: dict[str, Any] | None = None
    if args.room_id:
        try:
            live_room = fetch_together_room(args.room_id, account_token, client_id, args.timeout)
        except RuntimeError as exc:
            print(f"ERROR: failed to load Watch Together room {args.room_id!r}: {exc}", file=sys.stderr)
            return 1

    if live_room is not None:
        room_code = sanitize_tsv(str(live_room.get("id") or args.room_id), 15)
        room_title = sanitize_tsv(
            str(live_room.get("title") or (featured_item["title"] if featured_item else "Watch Together")),
            47,
        )
        lines.append(f"ROOM\t{room_code}\t{room_title}\t0\tlive")
        raw_users = live_room.get("users")
        if isinstance(raw_users, list):
            for u_idx, user in enumerate(raw_users[:8]):
                if not isinstance(user, dict):
                    continue
                uid = user.get("id")
                uid_int = int(uid) if isinstance(uid, int) and uid >= 0 else (1000 + u_idx)
                uname = sanitize_tsv(str(user.get("title") or f"Viewer {u_idx + 1}"), 23)
                can_create = 1 if u_idx == 0 else 0
                lines.append(f"SEAT\t{uid_int}\t{uname}\t{can_create}\t1")
    elif featured_item is not None:
        # Honest local room preview when no real --room-id from together.plex.tv is provided.
        lines.append(f"ROOM\tLocal Room\t{featured_item['title']}\t0\tpreview")

    manifest_path = out_dir / "manifest.tsv"
    tmp_manifest = out_dir / "manifest.tsv.tmp"
    tmp_manifest.write_text("\n".join(lines) + "\n", encoding="utf-8")
    tmp_manifest.replace(manifest_path)

    total_items = sum(len(v) for v in shelf_items.values())
    print(
        f"Live bundle ready in {out_dir}: server={server_name!r}, user={user_name!r}, "
        f"items={total_items}, textures={written_textures}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
