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

    print("Done. Assets ready in", staging_dir)


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast PAK Unpacker")
    parser.add_argument("--type", default="debug", choices=["debug", "release"],
                        help="Build type (unused with unified staging)")
    args = parser.parse_args()
    cmd_unpack(vars(args))


if __name__ == "__main__":
    main()
