#!/usr/bin/env python3
"""Unified PNG → PVR/DT/DDS converter via pvrtex."""

import os
import subprocess
import shutil
import sys
import multiprocessing
from pathlib import Path

TOOL = "pvrtex"


def check_tool(tool_path: str) -> bool:
    if shutil.which(tool_path):
        return True
    if os.path.exists(tool_path) and os.access(tool_path, os.X_OK):
        return True
    # Tool may be in container — warn and proceed
    print(f"[WARN] '{tool_path}' not found on host (expected inside container)")
    return True


def get_png_dimensions(path: str):
    try:
        with open(path, "rb") as f:
            f.seek(16)
            return (int.from_bytes(f.read(4), "big"), int.from_bytes(f.read(4), "big"))
    except Exception:
        return None


def is_power_of_two(n: int) -> bool:
    return n > 0 and (n & (n - 1)) == 0


def _convert_single(file_info):
    filename, root, output_fmt, kw = file_info
    full_path = os.path.join(root, filename)
    base_name = os.path.splitext(filename)[0]

    dims = get_png_dimensions(full_path)
    if not dims:
        return f"[SKIP] {filename} (unreadable PNG)"

    w, h = dims
    pot = is_power_of_two(w) and is_power_of_two(h)

    pvr_tool = kw.get("tool", TOOL)
    cmd = [pvr_tool, "-i", filename, "-o"]

    vq = kw.get("vq", True)
    pad_pot = kw.get("pad_pot", False)

    if output_fmt == "pvr":
        ext = ".pvr"
        tex_fmt = kw.get("fmt", "rgb565")
        cmd += [base_name + ext, "-f", tex_fmt]

        if vq:
            cb = kw.get("cb", "256")
            if cb == "small":
                cmd.extend(["-c", "small"])
            elif cb:
                cmd.extend(["-c", str(cb)])
            else:
                cmd.append("-c")
        # Si vq=False: no pasar -c

        if kw.get("mip", True):
            cmd.append("-m")
        if kw.get("dither", 0.0):
            cmd.extend(["-d", str(kw["dither"])])

        if not pot:
            if pad_pot:
                cmd.extend(["-r", "UP"])
                # If resizing to POT would make it non-square, square it
                # e.g. 100x60 → 128x64 → add -R X2 to get 128x128
                pw = 1 << (w - 1).bit_length()
                ph = 1 << (h - 1).bit_length()
                if pw != ph:
                    cmd.extend(["-R", "X2"])
                status = f"PVR fmt={tex_fmt} VQ={'yes' if vq else 'no'} NPOT→POT"
            else:
                return f"[SKIP] {filename} (NPOT) | Use --pad-pot or dt format"
        else:
            status = f"PVR fmt={tex_fmt} VQ={'yes' if vq else 'no'}"

    elif output_fmt == "dt":
        ext = ".dt"
        fmt_dt = kw.get("fmt", "AUTO")
        cmd += [base_name + ext, "-f", fmt_dt]
        if not pot:
            cmd.append("-s")  # stride for NPOT
        if kw.get("mip", False):
            cmd.append("-m")
        if kw.get("dither", 0.0):
            cmd.extend(["-d", str(kw["dither"])])
        status = f"DT fmt={fmt_dt} {'stride' if not pot else 'POT'}"

    elif output_fmt == "dds":
        ext = ".dds"
        pc_fmt = kw.get("pc_fmt", "dxt1")
        cmd += [base_name + ext, "-f", pc_fmt.upper()]
        if kw.get("mip", True):
            cmd.append("-m")
        if kw.get("dither", 0.0):
            cmd.extend(["-d", str(kw["dither"])])
        status = f"DDS fmt={pc_fmt}"

    else:
        return f"[SKIP] {filename} (unknown format: {output_fmt})"

    if kw.get("verbose", False):
        cmd.append("-v")

    try:
        result = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        if result.returncode == 0:
            return f"[OK] {filename} → {ext[1:]} ({status})"
        else:
            return f"[FAIL] {filename}: {result.stderr.strip()}"
    except Exception as e:
        return f"[EXCEP] {filename}: {e}"


def batch_convert(start_dir: str, output_fmt: str, **kwargs):
    """Convert all PNGs in start_dir to the given format.

    output_fmt: 'pvr', 'dt', or 'dds'
    kwargs:
        tool: pvrtex path
        fmt: texture format for PVR (rgb565, argb1555, argb4444) or dt (AUTO)
        vq: bool, enable VQ compression (default: True, only for PVR)
        cb: codebook size for VQ ("256", "small", or int)
        pad_pot: bool, auto-pad NPOT to POT via -r UP (default: False)
        mip: bool, generate mipmaps
        dither: float, dither amount
        pc_fmt: dxt1 or dxt5 for DDS
        verbose: bool, pass -v for debug output
        workers: int, parallel workers
    """
    tool_path = kwargs.get("tool", TOOL)
    if not check_tool(tool_path):
        return

    tasks = []
    for root, dirs, files in os.walk(start_dir):
        for f in files:
            if f.lower().endswith(".png"):
                tasks.append((f, root, output_fmt, kwargs))

    if not tasks:
        print(f"No PNG files found in {start_dir}")
        return

    workers = kwargs.get("workers", multiprocessing.cpu_count())
    print(f"Converting {len(tasks)} PNGs to {output_fmt.upper()} ({workers} workers)...")

    with multiprocessing.Pool(processes=workers) as pool:
        for result in pool.imap_unordered(_convert_single, tasks):
            print(result)


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="PNG → PVR/DT/DDS converter")
    parser.add_argument("directory", nargs="?", default=".", help="Target directory")
    parser.add_argument("--fmt", default="pvr", choices=["pvr", "dt", "dds"],
                        help="Output format")
    parser.add_argument("--tex-fmt", default="rgb565",
                        choices=["rgb565", "argb1555", "argb4444", "AUTO"],
                        help="Texture format (PVR: rgb565/argb1555/argb4444, DT: AUTO)")
    parser.add_argument("--no-vq", action="store_true", help="Disable VQ compression")
    parser.add_argument("--cb", default="256", help="Codebook size")
    parser.add_argument("--pad-pot", action="store_true",
                        help="Auto-pad NPOT to POT with -r UP")
    parser.add_argument("--no-mip", action="store_true", help="Disable mipmaps")
    parser.add_argument("--dither", type=float, default=0.0, help="Dither amount")
    parser.add_argument("--pc-fmt", default="dxt1", choices=["dxt1", "dxt5"],
                        help="DDS format (DDS only)")
    parser.add_argument("--verbose", "-v", action="store_true", help="Verbose output")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Workers")
    args = parser.parse_args()

    batch_convert(
        os.path.abspath(args.directory),
        args.fmt,
        tool=TOOL,
        fmt=args.tex_fmt,
        vq=not args.no_vq,
        cb=args.cb,
        pad_pot=args.pad_pot,
        mip=not args.no_mip,
        dither=args.dither,
        pc_fmt=args.pc_fmt,
        verbose=args.verbose,
        workers=args.jobs or multiprocessing.cpu_count(),
    )
