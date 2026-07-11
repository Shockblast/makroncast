#!/usr/bin/env python3
"""Video pipeline: CIN→RoQ transcoding (sequential, single or all)."""

import os
import sys
import subprocess
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def _convert_cin_to_roq(cin_path: str, roq_path: str) -> str:
    """Convert a single CIN file to RoQ using ffmpeg."""
    base = os.path.splitext(os.path.basename(cin_path))[0]
    try:
        subprocess.run(
            [str(config.FFMPEG_PATH), "-i", cin_path,
             "-vf", f"eq=brightness={config.VID_BRIGHTNESS}:contrast={config.VID_CONTRAST}:gamma={config.VID_GAMMA}",
             "-r", "14", "-ar", "22050", "-y", roq_path],
            check=True, capture_output=False
        )
        return f"[OK] {base}.roq"
    except subprocess.CalledProcessError:
        return f"[FAIL] {base}"


def cmd_cook_vid(flags: dict):
    """Run cook --vid with the given flags."""
    staging_dir = str(config.ASSETS_DIR)
    roq = flags.get("roq", False)
    name_filter = flags.get("name", None)

    if not roq:
        print("No format specified. Use --roq")
        return

    video_dir = os.path.join(staging_dir, "video")
    if not os.path.isdir(video_dir):
        print(f"Video directory '{video_dir}' not found.")
        return

    cins = [f for f in os.listdir(video_dir)
            if f.lower().endswith(".cin")]
    if name_filter:
        cins = [f for f in cins if name_filter.lower() in f.lower()]

    if not cins:
        print("No matching .cin files found.")
        return

    print(f"[VID] Converting {len(cins)} video(s) to RoQ (sequential)...")
    print(f"      params: brightness={config.VID_BRIGHTNESS} contrast={config.VID_CONTRAST} gamma={config.VID_GAMMA}")
    for i, cin in enumerate(cins, 1):
        name = os.path.splitext(cin)[0]
        print(f"  [{i}/{len(cins)}] {cin}...")
        src = os.path.join(video_dir, cin)
        dst = os.path.join(video_dir, name + ".roq")
        result = _convert_cin_to_roq(src, dst)
        print(f"    {result}")

    print("[VID] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Video Cooker")
    parser.add_argument("--roq", action="store_true", help="Convert CIN→RoQ")
    parser.add_argument("--name", type=str, default=None,
                        help="Convert only videos containing NAME (e.g. --name idlog)")
    args = parser.parse_args()

    if not args.roq:
        parser.print_help()
        sys.exit(1)

    cmd_cook_vid(vars(args))


if __name__ == "__main__":
    main()
