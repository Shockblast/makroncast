#!/usr/bin/env python3
"""Strip debug-heavy assets from mirror."""

import os
import sys
import shutil
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def cmd_strip(flags: dict):
    """Remove debug-heavy assets from mirror."""
    type_ = flags.get("type", "debug")
    out_dir = config.Q2RELEASE_DIR if type_ == "release" else config.Q2DEBUG_DIR
    baseq2 = out_dir / "baseq2"
    keep_png = flags.get("keep_png", False)

    if not baseq2.exists():
        print(f"[STRIP] {baseq2} not found, nothing to strip")
        return

    print(f"[STRIP] Removing debug-heavy assets from {baseq2}...")

    # 1. Cinematic videos (keep only idlog)
    video_dir = baseq2 / "video"
    if video_dir.exists():
        for f in video_dir.iterdir():
            if f.name.lower() != "idlog.cin" and not f.name.lower().startswith("idlog."):
                f.unlink()
                print(f"  [DEL] video/{f.name}")

    # 2. Benchmark maps
    maps_dir = baseq2 / "maps"
    if maps_dir.exists():
        for f in maps_dir.iterdir():
            if f.name.lower().startswith("bench_"):
                f.unlink()
                print(f"  [DEL] maps/{f.name}")

    # 3. Demo files
    demos_dir = baseq2 / "demos"
    if demos_dir.exists():
        shutil.rmtree(str(demos_dir))
        print(f"  [DEL] demos/")

    # 4. Save files
    save_dir = baseq2 / "save"
    if save_dir.exists():
        shutil.rmtree(str(save_dir))
        print(f"  [DEL] save/")

    # 5. Source textures (.wal, .pcx, .tga) — keep engine-required files
    keep_files = {"colormap.pcx", "conchars.pcx", "victory.pcx"}
    for root, _, files in os.walk(str(baseq2)):
        for f in files:
            if f.lower() in keep_files:
                continue
            ext = os.path.splitext(f)[1].lower()
            if ext in (".wal", ".pcx", ".tga"):
                os.remove(os.path.join(root, f))

    # 6. Intermediate PNGs (optional)
    if not keep_png:
        for root, _, files in os.walk(str(baseq2)):
            for f in files:
                if f.lower().endswith(".png"):
                    os.remove(os.path.join(root, f))

    print("[STRIP] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Strip Tool")
    parser.add_argument("--type", default="debug", choices=["debug", "release"])
    parser.add_argument("--keep-png", action="store_true", help="Keep intermediate PNGs")
    args = parser.parse_args()
    cmd_strip(vars(args))


if __name__ == "__main__":
    main()
