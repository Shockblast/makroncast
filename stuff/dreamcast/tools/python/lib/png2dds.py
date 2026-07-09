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
    filename, root, fmt, mip, pvr_tool_path = file_info

    full_path = os.path.join(root, filename)
    base_name = os.path.splitext(filename)[0]

    dims = get_png_dimensions(full_path)
    if not dims:
        return f"[SKIP] {filename} (Invalid or unreadable PNG)"

    w, h = dims
    if not is_power_of_two(w) or not is_power_of_two(h):
        return f"[SKIP] {filename} (NPOT) | pvrtex DXT requiere POT"

    cmd = [pvr_tool_path, "-i", filename, "-o", base_name + ".dds", "-f", fmt]

    if mip:
        cmd.append("-m")

    status = f"{w}x{h} -> .dds fmt={fmt}"
    if mip:
        status += " mip"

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


def batch_convert(start_dir, recursive=True, fmt="dxt1", mip=False, workers=None, pvr_tool="pvrtex"):
    if not check_pvr_tool(pvr_tool):
        return

    import multiprocessing
    tasks = []

    for root, dirs, files in os.walk(start_dir):
        if not recursive and root != start_dir:
            continue
        for filename in files:
            if filename.lower().endswith(".png"):
                tasks.append((filename, root, fmt, mip, pvr_tool))

    if not tasks:
        print(f"No .png files found in {start_dir}")
        return

    print(f"Found {len(tasks)} PNG files. Converting to .dds with {workers or 'auto'} workers using '{pvr_tool}'...")

    with multiprocessing.Pool(processes=workers) as pool:
        for val in pool.imap_unordered(convert_single_file, tasks):
            print(val)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="PNG to .dds DXT converter using pvrtex.")
    parser.add_argument("directory", nargs="?", default=".", help="Target directory")
    parser.add_argument("--no-recursive", action="store_true", help="Do not process subdirectories")
    parser.add_argument("--fmt", default="dxt1", choices=["dxt1", "dxt5"], help="DXT compression format")
    parser.add_argument("--mip", action="store_true", help="Generate mipmaps")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Number of parallel jobs")
    parser.add_argument("--pvrtex", default="pvrtex", help="Path to pvrtex executable")

    args = parser.parse_args()
    target_dir = os.path.abspath(args.directory)
    if not os.path.exists(target_dir):
        print(f"Error: Directory '{target_dir}' does not exist.")
        sys.exit(1)

    batch_convert(target_dir, not args.no_recursive, args.fmt, args.mip, args.jobs, args.pvrtex)
