import os
import sys
import shutil
from pathlib import Path

import config


KEEP_FILES = {"colormap.pcx", "conchars.pcx", "victory.pcx"}
SOURCE_TEX_EXTS = {".wal", ".pcx", ".tga"}
PROTECTED_SUBDIR = "models/objects/blob_shadow"


def cmd_strip(flags: dict = {}):
    out_dir = config.cfg.QUAKE2_DIR
    baseq2 = out_dir / "baseq2"
    keep_png = flags.get("keep_png", False)

    if not baseq2.exists():
        print(f"[STRIP] {baseq2} not found, nothing to strip")
        return

    print(f"[STRIP] Removing debug-heavy assets from {baseq2}...")

    video_dir = baseq2 / "video"
    if video_dir.exists():
        for f in video_dir.iterdir():
            if f.name.lower() != "idlog.cin" and not f.name.lower().startswith("idlog."):
                f.unlink()
                print(f"  [DEL] video/{f.name}")

    maps_dir = baseq2 / "maps"
    if maps_dir.exists():
        for f in maps_dir.iterdir():
            if f.name.lower().startswith("bench_"):
                f.unlink()
                print(f"  [DEL] maps/{f.name}")

    demos_dir = baseq2 / "demos"
    if demos_dir.exists():
        shutil.rmtree(str(demos_dir))
        print(f"  [DEL] demos/")

    save_dir = baseq2 / "save"
    if save_dir.exists():
        shutil.rmtree(str(save_dir))
        print(f"  [DEL] save/")

    for root, _, files in os.walk(str(baseq2)):
        for f in files:
            if f.lower() in KEEP_FILES:
                continue
            if PROTECTED_SUBDIR in os.path.relpath(os.path.join(root, f), str(baseq2)).replace("\\", "/"):
                continue
            ext = os.path.splitext(f)[1].lower()
            if ext in SOURCE_TEX_EXTS:
                os.remove(os.path.join(root, f))

    if not keep_png:
        for root, _, files in os.walk(str(baseq2)):
            for f in files:
                if f.lower().endswith(".png"):
                    if PROTECTED_SUBDIR in os.path.relpath(os.path.join(root, f), str(baseq2)).replace("\\", "/"):
                        continue
                    os.remove(os.path.join(root, f))

    print("[STRIP] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Strip Tool")
    parser.add_argument("--keep-png", action="store_true", help="Keep intermediate PNGs")
    args = parser.parse_args()
    cmd_strip(vars(args))


if __name__ == "__main__":
    main()
