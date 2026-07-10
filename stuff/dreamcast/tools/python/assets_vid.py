#!/usr/bin/env python3
"""Video pipeline: CIN→RoQ transcoding."""

import os
import sys
import subprocess
import multiprocessing
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def _convert_cin_to_roq(cin_path: str, output_dir: str) -> str:
    """Convert a single CIN file to RoQ using ffmpeg."""
    base = os.path.splitext(os.path.basename(cin_path))[0]
    roq_path = os.path.join(output_dir, base + ".roq")

    if os.path.exists(roq_path):
        return f"[SKIP] {base}.roq exists"

    try:
        subprocess.run(
            [str(config.FFMPEG_PATH), "-i", cin_path,
             "-vf", "eq=brightness=0.06:contrast=1.3",
             "-r", "14", "-ar", "22050", "-y", roq_path],
            capture_output=True, check=True, text=True
        )
        return f"[OK] {base}.cin → .roq"
    except subprocess.CalledProcessError as e:
        return f"[FAIL] {base}: {e.stderr[:100] if e.stderr else str(e)}"


def cmd_cook_vid(flags: dict):
    """Run cook --vid with the given flags."""
    staging_dir = str(config.ASSETS_DIR)
    roq = flags.get("roq", False)

    if not roq:
        print("No format specified. Use --roq")
        return

    video_dir = os.path.join(staging_dir, "video")
    if not os.path.isdir(video_dir):
        print(f"Video directory '{video_dir}' not found.")
        return

    cins = [os.path.join(video_dir, f) for f in os.listdir(video_dir)
            if f.lower().endswith(".cin")]

    if not cins:
        print("No .cin files found.")
        return

    print(f"[VID] Converting {len(cins)} videos to RoQ...")
    with multiprocessing.Pool() as pool:
        results = pool.starmap(_convert_cin_to_roq,
                                 [(c, video_dir) for c in cins])
        for r in results:
            print(f"  {r}")
    print("[VID] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Video Cooker")
    parser.add_argument("--roq", action="store_true", help="Convert CIN→RoQ")
    args = parser.parse_args()

    if not args.roq:
        parser.print_help()
        sys.exit(1)

    cmd_cook_vid(vars(args))


if __name__ == "__main__":
    main()
