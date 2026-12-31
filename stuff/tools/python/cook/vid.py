import os
import sys
import subprocess
import multiprocessing
from pathlib import Path

import config
from lib import report, container_tools


def _convert_cin_to_roq(cin_path: str, roq_path: str) -> dict:
    rel = os.path.relpath(cin_path)
    try:
        src_size = os.path.getsize(cin_path)
        cmd = []
        gpu = getattr(config.cfg, "VID_GPU", "") or ""
        if gpu:
            cmd += ["-hwaccel", gpu]
        cmd += ["-i", cin_path,
                "-vf", f"eq=brightness={config.cfg.VID_BRIGHTNESS}:contrast={config.cfg.VID_CONTRAST}:gamma={config.cfg.VID_GAMMA}",
                "-r", "14", "-ar", "22050", "-y", roq_path]
        container_tools.run_ffmpeg(
            cmd, host_paths=(cin_path, roq_path),
            check=True, capture_output=False)
        dst_size = os.path.getsize(roq_path) if os.path.exists(roq_path) else 0
        return {"ok": True, "rel": rel, "src_size": src_size, "dst_size": dst_size,
                "src_ext": "CIN", "dst_ext": "ROQ"}
    except subprocess.CalledProcessError:
        return {"ok": False, "rel": rel, "error": "ffmpeg conversion failed"}


def cmd_cook_vid(flags: dict):
    staging_dir = str(config.cfg.ASSETS_DIR)
    roq = flags.get("roq", False)
    name_filter = flags.get("name", None)
    remove = flags.get("remove", False)
    force = flags.get("force", False)
    workers = flags.get("jobs", None) or multiprocessing.cpu_count()

    if not roq:
        return

    video_dir = os.path.join(staging_dir, "video")
    if not os.path.isdir(video_dir):
        print(f"[VID] Video directory '{video_dir}' not found.")
        return

    if remove:
        _remove_roq(video_dir)
        return

    cins = []
    for f in os.listdir(video_dir):
        if not f.lower().endswith(".cin"):
            continue
        name = os.path.splitext(f)[0]
        src = os.path.join(video_dir, f)
        dst = os.path.join(video_dir, name + ".roq")
        if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
            continue
        if name_filter and name_filter.lower() not in f.lower():
            continue
        cins.append(f)

    if not cins:
        print("[VID] No matching .cin files found.")
        return

    tasks = [(os.path.join(video_dir, c), os.path.join(video_dir, os.path.splitext(c)[0] + ".roq")) for c in cins]

    print(f"  [VID] Converting {len(tasks)} CIN → RoQ ({workers} workers)")
    with multiprocessing.Pool(processes=workers) as pool:
        results = pool.starmap(_convert_cin_to_roq, tasks)

    ok = fail = total_src = total_dst = 0
    for r in results:
        if r["ok"]:
            ok += 1
            total_src += r["src_size"]
            total_dst += r["dst_size"]
            print(f"    {report.conv_line(r['rel'], r['src_ext'], r['src_size'], r['dst_ext'], r['dst_size'])}")
        else:
            fail += 1
            print(f"    {report.conv_error(r['rel'], 'CIN', r.get('error', ''))}")

    if ok:
        print(f"  {report.conv_summary('CIN', 'ROQ', total_src, total_dst, ok)}")
    print("[VID] Done.")


def _remove_roq(video_dir: str):
    count = 0
    total = 0
    for f in os.listdir(video_dir):
        if f.lower().endswith(".roq"):
            path = os.path.join(video_dir, f)
            total += os.path.getsize(path)
            os.remove(path)
            count += 1
    print(f"[VID] Removed {count} ROQ files ({total / 1048576:.1f} MB) from staging.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Video Cooker")
    parser.add_argument("--roq", action="store_true", help="Convert CIN→RoQ")
    parser.add_argument("--name", type=str, default=None, help="Convert only videos containing NAME")
    args = parser.parse_args()
    if not args.roq:
        parser.print_help()
        sys.exit(1)
    cmd_cook_vid(vars(args))


if __name__ == "__main__":
    main()
