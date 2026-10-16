#!/usr/bin/env python3
"""
Makroncast - Atlas Memory Calculator

Scans game texture directories (WAL, PCX, TGA, PNG), estimates individual
VQ sizes vs. atlas-packed VQ sizes, and recommends optimal atlas strategy.

Usage:
    python3 atlas_calculator.py [--basedir PATH] [--atlas-size N] [--csv]

    --basedir PATH     Path to gamedata/assets/ (default: ../../gamedata/assets)
    --atlas-size N     Atlas size in pixels (default: 512, can be 1024)
    --csv              Export per-texture CSV
    --quick            Skip per-texture listing, only show summary per class
"""

import os
import sys
import struct
import csv
import math

# ── Optional colorama ──────────────────────────────────────────────
try:
    from colorama import Fore, Style, init
    init(autoreset=True)
    HAVE_COLOR = True
except ImportError:
    HAVE_COLOR = False

# Wrappers that no-op when colorama is absent
def green(t): return f"\033[32m{t}\033[0m" if HAVE_COLOR else t
def yellow(t): return f"\033[33m{t}\033[0m" if HAVE_COLOR else t
def red(t): return f"\033[31m{t}\033[0m" if HAVE_COLOR else t
def cyan(t): return f"\033[36m{t}\033[0m" if HAVE_COLOR else t
def white(t): return f"\033[37m{t}\033[0m" if HAVE_COLOR else t
def bold(t): return f"\033[1m{t}\033[0m" if HAVE_COLOR else t

# ── Constants ──────────────────────────────────────────────────────
WAL_HEADER_SIZE = 56
PCX_HEADER_SIZE = 128
TGA_HEADER_SIZE = 18

# Per-class config (matches cooking pipeline)
CLASS_CONFIG = {
    "textures": {"ext": ".wal",  "fmt": "rgb565",    "vq": True,   "mip": True,   "atlasable": False},
    "pics":     {"ext": ".pcx",  "fmt": "argb1555",  "vq": True,   "mip": False,  "atlasable": True},
    "sprites":  {"ext": ".pcx",  "fmt": "argb1555",  "vq": True,   "mip": False,  "atlasable": True},
    "models":   {"ext": ".pcx",  "fmt": "rgb565",    "vq": True,   "mip": True,   "atlasable": False},
    "players":  {"ext": ".pcx",  "fmt": "rgb565",    "vq": True,   "mip": True,   "atlasable": False},
    "env":      {"ext": ".tga",  "fmt": "rgb565",    "vq": True,   "mip": False,  "atlasable": False},
}

# ── Header parsers ────────────────────────────────────────────────

def read_wal(path):
    try:
        with open(path, "rb") as f:
            h = f.read(WAL_HEADER_SIZE)
            if len(h) < WAL_HEADER_SIZE:
                return None
            name, w, hdr_h = struct.unpack("<32s2i", h[:40])
            if w <= 0 or hdr_h <= 0 or w > 4096 or hdr_h > 4096:
                return None
            name = name.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
            return {"name": name, "width": w, "height": hdr_h}
    except Exception:
        return None


def read_pcx(path):
    try:
        with open(path, "rb") as f:
            h = f.read(PCX_HEADER_SIZE)
            if len(h) < PCX_HEADER_SIZE or h[0] != 10:
                return None
            # Xmin, Ymin, Xmax, Ymax are at offsets 4,6,8,10 (little-endian 16-bit)
            xmin, ymin, xmax, ymax = struct.unpack("<HHHH", h[4:12])
            w = xmax - xmin + 1
            hdr_h = ymax - ymin + 1
            if w <= 0 or hdr_h <= 0 or w > 4096 or hdr_h > 4096:
                return None
            return {"name": os.path.basename(path), "width": w, "height": hdr_h}
    except Exception:
        return None


def read_tga(path):
    try:
        with open(path, "rb") as f:
            h = f.read(TGA_HEADER_SIZE)
            if len(h) < TGA_HEADER_SIZE:
                return None
            # Width at offset 12, height at offset 14 (little-endian 16-bit)
            w, hdr_h = struct.unpack("<HH", h[12:16])
            if w <= 0 or hdr_h <= 0 or w > 4096 or hdr_h > 4096:
                return None
            return {"name": os.path.basename(path), "width": w, "height": hdr_h}
    except Exception:
        return None


def read_png(path):
    try:
        with open(path, "rb") as f:
            sig = f.read(8)
            if sig != b"\x89PNG\r\n\x1a\n":
                return None
            ihdr = f.read(16)
            if ihdr[4:8] != b"IHDR":
                return None
            w, hdr_h = struct.unpack(">II", ihdr[8:16])
            if w <= 0 or hdr_h <= 0 or w > 8192 or hdr_h > 8192:
                return None
            return {"name": os.path.basename(path), "width": w, "height": hdr_h}
    except Exception:
        return None


# ── Size estimators ──────────────────────────────────────────────

def next_pow2(n):
    return 1 << (n - 1).bit_length()


def estimate_vq_file_size(w, h, has_mip=False):
    """VQ compressed file/VRAM size (indices + codebook)."""
    bw = max(1, w // 2)
    bh = max(1, h // 2)
    size = bw * bh + 2048   # index array + codebook
    if has_mip:
        # Each mip level: w/2 * h/2 / 4 (since VQ blocks half each level)
        # Simplified: 33% overhead for mip chain
        size += size // 3
    return size


def estimate_vram_footprint(w, h, fmt, vq_enabled, has_mip=False):
    """
    VRAM footprint (conservative - matches metrics_vram.c):
    - VQ: tracked as 2 BPP (decompressed size) per metrics_vram.c
    - Non-VQ: actual bpp of format (2 for rgb565/argb1555, 4 for argb8888)
    """
    if vq_enabled:
        bpp = 2  # metrics_vram.c reports VQ as 16bpp (2 bytes/px) - overestimate
    else:
        if fmt in ("rgb565", "argb1555", "argb4444"):
            bpp = 2
        else:
            bpp = 4  # fallback

    size = w * h * bpp
    if has_mip:
        size += size // 3  # ~33% mip overhead
    return size


def estimate_vram_compressed(w, h, vq_enabled, has_mip=False):
    """
    VRAM footprint REAL (size of compressed data stored in VRAM).
    - VQ: same as file size (indices + codebook), PVR stores compressed
    - Non-VQ: same as conservative (no hardware compression)
    """
    if vq_enabled:
        # VQ stays compressed in VRAM: index array + codebook
        bw = max(1, w // 2)
        bh = max(1, h // 2)
        size = bw * bh + 2048
        if has_mip:
            size += size // 3
        return size
    else:
        # No hardware compression - use actual pixel bpp
        return estimate_vram_footprint(w, h, "rgb565", False, has_mip)


def estimate_raw_file_size(w, h, fmt):
    """Uncompressed texture file size (PNG conversion intermediate)."""
    if fmt in ("rgb565", "argb1555", "argb4444"):
        return w * h * 2
    return w * h * 4


def pot_padded(w, h):
    """Return POT dimensions after padding."""
    return next_pow2(w), next_pow2(h)


def npot_penalty(w, h):
    """Extra % of padding waste for NPOT textures."""
    pw, ph = pot_padded(w, h)
    total = pw * ph
    used = w * h
    return (total - used) / total * 100 if total > 0 else 0


# ── Shelf bin-packing (simpler than MaxRects, good enough for estimates) ──

class ShelfPacker:
    """Simple shelf-based bin-packer. Rects are sorted by height descending."""

    def __init__(self, width, height):
        self.width = width
        self.height = height
        self.shelves = []  # list of (y, used_x, shelf_height)
        self.allocated = []

    def insert(self, rw, rh):
        # Try to place in existing shelf
        for i, (sy, used_x, sh) in enumerate(self.shelves):
            if sh >= rh and self.width - used_x >= rw:
                self.allocated.append((used_x, sy, rw, rh))
                self.shelves[i] = (sy, used_x + rw, sh)
                return True
        # Try to create new shelf
        sy = sum(sh for _, _, sh in self.shelves)
        if sy + rh <= self.height and self.width >= rw:
            self.shelves.append((sy, rw, rh))
            self.allocated.append((0, sy, rw, rh))
            return True
        return False


# ── Atlas simulation ──────────────────────────────────────────────

def simulate_atlas(rects, max_size=512):
    """Try to pack rects into N atlases of max_size^2. Returns packing results."""
    rects = sorted(rects, key=lambda r: -max(r[0], r[1]))
    atlases = []
    remaining = list(rects)

    # Try increasing atlas sizes
    if max_size >= 1024:
        sizes = [256, 512, 1024]
    else:
        sizes = [256, 512]

    best_result = None
    for size in sizes:
        if size > max_size:
            continue
        atlases = []
        remaining = list(rects)
        while remaining:
            packer = ShelfPacker(size, size)
            packed = []
            still = []
            for r in remaining:
                if packer.insert(r[0], r[1]):
                    packed.append(r)
                else:
                    still.append(r)
            if not packed:
                break  # Nothing more fits at this size
            atlases.append({"size": size, "packed": packed, "rects": packer.allocated})
            remaining = still
            if not remaining:
                break
        if not remaining:
            best_result = {
                "atlases": atlases,
                "unpacked": [],
                "num_atlases": len(atlases),
                "num_unpacked": 0,
            }
            # Found a size that works, prefer smaller atlases
            return best_result

    return {
        "atlases": atlases if atlases else [],
        "unpacked": remaining,
        "num_atlases": len(atlases),
        "num_unpacked": len(remaining),
    }


# ── Texture scanning ──────────────────────────────────────────────

def scan_directory(base_dir, class_name, config):
    """Scan a single texture class directory. Returns list of texture dicts."""
    subdir = os.path.join(base_dir, class_name)
    if not os.path.isdir(subdir):
        return []

    ext = config["ext"]
    results = []

    for root, dirs, files in os.walk(subdir):
        for fname in sorted(files):
            low = fname.lower()
            if not low.endswith(ext):
                continue
            base_name = fname[:-(len(ext))]
            path = os.path.join(root, fname)
            rel = os.path.relpath(path, base_dir)

            # Prefer PNG if available (it's what pvrtex actually processes)
            png_path = os.path.join(root, f"{base_name}.png")
            info = read_png(png_path) if os.path.isfile(png_path) else None
            if not info:
                if ext == ".wal":
                    info = read_wal(path)
                elif ext == ".pcx":
                    info = read_pcx(path)
                elif ext == ".tga":
                    info = read_tga(path)

            if not info:
                continue

            w, h = info["width"], info["height"]
            fmt = config["fmt"]
            vq = config["vq"]
            mip = config["mip"]

            pw, ph = pot_padded(w, h)
            # Always store POT for VQ (VQ requires POT)
            vq_w, vq_h = pw, ph

            vq_file = estimate_vq_file_size(vq_w, vq_h, mip)
            vram = estimate_vram_footprint(vq_w, vq_h, fmt, vq, mip)
            vram_real = estimate_vram_compressed(vq_w, vq_h, vq, mip)
            raw = estimate_raw_file_size(w, h, fmt)

            results.append({
                "class": class_name,
                "path": rel,
                "name": info["name"],
                "width": w,
                "height": h,
                "pot_w": pw,
                "pot_h": ph,
                "is_pot": w == pw and h == ph,
                "fmt": fmt,
                "vq": vq,
                "mip": mip,
                "vq_file_bytes": vq_file,
                "vram_bytes": vram,
                "vram_compressed_bytes": vram_real,
                "raw_bytes": raw,
            })

    return results


# ── Reporting ─────────────────────────────────────────────────────

def fmt_bytes(n):
    for unit in ("B", "KiB", "MiB"):
        if abs(n) < 1024:
            return f"{n:.1f} {unit}"
        n /= 1024
    return f"{n:.1f} GiB"


def fmt_pct(part, total):
    if total == 0:
        return "-"
    return f"{part / total * 100:.1f}%"


def print_summary_header(text):
    print()
    print("═" * 72)
    print(f"  {text}")
    print("═" * 72)


def report_class(textures, class_name, config, atlas_size):
    """Report for a single texture class, with optional atlas simulation."""
    if not textures:
        print(f"  {yellow( '(empty)')}")
        return

    n = len(textures)
    total_vq_file = sum(t["vq_file_bytes"] for t in textures)
    total_vram = sum(t["vram_bytes"] for t in textures)
    total_vram_real = sum(t["vram_compressed_bytes"] for t in textures)
    total_raw = sum(t["raw_bytes"] for t in textures)
    npot_count = sum(1 for t in textures if not t["is_pot"])
    npot_waste = sum(
        (t["pot_w"] * t["pot_h"] - t["width"] * t["height"]) * 2
        for t in textures if not t["is_pot"]
    )

    print(f"  {cyan( f'{class_name}/')}  ({n} textures, format={config['fmt']}, "
          f"VQ={'yes' if config['vq'] else 'no'}, mip={'yes' if config['mip'] else 'no'})")
    print(f"    Raw source (16-bit):  {white( fmt_bytes(total_raw))}")
    print(f"    Individual VQ file:   {green( fmt_bytes(total_vq_file))}")
    print(f"    VRAM (conservador):   {yellow( fmt_bytes(total_vram))}")
    print(f"    VRAM (comprimido):    {green( fmt_bytes(total_vram_real))}")
    print(f"    Texture binds:        {n}")
    if npot_count:
        est = fmt_bytes(npot_waste)
        print(f"    NPOT textures:        {npot_count} ({red( f'~{est} waste')})")

    # Atlas simulation (only for atlasable classes)
    if config["atlasable"] and atlas_size:
        print()
        # 2px border per rect, cap at atlas_size
        rects = [
            (min(t["pot_w"] + 2, atlas_size), min(t["pot_h"] + 2, atlas_size), t)
            for t in textures
        ]
        result = simulate_atlas([(r[0], r[1]) for r in rects], atlas_size)

        if result["num_unpacked"] == 0 and result["num_atlases"] > 0:
            na = result["num_atlases"]
            # Each atlas in VQ
            atlas_vq = sum(
                estimate_vq_file_size(a["size"], a["size"], has_mip=False)
                for a in result["atlases"]
            )
            atlas_vram = sum(
                estimate_vram_footprint(a["size"], a["size"], config["fmt"], config["vq"], has_mip=False)
                for a in result["atlases"]
            )
            atlas_vram_real = sum(
                estimate_vram_compressed(a["size"], a["size"], config["vq"], has_mip=False)
                for a in result["atlases"]
            )

            # Area efficiency
            total_packed = sum(rw * rh for rw, rh, t in rects)
            total_atlas_area = sum(a["size"] ** 2 for a in result["atlases"])
            efficiency = total_packed / total_atlas_area * 100 if total_atlas_area > 0 else 0

            # Individual vs atlas
            vq_savings = total_vq_file - atlas_vq
            vram_savings = total_vram - atlas_vram
            vram_real_savings = total_vram_real - atlas_vram_real
            bind_savings = n - na  # binds go from n to 1 per atlas

            print(f"    ── Atlas ({atlas_size}×{atlas_size}) ──")
            print(f"    Atlases needed:       {na}")
            print(f"    Pack efficiency:      {efficiency:.1f}%")
            print(f"    Atlas VQ file:        {green( fmt_bytes(atlas_vq))}  "
                  f"({fmt_pct(atlas_vq, total_vq_file)} of individual)")
            print(f"    Atlas VRAM (conserv): {yellow(fmt_bytes(atlas_vram))}  "
                  f"({fmt_pct(atlas_vram, total_vram)} of individual)")
            print(f"    Atlas VRAM (comprim): {green( fmt_bytes(atlas_vram_real))}  "
                  f"({fmt_pct(atlas_vram_real, total_vram_real)} of individual)")
            if vq_savings > 0:
                print(f"    VQ file savings:      {green( f'+{fmt_bytes(vq_savings)}')}")
            if vram_savings > 0:
                print(f"    VRAM savings:         {green( f'+{fmt_bytes(vram_savings)}')}")
            if bind_savings > 0:
                print(f"    Bind reduction:       {green( f'{n} → {na} ({bind_savings} fewer)')}")

            # Per-atlas details
            for i, a in enumerate(result["atlases"]):
                avq = estimate_vq_file_size(a["size"], a["size"], has_mip=False)
                avram = estimate_vram_footprint(a["size"], a["size"], config["fmt"], config["vq"], has_mip=False)
                avram_real = estimate_vram_compressed(a["size"], a["size"], config["vq"], has_mip=False)
                n_packed = len(a["packed"])
                packed_area = sum(rw * rh for rx, ry, rw, rh in a["rects"])
                ae = packed_area / (a["size"] ** 2) * 100
                print(f"      Atlas #{i+1}: {n_packed} rects, {fmt_bytes(avq)} VQ, "
                      f"{fmt_bytes(avram_real)} VRAM (real), {ae:.1f}% full")
        else:
            reason = f"{result['num_unpacked']} unpacked" if result['num_unpacked'] else "no fit"
            print(f"    {red( f'✗ Cannot fit in {atlas_size}×{atlas_size}: {reason}')}")
            if atlas_size < 1024:
                print(f"      Try --atlas-size 1024")


def report_global(all_textures):
    """Global summary across all classes."""
    print()
    print("═" * 72)
    print("  GLOBAL SUMMARY")
    print("═" * 72)

    total_vq = sum(t["vq_file_bytes"] for t in all_textures)
    total_vram = sum(t["vram_bytes"] for t in all_textures)
    total_vram_real = sum(t["vram_compressed_bytes"] for t in all_textures)
    total_raw = sum(t["raw_bytes"] for t in all_textures)
    total_n = len(all_textures)

    # By class
    classes = set(t["class"] for t in all_textures)
    print(f"  Total textures:       {total_n}")
    print(f"  Total raw (16-bit):   {fmt_bytes(total_raw)}")
    print(f"  Total VQ file:        {green( fmt_bytes(total_vq))}")
    print(f"  Total VRAM (conserv): {yellow( fmt_bytes(total_vram))}")
    print(f"  Total VRAM (real):    {green( fmt_bytes(total_vram_real))}")
    print(f"  Compresión vs raw:    {total_raw/max(total_vram_real,1):.1f}:1")
    print()

    # Per-class table
    header = f"  {'Class':<12} {'Count':>6} {'VQ File':>10} {'VRAM real':>10} {'Raw':>10} {'Atlasable':>10}"
    print(header)
    print("  " + "-" * len(header))
    for cls in sorted(classes):
        tex = [t for t in all_textures if t["class"] == cls]
        vq = sum(t["vq_file_bytes"] for t in tex)
        vr = sum(t["vram_compressed_bytes"] for t in tex)
        rw = sum(t["raw_bytes"] for t in tex)
        at = "yes" if CLASS_CONFIG[cls]["atlasable"] else "no"
        print(f"  {cls:<12} {len(tex):>6} {fmt_bytes(vq):>10} {fmt_bytes(vr):>10} "
              f"{fmt_bytes(rw):>10} {at:>10}")
    print()


# ── Main ──────────────────────────────────────────────────────────

def main():
    import argparse

    parser = argparse.ArgumentParser(description="Makroncast Atlas Memory Calculator")
    parser.add_argument("--basedir", default=None,
                        help="Path to gamedata/assets/ (default: auto-detect)")
    parser.add_argument("--atlas-size", type=int, default=512,
                        help="Atlas size in pixels (default: 512, can be 1024)")
    parser.add_argument("--csv", action="store_true",
                        help="Export per-texture CSV")
    parser.add_argument("--quick", action="store_true",
                        help="Skip per-texture listing, show summary only")
    args = parser.parse_args()

    # Base directory
    if args.basedir:
        base_dir = args.basedir
    else:
        # Try common relative paths
        script_dir = os.path.dirname(os.path.abspath(__file__))
        candidates = [
            os.path.join(script_dir, "..", "..", "..", "gamedata", "assets"),
            os.path.join(script_dir, "..", "..", "gamedata", "assets"),
            os.path.join(os.getcwd(), "gamedata", "assets"),
        ]
        base_dir = None
        for c in candidates:
            if os.path.isdir(os.path.join(c, "textures")):
                base_dir = os.path.normpath(c)
                break
        if not base_dir:
            print("Error: Cannot find gamedata/assets/. Use --basedir")
            sys.exit(1)

    base_dir = os.path.abspath(base_dir)
    print(f"Scanning: {base_dir}")
    print(f"Atlas size: {args.atlas_size}×{args.atlas_size}")

    # Scan each class
    all_textures = []
    per_class = {}

    for cls, config in CLASS_CONFIG.items():
        tex = scan_directory(base_dir, cls, config)
        per_class[cls] = tex
        all_textures.extend(tex)

    # ── Per-class reports ──
    for cls, config in CLASS_CONFIG.items():
        tex = per_class[cls]
        if not tex:
            continue
        print_summary_header(f"{cls}/")
        if not args.quick:
            # List first few textures
            for t in tex[:5]:
                pot = "POT" if t["is_pot"] else f"NPOT→{t['pot_w']}×{t['pot_h']}"
                print(f"    {t['name']:<32} {t['width']}×{t['height']:<5} {pot:<15} "
                      f"VQ:{fmt_bytes(t['vq_file_bytes']):>8}  VRAM:{fmt_bytes(t['vram_bytes']):>8}")
            if len(tex) > 5:
                print(f"    ... and {len(tex) - 5} more")
            print()
        report_class(tex, cls, config, args.atlas_size)

    # ── Global report ──
    report_global(all_textures)

    # ── Atlasable recommendation ──
    print("═" * 72)
    print("  ATLAS RECOMMENDATION")
    print("═" * 72)
    for cls, config in CLASS_CONFIG.items():
        if not config["atlasable"]:
            continue
        tex = per_class[cls]
        if not tex:
            continue
        total_vq = sum(t["vq_file_bytes"] for t in tex)
        total_vram_real = sum(t["vram_compressed_bytes"] for t in tex)
        total_n = len(tex)
        rects = [(min(t["pot_w"] + 2, args.atlas_size), min(t["pot_h"] + 2, args.atlas_size)) for t in tex]
        result = simulate_atlas(rects, args.atlas_size)

        if result["num_unpacked"] == 0 and result["num_atlases"] > 0:
            na = result["num_atlases"]
            atlas_vq = sum(
                estimate_vq_file_size(a["size"], a["size"], has_mip=False)
                for a in result["atlases"]
            )
            atlas_vram_real = sum(
                estimate_vram_compressed(a["size"], a["size"], True, has_mip=False)
                for a in result["atlases"]
            )
            savings_pct = (1 - atlas_vq / total_vq) * 100 if total_vq > 0 else 0
            bind_red = total_n - na
            print(f"  ✅ {green( f'{cls}/:')} {total_n} textures → "
                  f"{na} atlas{'es' if na>1 else ''} ({args.atlas_size}×{args.atlas_size})")
            print(f"     VQ: {fmt_bytes(total_vq)} → {green( fmt_bytes(atlas_vq))} "
                  f"({savings_pct:+.1f}%), "
                  f"VRAM: {fmt_bytes(total_vram_real)} → {green( fmt_bytes(atlas_vram_real))}, "
                  f"binds: {total_n} → {na} ({green( f'-{bind_red}')})")
        else:
            print(f"  ❌ {red( f'{cls}/:')} {total_n} textures - "
                  f"DOES NOT FIT in {args.atlas_size}×{args.atlas_size}")
            if args.atlas_size < 1024:
                print(f"     Try --atlas-size 1024")

    # ── Un-atlasable classes ──
    for cls, config in CLASS_CONFIG.items():
        if config["atlasable"]:
            continue
        tex = per_class[cls]
        if not tex:
            continue
        reason = "uses GL_REPEAT" if cls == "textures" else "dynamic per-model load"
        print(f"  ⚠️  {yellow( f'{cls}/:')} {len(tex)} textures - not atlasable ({reason})")

    print()

    # ── CSV export ──
    if args.csv and all_textures:
        csv_path = os.path.join(os.getcwd(), "texture_atlas_analysis.csv")
        with open(csv_path, "w", newline="", encoding="utf-8") as f:
            fieldnames = [
                "class", "path", "width", "height", "pot_w", "pot_h",
                "is_pot", "fmt", "vq", "mip", "vq_file_bytes",
                "vram_bytes", "vram_compressed_bytes", "raw_bytes"
            ]
            writer = csv.DictWriter(f, fieldnames=fieldnames, extrasaction="ignore")
            writer.writeheader()
            writer.writerows(all_textures)
        print(f"  CSV exported: {csv_path}")


if __name__ == "__main__":
    main()
