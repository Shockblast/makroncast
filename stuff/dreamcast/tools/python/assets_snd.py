#!/usr/bin/env python3
"""Sound pipeline: WAV→ADPCM 4-bit, OGG→ADPCM 4-bit via ffmpeg."""

import os
import sys
import subprocess
import struct
import multiprocessing
import tempfile
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config


def _wav_info(path: str) -> dict:
    """Get sample rate and channels from a WAV file header."""
    try:
        with open(path, "rb") as f:
            hdr = f.read(44)
        if hdr[:4] != b"RIFF" or hdr[8:12] != b"WAVE":
            return {"rate": 22050, "channels": 1}
        channels = struct.unpack("<H", hdr[22:24])[0]
        rate = struct.unpack("<I", hdr[24:28])[0]
        return {"rate": rate, "channels": channels}
    except Exception:
        return {"rate": 22050, "channels": 1}


def _ogg_info(path: str) -> dict:
    """Get sample rate and channels from an OGG Vorbis header."""
    try:
        with open(path, "rb") as f:
            data = f.read(1024)
        # Find "vorbis" identification header
        idx = data.find(b"vorbis")
        if idx >= 0:
            version = struct.unpack("<I", data[idx+6:idx+10])[0]
            channels = data[idx+11]
            rate = struct.unpack("<I", data[idx+12:idx+16])[0]
            if 8000 <= rate <= 192000 and 1 <= channels <= 8:
                return {"rate": rate, "channels": channels}
    except Exception:
        pass
    return {"rate": 44100, "channels": 2}


def _wav_extract_adpcm(wav_path: str, adpcm_path: str) -> bool:
    """Extract raw ADPCM data from a WAV (skip header), save to .adpcm."""
    with open(wav_path, "rb") as f:
        data = f.read()
    pos = 12
    while pos + 8 <= len(data):
        chunk_id = data[pos:pos+4]
        chunk_size = struct.unpack("<I", data[pos+4:pos+8])[0]
        if chunk_id == b"data":
            raw = data[pos+8:pos+8+chunk_size]
            with open(adpcm_path, "wb") as out:
                out.write(raw)
            return True
        pos += 8 + ((chunk_size + 1) & ~1)  # pad to 2 bytes
    return False


def _wav2adpcm_convert(source: str, dst_adpcm: str,
                        rate: int, channels: int, normalize: bool) -> str:
    """Convert audio file to ADPCM 4-bit using KOS wav2adpcm tool.
    
    For OGG sources, a two-step process is used:
    1. Decode OGG → WAV PCM with ffmpeg
    2. Encode WAV PCM → ADPCM with wav2adpcm (has pre-filter & -8 for less noise)
    """
    ffmpeg = str(config.FFMPEG_PATH)
    wav2adpcm = str(config.WAV2ADPCM_PATH)
    base = os.path.splitext(os.path.basename(source))[0]

    # Step 1: Convert source to PCM WAV at target rate/channels
    pcm_tmp = None
    adpcm_tmp = None
    try:
        pcm_tmp = tempfile.NamedTemporaryFile(suffix=".wav", delete=False)
        pcm_tmp.close()
        subprocess.run(
            [ffmpeg, "-y", "-i", source,
             "-acodec", "pcm_s16le",
             "-ar", str(rate),
             "-ac", str(channels),
             pcm_tmp.name],
            capture_output=True, check=True, text=True
        )
        input_path = pcm_tmp.name

        # Step 2: Convert PCM WAV → ADPCM WAV with wav2adpcm (KOS tool)
        adpcm_tmp = tempfile.NamedTemporaryFile(suffix=".wav", delete=False)
        adpcm_tmp.close()
        subprocess.run(
            [wav2adpcm, "-t", input_path, adpcm_tmp.name],
            capture_output=True, check=True, text=True
        )

        # Step 3: Extract raw ADPCM data from the WAV output
        with open(adpcm_tmp.name, "rb") as f:
            data = f.read()
        pos = 12
        while pos + 8 <= len(data):
            chunk_id = data[pos:pos+4]
            chunk_size = struct.unpack("<I", data[pos+4:pos+8])[0]
            if chunk_id == b"data":
                os.makedirs(os.path.dirname(dst_adpcm), exist_ok=True)
                with open(dst_adpcm, "wb") as out:
                    out.write(data[pos+8:pos+8+chunk_size])
                return f"[OK] {base}.adpcm ({rate}Hz, {channels}ch) [KOS]"
            pos += 8 + ((chunk_size + 1) & ~1)
        return f"[FAIL] {base}: no data chunk in wav2adpcm output"

    except subprocess.CalledProcessError as e:
        return f"[FAIL] {base}: {e.stderr[:120] if e.stderr else str(e)}"
    finally:
        if pcm_tmp and os.path.exists(pcm_tmp.name):
            os.unlink(pcm_tmp.name)
        if adpcm_tmp and os.path.exists(adpcm_tmp.name):
            os.unlink(adpcm_tmp.name)


def _convert_sfx_to_adpcm(sound_dir: str, workers: int):
    """Convert all WAVs in sound_dir to ADPCM 4-bit using wav2adpcm."""
    if not os.path.isdir(sound_dir):
        return

    wavs = []
    for root, _, files in os.walk(sound_dir):
        for f in files:
            if f.lower().endswith(".wav"):
                wavs.append(os.path.join(root, f))

    if not wavs:
        return

    rate = config.SND_SFX_RATE or 0
    mono = config.SND_SFX_MONO
    print(f"  Found {len(wavs)} WAV files ({workers} workers)...")

    def convert(wav_path: str) -> str:
        info = _wav_info(wav_path)
        r = rate if rate else info.get("rate", 22050)
        ch = 1 if mono else info.get("channels", 1)
        dst = os.path.splitext(wav_path)[0] + ".adpcm"
        return _wav2adpcm_convert(wav_path, dst, r, ch, config.SND_NORMALIZE)

    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {pool.submit(convert, w): w for w in wavs}
        for f in as_completed(futures):
            print(f"  {f.result()}")


def _convert_ost_to_adpcm(staging_dir: str):
    """Convert OGG music tracks to ADPCM 4-bit using wav2adpcm (sequential)."""
    music_dir = os.path.join(staging_dir, "music")
    if not os.path.isdir(music_dir):
        return

    oggs = [os.path.join(music_dir, f) for f in os.listdir(music_dir)
            if f.lower().endswith(".ogg")]
    if not oggs:
        return

    rate = config.SND_OST_RATE or 0
    stereo = config.SND_OST_STEREO
    print(f"  Found {len(oggs)} OGG tracks. Converting sequentially (avoid RAM spikes)...")

    for ogg_path in oggs:
        name = os.path.basename(ogg_path)
        print(f"   [{oggs.index(ogg_path)+1}/{len(oggs)}] {name}...")
        info = _ogg_info(ogg_path)
        r = rate if rate else info.get("rate", 44100)
        ch = 2 if stereo else 1
        dst = os.path.join(music_dir,
                           os.path.splitext(name)[0] + ".adpcm")
        result = _wav2adpcm_convert(ogg_path, dst, r, ch, config.SND_NORMALIZE)
        print(f"    {result}")


def cmd_cook_snd(flags: dict):
    """Run cook --snd with the given flags."""
    staging_dir = str(config.ASSETS_DIR)
    workers = flags.get("jobs") or multiprocessing.cpu_count()
    adpcm = flags.get("adpcm", False)
    wav = flags.get("wav", False)
    ogg = flags.get("ogg", False)

    if not os.path.exists(staging_dir):
        print(f"Error: staging directory '{staging_dir}' not found.")
        sys.exit(1)

    do_sfx = adpcm and (wav or not ogg)
    do_ost = adpcm and (ogg or not wav)

    if do_sfx:
        for sub in ("sound", "players"):
            d = os.path.join(staging_dir, sub)
            if os.path.isdir(d):
                print(f"[SND] Converting SFX ({sub}/ → ADPCM)...")
                _convert_sfx_to_adpcm(d, workers)

    if do_ost:
        print("[SND] Converting OST (OGG → ADPCM)...")
        _convert_ost_to_adpcm(staging_dir)

    # Summary
    adpcm_count = sum(1 for root, _, files in os.walk(staging_dir) for f in files if f.lower().endswith('.adpcm'))
    adpcm_mb = sum(os.path.getsize(os.path.join(root, f)) for root, _, files in os.walk(staging_dir) for f in files if f.lower().endswith('.adpcm')) / 1048576
    print(f"[SND] Done. {adpcm_count} ADPCM files ({adpcm_mb:.1f} MB)")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Sound Cooker")
    parser.add_argument("--adpcm", action="store_true", help="Convert to ADPCM 4-bit")
    parser.add_argument("--wav", action="store_true", help="Only sound effects")
    parser.add_argument("--ogg", action="store_true", help="Only music tracks")
    parser.add_argument("--jobs", "-j", type=int, default=None,
                        help=f"Parallel workers (default: all cores)")
    args = parser.parse_args()

    if not args.adpcm:
        parser.print_help()
        sys.exit(1)

    cmd_cook_snd(vars(args))


if __name__ == "__main__":
    main()
