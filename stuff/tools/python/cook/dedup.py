"""Texture deduplication analysis.

Scans the cooked texture staging tree (assets/textures/), fingerprints every
PNG with SHA-256 (content identity), records the byte sizes of the matching
PNG / PVR / DDS outputs, and persists the result in an SQLite database.

The analysis classifies each texture basename as:
  * common      - every occurrence across all folders is byte-identical, so a
                  single canonical copy in textures/cmon/ is safe.
  * collision   - the same basename exists in >1 folder with DIFFERENT content;
                  these can never be merged and must stay per-folder.

The report prints the dedup opportunity in file count and bytes per output
format (PNG for staging, PVR for Dreamcast, DDS/DXT for PC). This step does
NOT move, rename or rewrite anything.
"""

import os
import sys
import shutil
import hashlib
import sqlite3
import argparse
from collections import defaultdict

from lib import report
import config


# Canonical folder for relocated duplicate textures. Short on purpose:
# csurface_t.name is only 16 bytes, so the prefix should stay close to
# classic Q2 map-folder lengths (e.g. "e1u1/") to limit collision-side
# truncation of the texture basename.
DEDUP_TEXDIR = "cmon"


SCHEMA = """
CREATE TABLE IF NOT EXISTS texture (
    folder   TEXT NOT NULL,
    name     TEXT NOT NULL,
    sha256   TEXT NOT NULL,
    size_png INTEGER,
    size_pvr INTEGER,
    size_dds INTEGER,
    is_glow  INTEGER DEFAULT 0,
    PRIMARY KEY (folder, name)
);
CREATE INDEX IF NOT EXISTS idx_texture_sha256 ON texture(sha256);
CREATE INDEX IF NOT EXISTS idx_texture_name ON texture(name);
CREATE TABLE IF NOT EXISTS movable (
    name TEXT PRIMARY KEY
);
"""


def _sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def _scan_tree(staging: str) -> list[dict]:
    """Walk textures/ and fingerprint every PNG with its sibling sizes."""
    tex_dir = os.path.join(staging, "textures")
    rows = []
    if not os.path.isdir(tex_dir):
        return rows

    for root, _, files in os.walk(tex_dir):
        folder = os.path.relpath(root, tex_dir)
        folder = "" if folder == "." else folder
        for f in sorted(files):
            if not f.lower().endswith(".png"):
                continue
            stem = f[:-4]
            base = os.path.join(root, stem)
            pvr = base + ".pvr"
            dds = base + ".dds"
            rows.append({
                "folder": folder,
                "name": stem,
                "sha256": _sha256(os.path.join(root, f)),
                "size_png": os.path.getsize(os.path.join(root, f)),
                "size_pvr": os.path.getsize(pvr) if os.path.exists(pvr) else None,
                "size_dds": os.path.getsize(dds) if os.path.exists(dds) else None,
                "is_glow": 1 if stem.endswith("_glow") else 0,
            })
    return rows


def _build_db(rows: list[dict], db_path: str, movable=None):
    """Rebuild the texture table. `movable` is the snapshot of safe basenames
    persisted during `--apply`; when None the existing `movable` table is left
    untouched (so a plain analysis run never clobbers the applied snapshot)."""
    os.makedirs(os.path.dirname(db_path), exist_ok=True)
    conn = sqlite3.connect(db_path)
    try:
        conn.executescript(SCHEMA)
        conn.execute("DELETE FROM texture")
        conn.executemany(
            "INSERT INTO texture(folder, name, sha256, size_png, size_pvr, "
            "size_dds, is_glow) VALUES (:folder, :name, :sha256, :size_png, "
            ":size_pvr, :size_dds, :is_glow)",
            rows,
        )
        if movable is not None:
            conn.execute("DELETE FROM movable")
            if movable:
                conn.executemany("INSERT INTO movable(name) VALUES (?)",
                                 ((n,) for n in sorted(movable)))
        conn.commit()
    finally:
        conn.close()


def _classify(rows: list[dict]):
    """Group by basename; classify common vs collision. A basename is only a
    dedup opportunity when it appears in MORE than one folder."""
    by_name = defaultdict(list)
    for r in rows:
        by_name[r["name"]].append(r)

    common = {}       # name -> list[rows]  (dup across >1 folder, identical)
    collisions = {}   # name -> list[rows]  (dup across >1 folder, differs)
    unique = 0        # basenames that only exist in a single folder
    for name, group in by_name.items():
        if len(group) < 2:
            unique += 1
            continue
        hashes = {r["sha256"] for r in group}
        if len(hashes) == 1:
            common[name] = group
        else:
            collisions[name] = group
    return common, collisions, unique


def movable_from_rows(rows: list[dict]) -> set[str]:
    """Basenames safe to move to textures/cmon/ and rewrite in the mcbsp.

    A basename is movable only when EVERY occurrence (across folders) is
    byte-identical AND any partner texture it depends on is also movable:
      * a base texture needs its `_glow` twin to be common too (the glow is
        derived from the base name at runtime), otherwise rewriting the base
        to cmon/ would orphan a per-folder glow;
      * a `_glow` needs its base to be common too, for the same reason.
    """
    by_name = defaultdict(list)
    for r in rows:
        by_name[r["name"]].append(r)
    common = {n: g for n, g in by_name.items()
              if len(g) > 1 and len({r["sha256"] for r in g}) == 1}

    def partners(name: str) -> list[str]:
        ps = []
        if name.endswith("_glow") and (name[:-6] in by_name):
            ps.append(name[:-6])
        twin = name + "_glow"
        if twin in by_name:
            ps.append(twin)
        return ps

    # Textures with special engine-meaningful prefixes are never relocated:
    #   '*'   - brush water/lava/teleport (matched exactly, e.g. "*brwater")
    #   "sky" - skybox surfaces (matched by prefix in the impact code)
    # Rewriting them to cmon/ would change the runtime name and break those
    # name-based checks. This costs nothing today (no '*' texture dedups).
    def special(name: str) -> bool:
        return name.startswith("*") or name.startswith("sky")

    movable = {n for n in common if not special(n)
               and all(p in common and not special(p) for p in partners(n))}
    return movable


def read_movable_from_db(db_path: str) -> set[str]:
    """Load the movable basenames persisted in textures.db (the explicit
    `movable` table, which is stable regardless of the current file layout)."""
    if not os.path.exists(db_path):
        return set()
    conn = sqlite3.connect(db_path)
    try:
        return {n for (n,) in conn.execute("SELECT name FROM movable")}
    finally:
        conn.close()


def _fmt_savings(group: list[dict]):
    """Bytes freed by keeping a single canonical copy: the sum of the copies
    that would be deleted (group[1:]); the kept one is a pure relocation."""
    removable = len(group) - 1
    return {
        "files": removable,
        "png": sum(r["size_png"] or 0 for r in group[1:]),
        "pvr": sum(r["size_pvr"] or 0 for r in group[1:]) if any(r["size_pvr"] for r in group[1:]) else None,
        "dds": sum(r["size_dds"] or 0 for r in group[1:]) if any(r["size_dds"] for r in group[1:]) else None,
    }


def _apply_move(staging: str, mirror: str, movable: set[str], exts=("png", "pvr", "dds")):
    """Relocate one canonical copy of each movable basename into
    textures/{DEDUP_TEXDIR}/ (staging and mirror), deleting the per-folder duplicates.

    `movable` is the set of basenames whose every occurrence is identical AND
    whose glow partner is also movable, so the move can never orphan a glow.
    """
    common_stage = os.path.join(staging, "textures", DEDUP_TEXDIR)
    common_mirror = os.path.join(mirror, "baseq2", "textures", DEDUP_TEXDIR)

    # Group occurrences by basename.
    by_name = defaultdict(list)
    for root, _, files in os.walk(os.path.join(staging, "textures")):
        folder = os.path.relpath(root, os.path.join(staging, "textures"))
        folder = "" if folder == "." else folder
        if folder == DEDUP_TEXDIR:
            continue
        for f in files:
            stem, ext = os.path.splitext(f)
            if ext.lstrip(".") in exts and stem in movable:
                by_name[stem].append((folder, ext.lstrip(".")))

    moved = deleted = 0
    for stem, occ in sorted(by_name.items()):
        for folder, ext in occ:
            src_stage = os.path.join(staging, "textures", folder, stem + "." + ext)
            src_mirror = os.path.join(mirror, "baseq2", "textures", folder, stem + "." + ext)
            dst_stage = os.path.join(common_stage, stem + "." + ext)
            dst_mirror = os.path.join(common_mirror, stem + "." + ext)
            os.makedirs(common_stage, exist_ok=True)
            os.makedirs(common_mirror, exist_ok=True)
            if os.path.exists(src_stage):
                if not os.path.exists(dst_stage):
                    os.rename(src_stage, dst_stage)
                    moved += 1
                else:
                    os.remove(src_stage)
                    deleted += 1
            if os.path.exists(src_mirror):
                if not os.path.exists(dst_mirror):
                    os.rename(src_mirror, dst_mirror)
                else:
                    os.remove(src_mirror)

    return moved, deleted


def cmd_dedup(flags: dict):
    staging = str(flags.get("assets_dir") or config.cfg.ASSETS_DIR)
    db_path = str(flags.get("db") or (config.cfg.BUILD_DIR / "textures.db"))

    print("[DEDUP] Scanning staging textures...")
    rows = _scan_tree(staging)
    if not rows:
        print(f"  No PNG textures found under {staging}/textures")
        return

    movable = movable_from_rows(rows)
    if flags.get("apply"):
        _build_db(rows, db_path, movable)  # persist pre-move snapshot
        moved, deleted = _apply_move(staging, str(config.cfg.QUAKE2_DIR), movable)
        print(f"[DEDUP] Applied: {moved} moved to textures/{DEDUP_TEXDIR}/, {deleted} duplicates deleted")
        rows = _scan_tree(staging)
        _build_db(rows, db_path, None)  # rebuild texture table, keep movable snapshot

        # Moving glow twins to textures/cmon/ invalidates the pre-dedup
        # allowlist (which still named the old per-folder/common paths and
        # did not list the new cmon queries). Regenerate it now so maps
        # rewritten to cmon/<name> can still resolve <name>_glow.wal.
        from cook.glowlist import cmd_cook_glowlist
        cmd_cook_glowlist({"dir": staging, "force": True})
        stage_glow = os.path.join(staging, "textures", "glow.list")
        mirror_glow = os.path.join(str(config.cfg.QUAKE2_DIR),
                                  "baseq2", "textures", "glow.list")
        if os.path.exists(stage_glow) and os.path.isdir(os.path.dirname(mirror_glow)):
            shutil.copy2(stage_glow, mirror_glow)
    else:
        _build_db(rows, db_path, None)  # analysis only: never clobber the snapshot
    print(f"  Indexed {len(rows)} textures -> {db_path}")

    common, collisions, unique = _classify(rows)

    # ── Report ──
    print()
    print("=== Texture deduplication analysis ===")
    print(f"  Textures indexed        : {len(rows)}")
    print(f"  Unique basenames        : {unique}  (single folder, not dedup-able)")
    print(f"  Common-able basenames   : {len(common)}  (identical in >1 folder)")
    print(f"  Collision basenames     : {len(collisions)}  (never mergeable)")

    # Aggregate removable files + bytes per format.
    rem_files = 0
    sum_png = sum_pvr = sum_dds = 0
    common_glow_bases = 0
    per_folder = defaultdict(lambda: [0, 0])  # folder -> [removable, total files]

    for name, group in common.items():
        s = _fmt_savings(group)
        rem_files += s["files"]
        sum_png += s["png"] if s["png"] else 0
        if s["pvr"] is not None:
            sum_pvr += s["pvr"]
        if s["dds"] is not None:
            sum_dds += s["dds"]
        for r in group[1:]:
            per_folder[r["folder"]][0] += 1
        for r in group:
            per_folder[r["folder"]][1] += 1

    print()
    print("  Removable file copies   : %d (keep 1 canonical per basename)" % rem_files)
    print("  Staging (PNG) savings   : %s" % report.human_size(sum_png))
    print("  Dreamcast (PVR) savings : %s" % report.human_size(sum_pvr))
    print("  PC (DDS/DXT) savings    : %s" % report.human_size(sum_dds))

    # Glow risk for Option A: base common-able but its glow is not (or vice versa).
    names = set(common.keys())
    risky_glow = []
    for name in list(common.keys()):
        if not name.endswith("_glow"):
            twin = name + "_glow"
            if twin in names:
                common_glow_bases += 1
            elif twin in collisions:
                risky_glow.append(name)
    print("  Common bases with a common-able _glow twin: %d (safe for bake rewrite)" % common_glow_bases)
    if risky_glow:
        print("  WARNING - common base whose _glow is a COLLISION (bake rewrite would break the glow):")
        for n in sorted(risky_glow):
            print("    %s" % n)

    # Per-folder breakdown
    print()
    print("  Per-folder removable copies:")
    for folder in sorted(per_folder, key=lambda f: per_folder[f][0], reverse=True):
        rem, total = per_folder[folder]
        if rem:
            print("    %-8s removable=%d / total=%d" % (folder or "<root>", rem, total))

    # Collision list
    if collisions:
        print()
        print("  Collisions (same name, DIFFERENT content) - do NOT merge:")
        for name in sorted(collisions):
            folders = sorted({r["folder"] or "<root>" for r in collisions[name]})
            print("    %-24s in %s" % (name, ", ".join(folders)))

    if flags.get("json"):
        import json
        print(json.dumps({
            "indexed": len(rows),
            "unique": unique,
            "common": len(common),
            "collisions": len(collisions),
            "removable_files": rem_files,
            "savings_bytes": {"png": sum_png, "pvr": sum_pvr, "dds": sum_dds},
        }))
    return None


def main():
    parser = argparse.ArgumentParser(description="Makroncast texture dedup analysis")
    parser.add_argument("--db", default=None, help="Path to SQLite database (default build/textures.db)")
    parser.add_argument("--assets-dir", default=None, help="Staging assets dir (default ASSETS_DIR)")
    parser.add_argument("--json", action="store_true", help="Emit machine-readable summary as JSON")
    parser.add_argument("--apply", action="store_true", help=f"Move duplicates to textures/{DEDUP_TEXDIR}/ (staging + mirror)")
    args = parser.parse_args()
    cmd_dedup(vars(args))


if __name__ == "__main__":
    main()