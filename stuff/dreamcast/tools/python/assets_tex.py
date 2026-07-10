#!/usr/bin/env python3
"""Texture pipeline: WAL→PNG, PCX→PNG, TGA→PNG, PNG→PVR/DT/DDS."""

import os
import sys
import multiprocessing
from pathlib import Path

# Add project root for config imports
sys.path.insert(0, str(Path(__file__).parent))
import config
from lib import wal2png, pcx2png, tga2png
from lib.pvrconv import batch_convert as pvr_batch_convert


# ── PNG conversion (wal2png, pcx2png, tga2png) ──

def _convert_wal_to_png(staging_dir: str, jobs: int):
    tex_dir = os.path.join(staging_dir, "textures")
    palette = os.path.join(staging_dir, "pics", "colormap.pcx")
    if os.path.exists(tex_dir) and os.path.exists(palette):
        print("Converting WAL → PNG...")
        pal_data = wal2png.load_palette_from_colormap_pcx(palette)
        wal2png.batch_convert(tex_dir, tex_dir, pal_data, workers=jobs)


def _convert_pcx_to_png(staging_dir: str, jobs: int):
    for sub in ("pics", "models", "players", "sprites"):
        d = os.path.join(staging_dir, sub)
        if os.path.exists(d):
            print(f"Converting PCX → PNG in {sub}...")
            pcx2png.batch_convert(d, d, workers=jobs)


def _convert_tga_to_png(staging_dir: str, jobs: int):
    env_dir = os.path.join(staging_dir, "env")
    if os.path.exists(env_dir):
        print("Converting TGA → PNG in env...")
        tga2png.batch_convert(env_dir, env_dir, workers=jobs)


# ── Determine format per directory ──

def _tex_fmt_for_dir(path: str) -> str:
    """Return the pvrtex format for the given subdirectory."""
    rel = path.replace("\\", "/").rstrip("/")
    dirname = os.path.basename(rel)
    if dirname in ("pics", "sprites"):
        return config.TEX_FMT_UI
    elif dirname in ("models", "players", "env"):
        return config.TEX_FMT_MODELS
    else:
        return config.TEX_FMT_TEXTURES


# ── Main ──

def cmd_cook_tex(flags: dict):
    """Run cook --tex with the given flags."""
    type_ = flags.get("type", "debug")
    staging_dir = str(config.ASSETS_DIR)
    jobs = flags.get("jobs", multiprocessing.cpu_count())
    png_conv = flags.get("png_conv", False)
    pvr = flags.get("pvr", False)
    dxt = flags.get("dxt", False)

    if not os.path.exists(staging_dir):
        print(f"Error: staging directory '{staging_dir}' not found. Run unpack first.")
        sys.exit(1)

    # Step 1: --png-conv (WAL/PCX/TGA → PNG)
    if png_conv:
        print(f"[TEX] Stage 1: PNG conversion ({type_})...")
        _convert_wal_to_png(staging_dir, jobs)
        _convert_pcx_to_png(staging_dir, jobs)
        _convert_tga_to_png(staging_dir, jobs)

    # Step 2: PNG → target formats
    for subdir in ("textures", "pics", "sprites", "models", "players", "env"):
        full = os.path.join(staging_dir, subdir)
        if not os.path.isdir(full):
            continue
        tex_fmt = _tex_fmt_for_dir(full)

        has_pngs = any(f.lower().endswith(".png") for f in os.listdir(full))
        if not has_pngs:
            continue

        if pvr:
            print(f"[TEX] PNG→PVR ({subdir}/, fmt={tex_fmt})...")
            pvr_batch_convert(full, "pvr",
                              tool=config.PVRTEX_PATH,
                              fmt=tex_fmt,
                              cb=config.TEX_CB,
                              mip=config.TEX_MIP,
                              dither=config.TEX_DITHER,
                              workers=jobs)

        if dxt and config.TEX_PC_FMT:
            print(f"[TEX] PNG→DDS ({subdir}/, fmt={config.TEX_PC_FMT})...")
            pvr_batch_convert(full, "dds",
                              tool=config.PVRTEX_PATH,
                              pc_fmt=config.TEX_PC_FMT,
                              mip=config.TEX_MIP,
                              workers=jobs)

    print("[TEX] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Texture Cooker")
    parser.add_argument("--png-conv", action="store_true",
                        help="Convert WAL/PCX/TGA→PNG first")
    parser.add_argument("--pvr", action="store_true",
                        help="Convert PNG→PVR VQ (DC)")
    parser.add_argument("--dxt", action="store_true",
                        help="Convert PNG→DDS DXT (PC)")
    parser.add_argument("--jobs", "-j", type=int, default=None,
                        help=f"Parallel workers (default: all cores)")
    parser.add_argument("--type", default="debug", choices=["debug", "release"],
                        help="Build type")
    args = parser.parse_args()

    if not any((args.png_conv, args.pvr, args.dxt)):
        parser.print_help()
        sys.exit(1)

    cmd_cook_tex(vars(args))


if __name__ == "__main__":
    main()
