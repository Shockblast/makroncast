#!/usr/bin/env python3
"""
Makroncast UI Atlas Packer
Packs PCX/PNG textures into atlases using MaxRects-BestShortSideFit.
"""

import argparse
import glob
import os
import sys

from PIL import Image

# Single source of truth for loose (non-atlas) pics lives in model.formats;
# make the toolchain importable when this script is run directly.
_TOOLS_PY = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "python"))
if _TOOLS_PY not in sys.path:
    sys.path.insert(0, _TOOLS_PY)
from model.formats import STANDALONE_PICS as EXCLUDED


_preset = "none"
_atlas_size = 512
_def_ext = ""


class MaxRects:
    class Rect:
        __slots__ = ("x", "y", "w", "h", "name", "data")

        def __init__(self, x, y, w, h, name="", data=None):
            self.x = x
            self.y = y
            self.w = w
            self.h = h
            self.name = name
            self.data = data

        def area(self):
            return self.w * self.h

    def __init__(self, width, height):
        self.width = width
        self.height = height
        self.free = [self.Rect(0, 0, width, height)]
        self.placed = []

    def insert(self, rw, rh, name="", data=None):
        best = None
        best_score = (float("inf"), float("inf"))

        for free in self.free:
            if rw <= free.w and rh <= free.h:
                dw = free.w - rw
                dh = free.h - rh
                score = (min(dw, dh), max(dw, dh))
                if score < best_score:
                    best_score = score
                    best = (free.x, free.y)

        if best is None:
            return None

        x, y = best
        placed = self.Rect(x, y, rw, rh, name, data)
        self.placed.append(placed)

        new_free = []
        for free in self.free:
            if self._overlaps(placed, free):
                new_free.extend(self._split(placed, free))
            else:
                new_free.append(free)
        self.free = new_free
        self._prune()

        return placed

    def _overlaps(self, a, b):
        return not (
            a.x >= b.x + b.w or a.x + a.w <= b.x
            or a.y >= b.y + b.h or a.y + a.h <= b.y
        )

    def _split(self, r, f):
        rects = []
        if r.x > f.x:
            rects.append(self.Rect(f.x, f.y, r.x - f.x, f.h))
        if r.x + r.w < f.x + f.w:
            rects.append(self.Rect(r.x + r.w, f.y, f.x + f.w - r.x - r.w, f.h))
        if r.y > f.y:
            rects.append(self.Rect(f.x, f.y, f.w, r.y - f.y))
        if r.y + r.h < f.y + f.h:
            rects.append(self.Rect(f.x, r.y + r.h, f.w, f.y + f.h - r.y - r.h))
        return [rr for rr in rects if rr.w > 0 and rr.h > 0]

    def _prune(self):
        i = 0
        while i < len(self.free):
            j = i + 1
            removed = False
            while j < len(self.free):
                a, b = self.free[i], self.free[j]
                if (
                    b.x >= a.x and b.y >= a.y
                    and b.x + b.w <= a.x + a.w
                    and b.y + b.h <= a.y + a.h
                ):
                    self.free.pop(j)
                    continue
                elif (
                    a.x >= b.x and a.y >= b.y
                    and a.x + a.w <= b.x + b.w
                    and a.y + a.h <= b.y + b.h
                ):
                    self.free.pop(i)
                    removed = True
                    break
                j += 1
            if not removed:
                i += 1


def pad_texture(img, border):
    """Add transparent border around the texture (prevent bilinear bleed)."""
    w, h = img.size
    pw, ph = w + 2 * border, h + 2 * border
    out = Image.new("RGBA", (pw, ph), (0, 0, 0, 0))
    out.paste(img.convert("RGBA"), (border, border))
    return out


def load_textures(input_dir):
    textures = []
    seen = set()

    # Prefer PNG over PCX: the cooking pipeline already handles palette transparency
    for ext in ("*.pcx", "*.PCX", "*.png", "*.PNG"):
        for path in sorted(glob.glob(os.path.join(input_dir, ext))):
            base = os.path.splitext(os.path.basename(path))[0].lower()
            name = base.rsplit(".", 1)[0] if "." in base else base
            if name in EXCLUDED:
                print(f"  [skip] {name}")
                continue
            if name.startswith("ui_atlas"):
                continue
            if name in seen:
                print(f"  [skip] {name} (duplicate)")
                continue
            try:
                # Prefer PNG over PCX (PNG already has correct alpha from pipeline)
                if path.lower().endswith('.pcx'):
                    png_path = os.path.splitext(path)[0] + '.png'
                    if os.path.isfile(png_path):
                        continue

                img = Image.open(path).convert("RGBA")

                # Fix Quake 2 palette transparency for PCX files
                if path.lower().endswith('.pcx'):
                    pixels = img.load()
                    pal_img = Image.open(path)
                    pal_img.load()
                    pal = pal_img.getpalette()
                    if pal and len(pal) >= 768:
                        idx_255_rgb = (pal[765], pal[766], pal[767])
                        for py in range(img.height):
                            for px in range(img.width):
                                rv, gv, bv, av = pixels[px, py]
                                if (rv, gv, bv) == idx_255_rgb and av == 255:
                                    pixels[px, py] = (rv, gv, bv, 0)

                textures.append((name, img))
                seen.add(name)
                print(f"  [load] {name}: {img.size[0]}x{img.size[1]}")
            except Exception as e:
                print(f"  [warn] {name}: {e}", file=sys.stderr)

    return textures


def pack_textures(textures, atlas_size, border):
    rects = []
    for name, img in textures:
        pw = img.size[0] + 2 * border
        ph = img.size[1] + 2 * border
        rects.append(MaxRects.Rect(0, 0, pw, ph, name, (img, img.size[0], img.size[1])))

    rects.sort(key=lambda r: r.area(), reverse=True)

    atlases = []
    atlas_id = 0

    while rects:
        packer = MaxRects(atlas_size, atlas_size)
        placed = []
        remaining = []

        for r in rects:
            result = packer.insert(r.w, r.h, r.name, r.data)
            if result is not None:
                placed.append(result)
            else:
                remaining.append(r)

        if not placed:
            oversized = remaining.pop(0)
            print(
                f"  [error] '{oversized.name}' ({oversized.w}x{oversized.h})"
                f" exceeds atlas {atlas_size}x{atlas_size} - dropped",
                file=sys.stderr,
            )
            rects = remaining
            continue

        atlases.append((atlas_id, placed, packer))
        atlas_id += 1
        rects = remaining

    return atlases


def render_atlas(placed_rects, atlas_size, border):
    canvas = Image.new("RGBA", (atlas_size, atlas_size), (0, 0, 0, 0))
    for rect in placed_rects:
        img, _, _ = rect.data
        padded = pad_texture(img, border)
        canvas.paste(padded, (rect.x, rect.y))
    return canvas


def make_def(atlases, atlas_size):
    lines = ["# Makroncast UI Atlas v1"]
    for aid, placed, _ in atlases:
        fname = f"ui_atlas_{aid}"
        if _def_ext:
            fname += "." + _def_ext
        lines.append(f"atlas {fname} {atlas_size} {atlas_size}")
        for rect in placed:
            lines.append(f"{rect.name} {rect.x} {rect.y} {rect.w} {rect.h}")
    return "\n".join(lines) + "\n"


def print_stats(atlases, total_textures, atlas_size):
    total_px = atlas_size * atlas_size * max(len(atlases), 1)
    used_px = 0
    print()
    print("Packing Statistics:")
    print(f"  Textures: {total_textures}")
    print(f"  Atlases: {len(atlases)}")
    print(f"  Atlas size: {atlas_size}x{atlas_size}")
    for aid, placed, _ in atlases:
        au = sum(r.w * r.h for r in placed)
        used_px += au
        cap = atlas_size * atlas_size
        print(f"  Atlas {aid}: {len(placed)} textures, {au}/{cap} px ({100 * au / cap:.1f}%)")
    te = 100 * used_px / max(total_px, 1)
    print(f"  Overall efficiency: {te:.1f}%")


def classify_texture(name):
    """Return (group_name, atlas_size) for a texture name based on --preset."""
    global _preset, _atlas_size
    if _preset == "none":
        return ("all", _atlas_size)
    if _preset == "menu":
        if (name.startswith("m_") or name.startswith("tag") or
            name == "pause" or name == "loading" or
            name == "backtile"):
            return ("menu", 512)
        return ("icons", 256)
    return ("all", _atlas_size)


def main():
    ap = argparse.ArgumentParser(description="Makroncast UI Atlas Packer")
    ap.add_argument("--input", required=True, help="Input directory with PCX/PNG textures")
    ap.add_argument("--output", required=True, help="Output directory for atlas files")
    ap.add_argument("--border", type=int, default=2, help="Border padding per side in pixels")
    ap.add_argument("--preset", default="none",
                    choices=["none", "menu"],
                    help="Group preset: 'menu' separates m_* (512) from others (256)")
    args = ap.parse_args()

    global _preset
    _preset = args.preset

    if not os.path.isdir(args.input):
        print(f"Error: '{args.input}' is not a directory", file=sys.stderr)
        sys.exit(1)

    os.makedirs(args.output, exist_ok=True)

    print(f"Loading textures from {args.input} ...")
    textures = load_textures(args.input)

    if not textures:
        print("No textures found.")
        sys.exit(0)

    print(f"\nLoaded {len(textures)} textures.")

    # Group textures by classification
    groups = {}  # group_name -> [(name, img), ...]
    group_sizes = {}  # group_name -> atlas_size
    for name, img in textures:
        gname, gsize = classify_texture(name)
        if gname not in groups:
            groups[gname] = []
            group_sizes[gname] = gsize
        groups[gname].append((name, img))

    print(f"Groups: {', '.join(f'{g} ({len(groups[g])} tex, {group_sizes[g]}px)' for g in groups)}")

    # Pack each group
    all_atlases = {}  # group_name -> [(atlas_id, placed, packer), ...]
    for gname, gtex in groups.items():
        gsize = group_sizes[gname]
        print(f"\nPacking '{gname}' into {gsize}x{gsize} atlases (border={args.border}) ...")
        atlases = pack_textures(gtex, gsize, args.border)
        all_atlases[gname] = atlases

    print()
    print("Rendering ...")
    atlas_counter = 0
    for gname in sorted(all_atlases.keys()):
        for aid, placed, packer in all_atlases[gname]:
            p = os.path.join(args.output, f"ui_atlas_{atlas_counter}.png")
            print(f"  {p}")
            gsize = group_sizes[gname]
            render_atlas(placed, gsize, args.border).save(p, "PNG")
            atlas_counter += 1

    dp = os.path.join(args.output, "ui_atlas.def")
    print(f"  {dp}")
    with open(dp, "w") as f:
        atlas_counter = 0
        lines = ["# Makroncast UI Atlas v1"]
        for gname in sorted(all_atlases.keys()):
            gsize = group_sizes[gname]
            for aid, placed, _ in all_atlases[gname]:
                fname = f"ui_atlas_{atlas_counter}"
                if _def_ext:
                    fname += f".{_def_ext}"
                lines.append(f"atlas {fname} {gsize} {gsize}")
                for rect in placed:
                    lines.append(f"{rect.name} {rect.x} {rect.y} {rect.w} {rect.h}")
                atlas_counter += 1
        f.write("\n".join(lines) + "\n")

    # Stats
    print()
    print("Packing Statistics:")
    total_textures = sum(len(groups[g]) for g in groups)
    print(f"  Textures: {total_textures}")
    atlas_counter = 0
    total_used = 0
    total_cap = 0
    for gname in sorted(all_atlases.keys()):
        gsize = group_sizes[gname]
        for aid, placed, _ in all_atlases[gname]:
            au = sum(r.w * r.h for r in placed)
            total_used += au
            cap = gsize * gsize
            total_cap += cap
            pct = 100 * au / cap
            fname = f"ui_atlas_{atlas_counter}"
            if _def_ext:
                fname += f".{_def_ext}"
            print(f"  {fname} ({gname}): {len(placed)} textures, {au}/{cap} px ({pct:.1f}%)")
            atlas_counter += 1
    te = 100 * total_used / max(total_cap, 1)
    print(f"  Overall efficiency: {te:.1f}%")
    print("Done.")


if __name__ == "__main__":
    main()
