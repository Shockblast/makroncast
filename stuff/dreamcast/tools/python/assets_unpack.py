#!/usr/bin/env python3
"""PAK extraction and staging area setup."""

import os
import sys
import shutil
import glob
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config
from lib import pakextract


def cmd_unpack(flags: dict):
    """Extract PAKs into staging area."""
    staging_dir = str(config.ASSETS_DIR)
    gamedata_dir = str(config.GAMEDATA_DIR)
    baseq2_src = os.path.join(gamedata_dir, "baseq2")

    if not os.path.isdir(gamedata_dir):
        os.makedirs(gamedata_dir)

    print(f"===> Unpacking assets to {staging_dir}...")
    os.makedirs(staging_dir, exist_ok=True)

    # Copy everything from gamedata/baseq2/ except PAKs and PC binaries
    if os.path.exists(baseq2_src):
        print("  [SYNC] Copying base files from baseq2...")
        for item in os.listdir(baseq2_src):
            s = os.path.join(baseq2_src, item)
            d = os.path.join(staging_dir, item)
            if item.endswith(".pak") or item.endswith(".so") or item.endswith(".dll"):
                continue
            if os.path.isdir(s):
                if os.path.exists(d):
                    shutil.rmtree(d)
                shutil.copytree(s, d)
            else:
                shutil.copy2(s, d)

    # Extract PAKs
    paks = glob.glob(os.path.join(baseq2_src, "*.pak"))
    if paks:
        print("  [PAK] Extracting PAK files...")
        for pak in paks:
            print(f"    Extracting {os.path.basename(pak)}...")
            pakextract.extract_pak(pak, staging_dir, pakextract.PAK_MODE_Q2)
    else:
        print("  [WARN] No PAK files found in baseq2/")

    # Extract optional fullmd2 PAKs (overrides for weapon models)
    fullmd2_dir = config.STUFF_DIR / "assets" / "fullmd2"
    if fullmd2_dir.exists():
        pak_map = [
            ("--full-md2", "main.pak"),
            ("--q2-n64", "q2_64.pak"),
            ("--chaingun", "chaingun.pak"),
        ]
        for flag_name, pak_name in pak_map:
            if flags.get(flag_name.lstrip("-").replace("-", "_")):
                pak_path = fullmd2_dir / pak_name
                if pak_path.exists():
                    print(f"  [PAK] [{flag_name}] Extracting {pak_name}...")
                    pakextract.extract_pak(str(pak_path), staging_dir, pakextract.PAK_MODE_Q2)
                else:
                    print(f"  [WARN] [{flag_name}] {pak_name} not found in {fullmd2_dir}")

        _fix_pcx_palette_marker(staging_dir)
    else:
        if any(flags.get(k) for k in ("full_md2", "q2_n64", "chaingun")):
            print(f"  [WARN] fullmd2 directory not found at {fullmd2_dir}")

    # Delete unused assets (from manifest)
    if flags.get("delete_unused"):
        _delete_unused(staging_dir)

    print("Done. Assets ready in", staging_dir)


def _delete_unused(staging_dir: str):
    """Remove assets listed in stuff/dreamcast/unused_assets.txt."""
    manifest = config.STUFF_DIR / "dreamcast/unused_assets.txt"
    if not manifest.exists():
        print(f"  [PRUNE] Manifest not found: {manifest}")
        return

    print(f"  [PRUNE] Removing unused assets from {manifest.name}...")
    lines = manifest.read_text().splitlines()

    # Parse: track exclusions for glob patterns
    patterns = []       # list of (pattern, is_exclude)
    for line in lines:
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("!"):
            patterns.append((line[1:], True))
        else:
            patterns.append((line, False))

    staging_dir = str(staging_dir)

    def _matches(pattern: str, rel_path: str) -> bool:
        """Check if rel_path matches the glob pattern."""
        import fnmatch
        rel_path = rel_path.replace("\\", "/")
        pat = pattern.replace("\\", "/")
        if pat.endswith("/"):
            return rel_path.startswith(pat) or rel_path == pat.rstrip("/")
        return fnmatch.fnmatch(rel_path, pat)

    # Collect files/dirs to delete (exclusions override)
    to_delete = set()
    excluded = set()

    for root, dirs, files in os.walk(staging_dir):
        for f in files:
            rel = os.path.relpath(os.path.join(root, f), staging_dir)
            for pat, is_exclude in patterns:
                if _matches(pat, rel):
                    if is_exclude:
                        excluded.add(rel)
                    else:
                        to_delete.add(rel)

    # Directories
    for pat, is_exclude in patterns:
        if pat.endswith("/") and not is_exclude:
            full = os.path.join(staging_dir, pat.rstrip("/"))
            if os.path.isdir(full):
                to_delete.add(pat.rstrip("/"))

    # Apply (respect exclusions)
    deleted = 0
    for rel in sorted(to_delete):
        if rel in excluded:
            continue
        full = os.path.join(staging_dir, rel)
        if os.path.isdir(full):
            shutil.rmtree(full)
        elif os.path.isfile(full):
            os.remove(full)
        else:
            continue
        print(f"    [DEL] {rel}")
        deleted += 1

    print(f"  [PRUNE] Removed {deleted} items")


def _fix_pcx_palette_marker(staging_dir: str):
    """Fix PCX files missing the 0x0C palette marker byte at len-769.

    Without this marker, external PCX decoders (XnViewMP, file managers)
    cannot detect the embedded 256-color palette and render the image as
    grayscale.
    """
    fixed = 0
    for root, _dirs, files in os.walk(staging_dir):
        for f in files:
            if not f.lower().endswith(".pcx"):
                continue
            path = os.path.join(root, f)
            with open(path, "rb") as fh:
                data = bytearray(fh.read())
            if len(data) < 769:
                continue
            if data[-769] == 0x0C:
                continue
            data[-769] = 0x0C
            with open(path, "wb") as fh:
                fh.write(data)
            fixed += 1
            rel = os.path.relpath(path, staging_dir)
            print(f"    [PCX] Fixed palette marker: {rel}")
    if fixed:
        print(f"  [PCX] Fixed {fixed} PCX file(s) — added missing 0x0C palette marker")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast PAK Unpacker")
    parser.add_argument("--type", default="debug", choices=["debug", "release"],
                        help="Build type (unused with unified staging)")
    parser.add_argument("--delete-unused", action="store_true",
                        help="Remove unused assets (m_main.pcx, yn.pcx, cfg, s_explo*, env/*.pcx, crakhorn)")
    args = parser.parse_args()
    cmd_unpack(vars(args))


if __name__ == "__main__":
    main()
