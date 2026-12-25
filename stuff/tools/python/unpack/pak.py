import os
import sys
import shutil
import glob
from pathlib import Path

import config
from model.paths import get_resolver
from lib import pakextract
from lib.manifest import parse_manifest, matches


def cmd_unpack(flags: dict):
    staging_dir = str(config.cfg.ASSETS_DIR)
    gamedata_dir = str(config.cfg.GAMEDATA_DIR)
    baseq2_src = str(config.cfg.SOURCE_DIR)

    if not os.path.isdir(gamedata_dir):
        os.makedirs(gamedata_dir)

    print(f"===> Unpacking assets to {staging_dir}...")
    os.makedirs(staging_dir, exist_ok=True)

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

    paks = glob.glob(os.path.join(baseq2_src, "*.pak"))
    if paks:
        print("  [PAK] Extracting PAK files...")
        for pak in paks:
            print(f"    Extracting {os.path.basename(pak)}...")
            pakextract.extract_pak(pak, staging_dir, pakextract.PAK_MODE_Q2)
    else:
        print("  [WARN] No PAK files found in baseq2/")

    # Stage curated q2stuff inputs (blob/crosshair/flare sprites/glow.pk3/
    # spinner2/flare JSONs/quake_sound) BEFORE cook runs so the texture and
    # audio pipelines convert them like any other source asset.
    from cook.q2stuff import stage_q2stuff
    stage_q2stuff(dry_run=False)

    # NOTE: fullmd2/n64/chaingun PAK extraction removed (unused; the extra
    # packs caused glow-texture problems). Keep q2stuff staging complete
    # so cook can resolve every model/texture from staging.
    _fix_pcx_palette_marker(staging_dir)

    if flags.get("delete_unused"):
        _delete_unused(staging_dir)

    print("Done. Assets ready in", staging_dir)


def _delete_unused(staging_dir: str):
    manifest = get_resolver().unused_manifest()
    if not manifest.exists():
        print(f"  [PRUNE] Manifest not found: {manifest}")
        return

    print(f"  [PRUNE] Removing unused assets from {manifest.name}...")
    patterns = parse_manifest(str(manifest))

    def _matches(pattern: str, rel_path: str) -> bool:
        return matches(pattern, rel_path)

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

    for pat, is_exclude in patterns:
        if pat.endswith("/") and not is_exclude:
            full = os.path.join(staging_dir, pat.rstrip("/"))
            if os.path.isdir(full):
                to_delete.add(pat.rstrip("/"))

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
        print(f"  [PCX] Fixed {fixed} PCX file(s) - added missing 0x0C palette marker")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast PAK Unpacker")
    parser.add_argument("--type", default="debug", choices=["debug", "release"], help="Build type")
    parser.add_argument("--delete-unused", action="store_true", help="Remove unused assets")
    args = parser.parse_args()
    cmd_unpack(vars(args))


if __name__ == "__main__":
    main()
