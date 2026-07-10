#!/usr/bin/env python3
"""Mirror sync: copy assets from staging to output mirrors with format filtering."""

import os
import sys
import shutil
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config
from assets_cfg import cmd_sync_cfg


# ── Extension maps ──

EXTS_Q2   = {".wal", ".pcx", ".tga", ".bsp", ".md2", ".wav", ".ogg", ".cin"}
EXTS_PNG  = {".png"}
EXTS_DDS  = {".dds"}
EXTS_ADPCM = {".adpcm"}
EXTS_ROQ  = {".roq"}
EXTS_CFG  = {".cfg", ".menu", ".lst"}
SKIP_EXTS = {".py", ".sh", ".psd", ".xcf"}


# ── Helpers ──

def _ext_set_for_flags(flags: dict) -> set:
    """Build the set of extensions to copy based on flags."""
    exts = set()
    if flags.get("q2"):
        exts |= EXTS_Q2
    if flags.get("png"):
        exts |= EXTS_PNG
    if flags.get("dxt"):
        exts |= EXTS_DDS
    if flags.get("adpcm"):
        exts |= EXTS_ADPCM
    if flags.get("roq"):
        exts |= EXTS_ROQ
    return exts


def _copy_file(src: str, dst: str):
    """Copy a single file, creating parent dirs."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def _lowercase_tree(root: str):
    """Recursively lowercase files and dirs."""
    for parent, dirs, files in os.walk(root, topdown=False):
        for name in files:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst:
                if os.path.exists(dst):
                    os.remove(src)
                else:
                    os.rename(src, dst)
        for name in dirs:
            src = os.path.join(parent, name)
            dst = os.path.join(parent, name.lower())
            if src != dst and not os.path.exists(dst):
                os.rename(src, dst)


# ── Manifest mode ──

def _sync_from_manifest(staging_dir: str, out_dir: Path, manifest_path: str):
    """Copy files listed in manifest from staging to mirror."""
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    print(f"[SYNC] Manifest: {manifest_path}")
    with open(manifest_path) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue

            src = os.path.join(staging_dir, line)
            dst = os.path.join(str(baseq2_dir), line)

            if line.endswith("/"):
                if os.path.isdir(src):
                    if os.path.exists(dst):
                        shutil.rmtree(dst)
                    shutil.copytree(src, dst)
                    print(f"  [DIR]  {line}")
                else:
                    print(f"  [WARN] Directory {line} not found")
            else:
                if os.path.exists(src):
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    shutil.copy2(src, dst)
                    print(f"  [FILE] {line}")
                else:
                    print(f"  [WARN] File {line} not found")

    print("[SYNC] Manifest done.")


# ── Explicit mode (format flags) ──

def _walk_and_copy(staging_dir: str, out_dir: Path, exts: set, subdirs: list = None):
    """Walk staging_dir and copy files matching exts to mirror."""
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    if subdirs:
        dirs = [os.path.join(staging_dir, s) for s in subdirs]
    else:
        dirs = [staging_dir]

    count = 0
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for root, _, files in os.walk(d):
            for f in files:
                ext = os.path.splitext(f)[1].lower()
                if ext in SKIP_EXTS:
                    continue
                if ext not in exts:
                    continue
                rel = os.path.relpath(os.path.join(root, f), staging_dir)
                src = os.path.join(root, f)
                dst = os.path.join(str(baseq2_dir), rel)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)
                count += 1

    print(f"  Copied {count} files matching {exts}")
    return count


# ── Main ──

def cmd_sync(flags: dict):
    """Dispatch sync based on flags."""
    type_ = flags.get("type", "debug")
    out_dir = config.Q2RELEASE_DIR if type_ == "release" else config.Q2DEBUG_DIR
    staging_dir = str(config.ASSETS_DIR)

    # ── Manifest mode (no format flags) ──
    has_format = any(flags.get(k) for k in ("tex", "snd", "vid", "cfg", "bench"))
    if not has_format:
        if flags.get("manifest"):
            manifest = flags["manifest"]
        else:
            manifest = str(config.DEV_ASSETS_MANIFEST if type_ == "debug"
                          else config.RELEASE_ASSETS_MANIFEST)
        _sync_from_manifest(staging_dir, out_dir, manifest)
        # Always inject configs
        cmd_sync_cfg({"type": type_})
        if flags.get("lowercase"):
            _lowercase_tree(str(out_dir))
        return

    # ── Explicit mode ──
    if flags.get("tex"):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts)

    if flags.get("snd"):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, subdirs=["sound", "music"])

    if flags.get("vid"):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, subdirs=["video"])

    if flags.get("cfg"):
        cmd_sync_cfg({"type": type_})

    if flags.get("bench"):
        _sync_benchmarks(out_dir)

    if flags.get("lowercase"):
        _lowercase_tree(str(out_dir))

    print("[SYNC] Done.")


def _sync_benchmarks(out_dir: Path):
    """Copy benchmark maps from stuff/benchmaps/maps/."""
    src_dir = config.STUFF_DIR / "benchmaps/maps"
    dst_dir = out_dir / "baseq2/maps"
    if not src_dir.exists():
        print("  [BENCH] No benchmark maps found")
        return
    dst_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for f in src_dir.iterdir():
        if f.suffix in (".bsp", ".dm2"):
            shutil.copy2(str(f), str(dst_dir / f.name))
            count += 1
    print(f"  [BENCH] Copied {count} benchmark files")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Mirror Sync")
    # Mode
    parser.add_argument("--manifest", help="Use custom manifest file")
    parser.add_argument("--lowercase", action="store_true")
    parser.add_argument("--type", default="debug", choices=["debug", "release"])
    # Asset types
    parser.add_argument("--tex", action="store_true")
    parser.add_argument("--snd", action="store_true")
    parser.add_argument("--vid", action="store_true")
    parser.add_argument("--cfg", action="store_true")
    parser.add_argument("--bench", action="store_true")
    # Format filters
    parser.add_argument("--q2", action="store_true")
    parser.add_argument("--png", action="store_true")
    parser.add_argument("--dxt", action="store_true")
    parser.add_argument("--adpcm", action="store_true")
    parser.add_argument("--roq", action="store_true")
    parser.add_argument("--sfx", action="store_true", help="(reserved)")
    parser.add_argument("--ost", action="store_true", help="(reserved)")

    args = parser.parse_args()
    cmd_sync(vars(args))


if __name__ == "__main__":
    main()
