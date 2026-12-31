import os
import sys
import subprocess
import struct
import multiprocessing
import tempfile
import json
import re
import shutil
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

import config
from model.formats import SND_COOK_SUBDIRS
from model.music import is_music_skipped
from lib import report, container_tools


# EBU R128 targets for SND_NORMALIZE (music/OST only). linear=true applies a
# single gain, so dynamics are untouched; the -2 dBTP ceiling is what gives
# the AICA mixer (and the 4-bit ADPCM) headroom over the current ~0/+1 dBTP
# masters. Quiet tracks are not boosted past the TP ceiling (no limiting).
SND_NORM_I = -16.0
SND_NORM_TP = -2.0
SND_NORM_LRA = 11.0
_LOUDNORM_JSON = re.compile(r"\{[^{}]*\"input_i\"[^{}]*\}", re.S)


def _loudnorm_filter(source: str):
    """Two-pass EBU R128: measure, then return a linear-gain loudnorm filter.
    Returns None if measurement fails (cook then runs unnormalized)."""
    base = f"loudnorm=I={SND_NORM_I}:TP={SND_NORM_TP}:LRA={SND_NORM_LRA}"
    try:
        res = container_tools.run_ffmpeg(
            ["-hide_banner", "-nostats", "-i", source,
             "-af", f"{base}:print_format=json", "-f", "null", "-"],
            host_paths=(source,),
            capture_output=True, text=True, check=True)
    except subprocess.CalledProcessError:
        return None
    m = _LOUDNORM_JSON.search(res.stderr)
    if not m:
        return None
    try:
        d = json.loads(m.group(0))
        return (f"{base}:measured_I={d['input_i']}"
                f":measured_TP={d['input_tp']}"
                f":measured_LRA={d['input_lra']}"
                f":measured_thresh={d['input_thresh']}"
                f":offset={d['target_offset']}:linear=true")
    except (ValueError, KeyError):
        return None


def _wav_info(path: str) -> dict:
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
    try:
        with open(path, "rb") as f:
            data = f.read(1024)
        # Vorbis identification packet: 0x01 "vorbis" version(4) channels(1)
        # rate(4). Match the packet signature, not the bare "vorbis" string,
        # and use offsets from the 0x01 byte: "vorbis"=+1..+6, version=
        # +7..+10, channels=+11, rate=+12..+15. (The old find(b"vorbis")
        # offsets were one byte early, so every parse failed validation and
        # silently fell back to 44100/2.)
        idx = data.find(b"\x01vorbis")
        if idx >= 0:
            channels = data[idx + 11]
            rate = struct.unpack("<I", data[idx + 12:idx + 16])[0]
            if 8000 <= rate <= 192000 and 1 <= channels <= 8:
                return {"rate": rate, "channels": channels}
    except Exception:
        pass
    return {"rate": 44100, "channels": 2}


def _wav_extract_adpcm(wav_path: str, adpcm_path: str) -> bool:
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
        pos += 8 + ((chunk_size + 1) & ~1)
    return False


_WAV2ADPCM_CONTAINER_CANDIDATES = (
    "/opt/toolchains/dc/kos/utils/wav2adpcm/wav2adpcm",
)


def _run_wav2adpcm(pcm_path: str, adpcm_path: str) -> subprocess.CompletedProcess:
    """Run wav2adpcm in KOSAIO first, falling back to the local/stuff copy.

    Container paths must live under the project mount so the container can
    see the temporary WAV files.
    """
    container_tool = container_tools.container_which(
        "wav2adpcm", _WAV2ADPCM_CONTAINER_CANDIDATES)
    if container_tool:
        result = container_tools.container_run(
            [container_tool, "-t",
             container_tools.to_container_path(pcm_path),
             container_tools.to_container_path(adpcm_path)],
            capture_output=True, text=True)
        if result.returncode == 0:
            return result
    host_tool = container_tools.find_host_tool([
        config.cfg.WAV2ADPCM_PATH,
        config.cfg.DC_TOOLS_DIR / "wav2adpcm",
        "wav2adpcm",
    ])
    if not host_tool:
        raise RuntimeError("wav2adpcm not found in KOSAIO container or host/stuff")
    return subprocess.run(
        [host_tool, "-t", pcm_path, adpcm_path],
        capture_output=True, text=True, check=True)


def _wav2adpcm_convert(source: str, dst_adpcm: str,
                        rate: int, channels: int, normalize: bool) -> dict:
    rel = os.path.relpath(source)

    tmp_dir = None
    try:
        src_size = os.path.getsize(source)
        tmp_root = Path(config.cfg.BUILD_DIR) / ".tmp"
        tmp_root.mkdir(parents=True, exist_ok=True)
        tmp_dir = tempfile.mkdtemp(prefix="snd-", dir=str(tmp_root))
        pcm_tmp = os.path.join(tmp_dir, "pcm.wav")
        adpcm_tmp = os.path.join(tmp_dir, "adpcm.wav")
        open(pcm_tmp, "wb").close()
        open(adpcm_tmp, "wb").close()

        af_args = []
        if normalize:
            norm = _loudnorm_filter(source)
            if norm:
                af_args = ["-af", norm]

        container_tools.run_ffmpeg(
            ["-y", "-i", source, *af_args,
             "-acodec", "pcm_s16le",
             "-ar", str(rate),
             "-ac", str(channels),
             pcm_tmp],
            host_paths=(source, pcm_tmp),
            capture_output=True, check=True, text=True
        )

        _run_wav2adpcm(pcm_tmp, adpcm_tmp)

        with open(adpcm_tmp, "rb") as f:
            data = f.read()
        pos = 12
        while pos + 8 <= len(data):
            chunk_id = data[pos:pos+4]
            chunk_size = struct.unpack("<I", data[pos+4:pos+8])[0]
            if chunk_id == b"data":
                os.makedirs(os.path.dirname(dst_adpcm), exist_ok=True)
                raw = data[pos+8:pos+8+chunk_size]
                with open(dst_adpcm, "wb") as out:
                    out.write(raw)
                return {"ok": True, "rel": rel, "src_size": src_size,
                        "dst_size": len(raw), "src_ext": "WAV/OGG", "dst_ext": "ADPCM"}
            pos += 8 + ((chunk_size + 1) & ~1)
        return {"ok": False, "rel": rel, "error": "no data chunk in wav2adpcm output"}

    except subprocess.CalledProcessError as e:
        msg = e.stderr[:120] if e.stderr else str(e)
        return {"ok": False, "rel": rel, "error": msg}
    except Exception as e:
        return {"ok": False, "rel": rel, "error": str(e)}
    finally:
        if tmp_dir and os.path.exists(tmp_dir):
            shutil.rmtree(tmp_dir, ignore_errors=True)


def _convert_sfx_to_adpcm(sound_dir: str, workers: int, force: bool = False):
    if not os.path.isdir(sound_dir):
        return 0, 0, 0, 0

    wavs = []
    for root, _, files in os.walk(sound_dir):
        for f in files:
            if not f.lower().endswith(".wav"):
                continue
            src = os.path.join(root, f)
            dst = os.path.splitext(src)[0] + ".adpcm"
            if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
                continue
            wavs.append(src)

    if not wavs:
        return 0, 0, 0, 0

    rate = config.cfg.SND_SFX_RATE or 0
    mono = config.cfg.SND_SFX_MONO
    ok = fail = total_src = total_dst = 0

    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {}
        for wav_path in wavs:
            info = _wav_info(wav_path)
            r = rate if rate else info.get("rate", 22050)
            ch = 1 if mono else info.get("channels", 1)
            dst = os.path.splitext(wav_path)[0] + ".adpcm"
            futures[pool.submit(_wav2adpcm_convert, wav_path, dst, r, ch, False)] = wav_path

        for future in as_completed(futures):
            r = future.result()
            if r["ok"]:
                ok += 1
                total_src += r["src_size"]
                total_dst += r["dst_size"]
                print(report.conv_line(r["rel"], r["src_ext"], r["src_size"], r["dst_ext"], r["dst_size"]))
            else:
                fail += 1
                print(report.conv_error(r["rel"], "WAV", r.get("error", "")))

    return ok, fail, total_src, total_dst


def _convert_ost_to_adpcm(staging_dir: str, force: bool = False):
    music_dir = os.path.join(staging_dir, "music")
    if not os.path.isdir(music_dir):
        return 0, 0, 0, 0

    oggs = []
    skipped = 0
    for f in sorted(os.listdir(music_dir)):
        if not f.lower().endswith(".ogg"):
            continue
        if is_music_skipped(f):
            skipped += 1
            continue
        src = os.path.join(music_dir, f)
        dst = os.path.join(music_dir, os.path.splitext(f)[0] + ".adpcm")
        if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
            continue
        oggs.append(src)
    if skipped:
        print(f"[SND] Skipped {skipped} music file(s) matching SND_MUSIC_SKIP "
              f"(see config.py.example)")
    if not oggs:
        return 0, 0, 0, 0

    # Music playback is fixed at 44100 Hz (music_main.c MUS_Play on PC and
    # KOS_Stream_PlayAdpcm on DC; the raw .adpcm container carries no rate
    # header), so the default target is the PLAYBACK rate, not the source
    # rate. A 48 kHz OGG (e.g. d_ddtblu) must be resampled down or it would
    # play ~9% slow and low. _ogg_info() still reports the real source rate
    # so the resample is visible instead of silent.
    rate = config.cfg.SND_OST_RATE or 44100
    stereo = config.cfg.SND_OST_STEREO
    ok = fail = total_src = total_dst = 0

    for ogg_path in oggs:
        info = _ogg_info(ogg_path)
        r = rate
        src_rate = info.get("rate", 0)
        if src_rate and src_rate != r:
            print(f"[SND] {os.path.basename(ogg_path)}: resampling {src_rate} Hz -> {r} Hz")
        ch = 2 if stereo else 1
        dst = os.path.join(music_dir, os.path.splitext(os.path.basename(ogg_path))[0] + ".adpcm")
        result = _wav2adpcm_convert(ogg_path, dst, r, ch, config.cfg.SND_NORMALIZE)
        if result["ok"]:
            ok += 1
            total_src += result["src_size"]
            total_dst += result["dst_size"]
            print(report.conv_line(result["rel"], result["src_ext"], result["src_size"], result["dst_ext"], result["dst_size"]))
        else:
            fail += 1
            print(report.conv_error(result["rel"], "OGG", result.get("error", "")))

    return ok, fail, total_src, total_dst


def _remove_adpcm(staging_dir: str):
    count = 0
    total = 0
    for root, _, files in os.walk(staging_dir):
        for f in files:
            if f.lower().endswith(".adpcm"):
                path = os.path.join(root, f)
                total += os.path.getsize(path)
                os.remove(path)
                count += 1
    print(f"[SND] Removed {count} ADPCM files ({total / 1048576:.1f} MB) from staging.")


def cmd_cook_snd(flags: dict):
    staging_dir = str(config.cfg.ASSETS_DIR)
    workers = flags.get("jobs") or multiprocessing.cpu_count()
    adpcm = flags.get("adpcm", False)
    wav = flags.get("wav", False)
    ogg = flags.get("ogg", False)
    remove = flags.get("remove", False)
    force = flags.get("force", False)

    if not os.path.exists(staging_dir):
        print(f"Error: staging directory '{staging_dir}' not found.")
        sys.exit(1)

    if adpcm and remove:
        _remove_adpcm(staging_dir)
        return

    do_sfx = adpcm and (wav or not ogg)
    do_ost = adpcm and (ogg or not wav)

    total_ok = total_fail = total_src = total_dst = 0

    if do_sfx:
        for sub in SND_COOK_SUBDIRS:
            d = os.path.join(staging_dir, sub)
            if os.path.isdir(d):
                print(f"[SND] Converting {sub}/ (WAV → ADPCM)...")
                ok, fail, src, dst = _convert_sfx_to_adpcm(d, workers, force=force)
                total_ok += ok
                total_fail += fail
                total_src += src
                total_dst += dst

    if do_ost:
        ok, fail, src, dst = _convert_ost_to_adpcm(staging_dir, force=force)
        total_ok += ok
        total_fail += fail
        total_src += src
        total_dst += dst

    if total_ok:
        print(f"  {report.conv_summary('WAV/OGG', 'ADPCM', total_src, total_dst, total_ok)}")

    print("[SND] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Sound Cooker")
    parser.add_argument("--adpcm", action="store_true", help="Convert to ADPCM 4-bit")
    parser.add_argument("--wav", action="store_true", help="Only sound effects")
    parser.add_argument("--ogg", action="store_true", help="Only music tracks")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Parallel workers (default: all cores)")
    args = parser.parse_args()
    if not args.adpcm:
        parser.print_help()
        sys.exit(1)
    cmd_cook_snd(vars(args))


if __name__ == "__main__":
    main()
