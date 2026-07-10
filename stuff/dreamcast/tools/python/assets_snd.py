#!/usr/bin/env python3
"""Sound pipeline: WAV→ADPCM, OGG→ADPCM."""

import os
import sys
import subprocess
import multiprocessing
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def _run_wav2adpcm(wav_path: str, output_dir: str = None) -> bool:
    """Convert a single WAV file to ADPCM in-place or in output_dir."""
    if output_dir:
        dest = os.path.join(output_dir, os.path.basename(wav_path))
        if dest != wav_path:
            import shutil
            shutil.copy2(wav_path, dest)
            wav_path = dest

    try:
        result = subprocess.run(
            [config.WAV2ADPCM_PATH, "-t", wav_path, wav_path],
            capture_output=True, text=True
        )
        if result.returncode == 0:
            return True
        print(f"  [FAIL] {os.path.basename(wav_path)}: {result.stderr.strip()}")
        return False
    except Exception as e:
        print(f"  [ERROR] {os.path.basename(wav_path)}: {e}")
        return False


def _convert_wav_to_adpcm(sound_dir: str, workers: int):
    """Convert all WAVs in sound_dir to ADPCM."""
    if not os.path.isdir(sound_dir):
        return

    wavs = []
    for root, dirs, files in os.walk(sound_dir):
        for f in files:
            if f.lower().endswith(".wav"):
                wavs.append(os.path.join(root, f))

    if not wavs:
        return

    print(f"  Found {len(wavs)} WAV files. Converting to ADPCM ({workers} workers)...")
    success = 0
    fail = 0
    with multiprocessing.Pool(processes=workers) as pool:
        results = pool.map(_run_wav2adpcm, wavs)
        for r in results:
            if r:
                success += 1
            else:
                fail += 1
    print(f"  ADPCM done: {success} OK, {fail} failed")


def _convert_ogg_to_adpcm(ogg_path: str, output_dir: str, workers: int):
    """Convert a single OGG file to ADPCM via temp WAV."""
    base = os.path.splitext(os.path.basename(ogg_path))[0]
    adpcm_path = os.path.join(output_dir, base + ".adpcm")

    if os.path.exists(adpcm_path):
        return f"[SKIP] {base}.adpcm exists"

    with tempfile.TemporaryDirectory() as tmp:
        tmp_wav = os.path.join(tmp, base + ".wav")
        try:
            subprocess.run(
                [str(config.FFMPEG_PATH), "-y", "-i", ogg_path,
                 "-acodec", "pcm_s16le", "-ac", "1", tmp_wav],
                capture_output=True, check=True, text=True
            )
            subprocess.run(
                [config.WAV2ADPCM_PATH, "-t", tmp_wav, tmp_wav],
                capture_output=True, check=True, text=True
            )
            os.rename(tmp_wav, adpcm_path)
            return f"[OK] {base}.ogg → .adpcm"
        except subprocess.CalledProcessError as e:
            return f"[FAIL] {base}: {e.stderr[:100] if e.stderr else str(e)}"


def _convert_ost_to_adpcm(staging_dir: str, workers: int):
    """Convert OGG music tracks to ADPCM."""
    music_dir = os.path.join(staging_dir, "music")
    if not os.path.isdir(music_dir):
        return

    oggs = [os.path.join(music_dir, f) for f in os.listdir(music_dir)
            if f.lower().endswith(".ogg")]

    if not oggs:
        return

    print(f"  Found {len(oggs)} OGG tracks. Converting to ADPCM ({workers} workers)...")
    with multiprocessing.Pool(processes=workers) as pool:
        results = pool.starmap(_convert_ogg_to_adpcm,
                                 [(o, music_dir, workers) for o in oggs])
        for r in results:
            print(f"  {r}")


def cmd_cook_snd(flags: dict):
    """Run cook --snd with the given flags."""
    staging_dir = str(config.ASSETS_DIR)
    workers = flags.get("jobs", multiprocessing.cpu_count())
    adpcm = flags.get("adpcm", False)
    sfx = flags.get("sfx", False)
    ost = flags.get("ost", False)

    if not os.path.exists(staging_dir):
        print(f"Error: staging directory '{staging_dir}' not found.")
        sys.exit(1)

    # Determine which parts to run
    do_sfx = adpcm and (sfx or not ost)  # sfx runs if --sfx or no --ost
    do_ost = adpcm and (ost or not sfx)  # ost runs if --ost or no --sfx

    if do_sfx:
        print("[SND] Converting SFX (WAV → ADPCM)...")
        _convert_wav_to_adpcm(os.path.join(staging_dir, "sound"), workers)

    if do_ost:
        print("[SND] Converting OST (OGG → ADPCM)...")
        _convert_ost_to_adpcm(staging_dir, workers)

    print("[SND] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Sound Cooker")
    parser.add_argument("--adpcm", action="store_true", help="Convert to ADPCM 4-bit")
    parser.add_argument("--sfx", action="store_true", help="Only sound effects")
    parser.add_argument("--ost", action="store_true", help="Only music tracks")
    parser.add_argument("--jobs", "-j", type=int, default=None,
                        help=f"Parallel workers (default: all cores)")
    parser.add_argument("--type", default="debug", choices=["debug", "release"])
    args = parser.parse_args()

    if not args.adpcm:
        parser.print_help()
        sys.exit(1)

    cmd_cook_snd(vars(args))


if __name__ == "__main__":
    main()
