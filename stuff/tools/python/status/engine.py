#!/usr/bin/env python3
"""mkdc status: read-only census of staging vs mirror trees.

Shows, per format group, how many files (and bytes) are sitting in
staging (gamedata/assets) vs the mirror (gamedata/quake2/baseq2),
plus mirror-root binaries and CDI images with sizes/dates.

Micro-tasks (see plan mkdc-tooling.md):
  M2.1 status: counts per group, bins, CDIs.
  M2.2 status --minimal: same census for gamedata/minimal.
"""

import json
import os
import sys
import time
from pathlib import Path

# ext -> short format label, mirroring model/formats.py FLAG_TO_FORMAT.
EXT_TO_FMT = {
    ".wal": "wal", ".pcx": "pcx", ".tga": "tga", ".png": "png",
    ".pvr": "pvr", ".dt": "dt", ".dds": "dxt",
    ".md2": "md2", ".mcmd2": "mcmd2", ".glowmask": "mcmd2",
    ".bsp": "bsp", ".ent": "ent", ".mcbsp": "mcbsp", ".flare": "flare",
    ".wav": "wav", ".ogg": "ogg", ".adpcm": "adpcm",
    ".cin": "cin", ".roq": "roq",
}
GROUPS = (
    ("textures", ("wal", "pcx", "tga", "png", "pvr", "dt", "dxt")),
    ("models", ("md2", "mcmd2")),
    ("maps", ("bsp", "ent", "mcbsp", "flare")),
    ("sound", ("wav", "ogg", "adpcm")),
    ("video", ("cin", "roq")),
)


def census(root: Path) -> dict:
    """Single walk: {fmt: [count, bytes]}, plus other-count/other-bytes."""
    counts = {fmt: [0, 0] for fmt in EXT_TO_FMT.values()}
    other = [0, 0]
    if not root.is_dir():
        return {"counts": counts, "other": other, "missing": True}
    for dirpath, _dirs, files in os.walk(str(root)):
        for f in files:
            fmt = EXT_TO_FMT.get(os.path.splitext(f)[1].lower())
            try:
                size = os.path.getsize(os.path.join(dirpath, f))
            except OSError:
                continue
            slot = counts[fmt] if fmt else other
            slot[0] += 1
            slot[1] += size
    return {"counts": counts, "other": other, "missing": False}


def _fmt_size(n: int) -> str:
    from lib.report import human_size
    return human_size(n)


def _tree_section(title: str, root: Path, data: dict) -> list:
    from lib.report import human_size
    lines = []
    if data["missing"]:
        return [f"== {title}: {root} (missing)"]
    counts = data["counts"]
    total_n = sum(c for c, _b in counts.values()) + data["other"][0]
    total_b = sum(b for _c, b in counts.values()) + data["other"][1]
    lines.append(f"== {title}: {root.name}/ — "
                 f"{total_n} files, {human_size(total_b)}")
    for gname, fmts in GROUPS:
        parts = []
        for fmt in fmts:
            n, b = counts[fmt]
            if n:
                parts.append(f"{fmt}:{n} ({human_size(b)})")
        if parts:
            lines.append(f"  {gname:<9} {' '.join(parts)}")
    if data["other"][0]:
        lines.append(f"  other     {data['other'][0]} files "
                     f"({human_size(data['other'][1])})")
    return lines


def _bins_section(mirror: Path) -> list:
    lines = ["== binaries (mirror root):"]
    bins = sorted(p for p in mirror.iterdir() if p.is_file()
                  and (p.suffix in (".bin", ".elf") or not p.suffix))
    if not bins:
        return lines + ["  (none)"]
    for p in bins:
        try:
            st = p.stat()
            lines.append(f"  {p.name}  {_fmt_size(st.st_size)}  "
                         f"{time.strftime('%Y-%m-%d %H:%M', time.localtime(st.st_mtime))}")
        except OSError:
            lines.append(f"  {p.name}  (unreadable)")
    return lines


def _cdis_section() -> list:
    from sync.cdi import direct_cdi_path
    from config import cfg
    from lib.mkconfig import default_snd

    lines = ["== discs:"]
    def_snd = default_snd(cfg.PROJECT_ROOT)
    for label, path in (("direct", direct_cdi_path(False, "pvr", "debug", def_snd)),
                        ("minimal", direct_cdi_path(True, "pvr", "debug", def_snd))):
        if path.exists():
            try:
                st = path.stat()
                lines.append(f"  {label:<8}{path.name}  {_fmt_size(st.st_size)}  "
                             f"{time.strftime('%Y-%m-%d %H:%M', time.localtime(st.st_mtime))}")
            except OSError:
                lines.append(f"  {label:<8}{path.name}  (unreadable)")
        else:
            lines.append(f"  {label:<8}(missing: {path.name})")
    return lines


def snapshot(minimal: bool = False) -> dict:
    from config import cfg

    if minimal:
        tree = cfg.QUAKE2_DIR.parent / "minimal"
        return {"mode": "minimal", "tree": str(tree),
                "census": census(tree)}
    return {"mode": "full",
            "staging": str(cfg.ASSETS_DIR),
            "staging_census": census(cfg.ASSETS_DIR),
            "mirror": str(cfg.QUAKE2_DIR / "baseq2"),
            "mirror_census": census(cfg.QUAKE2_DIR / "baseq2")}


def cmd_status(args: list):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc status [--minimal] [--json]")
        print("  Read-only census: staging vs mirror per format, bins, CDIs.")
        print("  Never modifies anything.")
        print()
        print("Examples:")
        print("  ./mkdc status")
        print("  ./mkdc status --minimal")
        print("  ./mkdc status --json")
        return

    minimal = "--minimal" in args
    as_json = "--json" in args
    unknown = [a for a in args if a not in ("--minimal", "--json")]
    if unknown:
        print(f"Error: unknown flag '{unknown[0]}'")
        sys.exit(1)

    from config import cfg

    snap = snapshot(minimal)
    if as_json:
        print(json.dumps(snap, indent=2))
        return

    if minimal:
        tree = Path(snap["tree"])
        print("\n".join(_tree_section("minimal tree", tree, snap["census"])))
        print("\n".join(_cdis_section()))
        return

    print("\n".join(_tree_section("staging", cfg.ASSETS_DIR,
                                 snap["staging_census"])))
    print("\n".join(_tree_section("mirror", cfg.QUAKE2_DIR / "baseq2",
                                 snap["mirror_census"])))
    if cfg.QUAKE2_DIR.is_dir():
        print("\n".join(_bins_section(cfg.QUAKE2_DIR)))
    else:
        print("== binaries (mirror root):\n  (no mirror dir)")
    print("\n".join(_cdis_section()))


if __name__ == "__main__":
    cmd_status(sys.argv[1:])
