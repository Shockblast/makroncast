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


EXCLUDED = frozenset({
    "quit", "conback", "victory", "colormap", "inventory", "conchars",
})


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
    w, h = img.size
    pw, ph = w + 2 * border, h + 2 * border
    out = Image.new("RGBA", (pw, ph))
    out.paste(img, (border, border))

    if border > 0:
        out.paste(img.crop((0, 0, w, 1)), (border, 0, border + w, border))
        out.paste(img.crop((0, h - 1, w, h)), (border, border + h, border + w, ph))
        out.paste(img.crop((0, 0, 1, h)), (0, border, border, border + h))
        out.paste(img.crop((w - 1, 0, w, h)), (border + w, border, pw, border + h))
        out.paste(img.crop((0, 0, 1, 1)), (0, 0, border, border))
        out.paste(img.crop((w - 1, 0, w, 1)), (border + w, 0, pw, border))
        out.paste(img.crop((0, h - 1, 1, h)), (0, border + h, border, ph))
        out.paste(img.crop((w - 1, h - 1, w, h)), (border + w, border + h, pw, ph))

    return out


def load_textures(input_dir):
    textures = []
    seen = set()

    for ext in ("*.pcx", "*.PCX", "*.png", "*.PNG"):
        for path in sorted(glob.glob(os.path.join(input_dir, ext))):
            base = os.path.splitext(os.path.basename(path))[0].lower()
            name = base.rsplit(".", 1)[0] if "." in base else base
            if name in EXCLUDED:
                print(f"  [skip] {name}")
                continue
            if name in seen:
                print(f"  [skip] {name} (duplicate)")
                continue
            try:
                img = Image.open(path).convert("RGBA")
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
            print(
                f"  [error] '{remaining[0].name}' ({remaining[0].w}x{remaining[0].h})"
                f" exceeds atlas {atlas_size}x{atlas_size}",
                file=sys.stderr,
            )
            remaining.pop(0)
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
        lines.append(f"atlas ui_atlas_{aid}.png {atlas_size} {atlas_size}")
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


def main():
    ap = argparse.ArgumentParser(description="Makroncast UI Atlas Packer")
    ap.add_argument("--input", required=True, help="Input directory with PCX/PNG textures")
    ap.add_argument("--output", required=True, help="Output directory for atlas files")
    ap.add_argument("--atlas-size", type=int, default=512, help="Atlas width/height in pixels")
    ap.add_argument("--border", type=int, default=2, help="Border padding per side in pixels")
    args = ap.parse_args()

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
    print(f"Packing into {args.atlas_size}x{args.atlas_size} atlases (border={args.border}) ...")

    atlases = pack_textures(textures, args.atlas_size, args.border)

    print()
    print("Rendering ...")
    for aid, placed, _ in atlases:
        p = os.path.join(args.output, f"ui_atlas_{aid}.png")
        print(f"  {p}")
        render_atlas(placed, args.atlas_size, args.border).save(p, "PNG")

    dp = os.path.join(args.output, "ui_atlas.def")
    print(f"  {dp}")
    with open(dp, "w") as f:
        f.write(make_def(atlases, args.atlas_size))

    print_stats(atlases, len(textures), args.atlas_size)
    print("Done.")


if __name__ == "__main__":
    main()
