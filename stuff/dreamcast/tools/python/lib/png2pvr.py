#!/usr/bin/env python3
import os
import subprocess
import argparse
import shutil
import sys
from PIL import Image


def check_pvr_tool(tool_path):
    if not shutil.which(tool_path):
        if os.path.exists(tool_path) and os.access(tool_path, os.X_OK):
            return True
        print(f"Error: '{tool_path}' not found or not executable.")
        return False
    return True


def get_png_dimensions(path):
    try:
        with Image.open(path) as img:
            return img.size
    except Exception:
        return None


def is_power_of_two(n):
    return n > 0 and (n & (n - 1)) == 0


def convert_single_file(file_info):
    filename, root, fmt, cb, mip, dither, pvr_tool_path = file_info

    full_path = os.path.join(root, filename)
    base_name = os.path.splitext(filename)[0]

    dims = get_png_dimensions(full_path)
    if not dims:
        return f"[SKIP] {filename} (Invalid or unreadable PNG)"

    w, h = dims
    if not is_power_of_two(w) or not is_power_of_two(h):
        return f"[SKIP] {filename} (NPOT) | Use png2dt for stride"

    cmd = [pvr_tool_path, "-i", filename, "-o", base_name + ".pvr", "-f", fmt]

    if cb == "small":
        cmd.extend(["-c", "small"])
    elif cb:
        cmd.extend(["-c", str(cb)])
    else:
        cmd.append("-c")

    if mip:
        cmd.append("-m")

    if dither:
        cmd.extend(["-d", str(dither)])

    status = f"POT ({w}x{h}) -> .pvr fmt={fmt}"
    if cb:
        status += f" cb={cb}"
    if mip:
        status += " mip"
    if dither:
        status += f" dither={dither}"

    try:
        result = subprocess.run(
            cmd,
            cwd=root,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True
        )
        if result.returncode == 0:
            return f"[OK] {filename} | {status}"
        else:
            return f"[FAIL] {filename} | {result.stderr.strip()}"
    except Exception as e:
        return f"[EXCEPTION] {filename} | {e}"


def batch_convert(start_dir, recursive=True, fmt="rgb565", cb="256", mip=False, dither=None, workers=None, pvr_tool="pvrtex"):
    if not check_pvr_tool(pvr_tool):
        return

    import multiprocessing
    tasks = []

    for root, dirs, files in os.walk(start_dir):
        if not recursive and root != start_dir:
            continue
        for filename in files:
            if filename.lower().endswith(".png"):
                tasks.append((filename, root, fmt, cb, mip, dither, pvr_tool))

    if not tasks:
        print(f"No .png files found in {start_dir}")
        return

    print(f"Found {len(tasks)} PNG files. Converting to .pvr with {workers or 'auto'} workers using '{pvr_tool}'...")

    with multiprocessing.Pool(processes=workers) as pool:
        for val in pool.imap_unordered(convert_single_file, tasks):
            print(val)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="PNG to .pvr VQ converter using pvrtex.")
    parser.add_argument("directory", nargs="?", default=".", help="Target directory")
    parser.add_argument("--no-recursive", action="store_true", help="Do not process subdirectories")
    parser.add_argument("--fmt", default="rgb565", choices=["rgb565", "argb1555", "argb4444"], help="Pixel format")
    parser.add_argument("--cb", default="256", help="Codebook size (num entries or 'small')")
    parser.add_argument("--mip", action="store_true", help="Generate mipmaps")
    parser.add_argument("--dither", type=float, default=None, help="Dither strength (0.0-1.0)")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Number of parallel jobs")
    parser.add_argument("--pvrtex", default="pvrtex", help="Path to pvrtex executable")

    args = parser.parse_args()
    target_dir = os.path.abspath(args.directory)
    if not os.path.exists(target_dir):
        print(f"Error: Directory '{target_dir}' does not exist.")
        sys.exit(1)

    batch_convert(target_dir, not args.no_recursive, args.fmt, args.cb, args.mip, args.dither, args.jobs, args.pvrtex)
