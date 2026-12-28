#!/usr/bin/env python3
"""Writes the licenses of every crate in a Rust program, to go with the program.

Usage: rust-licenses.py <package> <target triple> <file>

Fails if a crate comes without its license text, so that none goes missing.
"""
import json
import pathlib
import re
import subprocess
import sys

NOT_TEXT = (".rs", ".toml", ".ttf", ".png", ".svg", ".deflate")
NAME = re.compile(r"licen[sc]e|copying|copyright|notice|\bofl\b", re.IGNORECASE)


def is_text(path: pathlib.Path) -> bool:
    return path.is_file() and NAME.search(path.name) is not None and path.suffix not in NOT_TEXT


def texts(crate: pathlib.Path, top: pathlib.Path) -> list[str]:
    """The license files in a crate. Without one for the crate itself, also those
    of the repository it is in, whose root is top."""
    found = [path for path in sorted(crate.rglob("*")) if is_text(path)]
    folder = crate
    while folder != top and not any(path.parent == folder for path in found):
        folder = folder.parent
        found += [path for path in sorted(folder.iterdir()) if is_text(path)]
    return [path.read_text(encoding="utf-8", errors="replace").strip() for path in found]


def main() -> None:
    package, target, out = sys.argv[1:]
    metadata = json.loads(
        subprocess.run(
            ["cargo", "metadata", "--format-version", "1", "--locked", "--filter-platform", target],
            check=True, stdout=subprocess.PIPE, text=True,
        ).stdout
    )
    packages = {entry["id"]: entry for entry in metadata["packages"]}
    nodes = {node["id"]: node for node in metadata["resolve"]["nodes"]}
    queue = [key for key, entry in packages.items() if entry["name"] == package]
    inside: set[str] = set()
    while queue:
        key = queue.pop()
        if key in inside:
            continue
        inside.add(key)
        # Not what only builds or tests it.
        queue += [
            dependency["pkg"]
            for dependency in nodes[key]["deps"]
            if any(kind["kind"] is None for kind in dependency["dep_kinds"])
        ]

    crates: dict[str, list[str]] = {}
    missing = []
    for entry in sorted((packages[key] for key in inside), key=lambda entry: entry["name"]):
        if entry["source"] is None:
            continue  # Our own, under LICENSE.md.
        crate = pathlib.Path(entry["manifest_path"]).parent
        # .../git/checkouts/<repository>/<commit>/... or .../registry/src/<index>/<crate>
        parts = crate.parts
        top = pathlib.Path(*parts[: parts.index("checkouts") + 3]) if "checkouts" in parts else crate
        found = texts(crate, top)
        if not found:
            missing.append(f'{entry["name"]} {entry["version"]} ({entry["license"]})')
        for text in found:
            crates.setdefault(text, []).append(
                f'{entry["name"]} {entry["version"]} ({entry["license"]}) {entry["repository"] or ""}'.strip()
            )
    if missing:
        sys.exit("No license text for: " + ", ".join(missing))
    line = "=" * 80
    with open(out, "w", encoding="utf-8") as file:
        file.write(f"Other people's code in {package}, and the licenses it is under.\n")
        for text, users in crates.items():
            file.write(f"\n{line}\n" + "\n".join(users) + f"\n{line}\n\n{text}\n")
    print(f"{len(inside)} crates, {len(crates)} different texts")


main()
