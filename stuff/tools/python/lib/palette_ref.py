#!/usr/bin/env python3
"""
Palette Reference Tool - replicates RGB565/ARGB1555 formulas from palette.c.

Formulas:
  RGB565:   r5 = (r * 31 + 127) / 255
            g6 = (g * 63 + 127) / 255
            b5 = (b * 31 + 127) / 255
            out = (r5 << 11) | (g6 << 5) | b5

  ARGB1555: r5 = (r * 31 + 127) / 255
            g5 = (g * 31 + 127) / 255
            b5 = (b * 31 + 127) / 255
            a1 = 1 if a > 128 else 0
            out = (a1 << 15) | (r5 << 10) | (g5 << 5) | b5
"""
import sys
import json
from PIL import Image


def load_palette(path):
    """Load 256-entry RGB palette from colormap.pcx or custom palette file."""
    try:
        with Image.open(path) as img:
            if img.mode == "P":
                raw = img.getpalette()
                if raw and len(raw) >= 768:
                    return [(raw[i], raw[i+1], raw[i+2]) for i in range(0, 768, 3)]
            img = img.convert("RGB")
            if img.width < 256:
                raise ValueError("Image too narrow for palette extraction")
            return [img.getpixel((x, img.height - 1)) for x in range(256)]
    except FileNotFoundError:
        print(f"Error: '{path}' not found.")
        sys.exit(1)


def to_rgb565(r, g, b, a=255):
    r5 = (r * 31 + 127) // 255
    g6 = (g * 63 + 127) // 255
    b5 = (b * 31 + 127) // 255
    return (r5 << 11) | (g6 << 5) | b5


def to_argb1555(r, g, b, a=255):
    r5 = (r * 31 + 127) // 255
    g5 = (g * 31 + 127) // 255
    b5 = (b * 31 + 127) // 255
    a1 = 0 if a > 128 else 1
    return (a1 << 15) | (r5 << 10) | (g5 << 5) | b5


def format_palette(entries, fmt="text"):
    if fmt == "json":
        return json.dumps(entries, indent=2)
    lines = []
    for i, e in enumerate(entries):
        lines.append(f"{i:3d}: RGB({e['r']:3d},{e['g']:3d},{e['b']:3d}) "
                     f"RGB565=0x{e['rgb565']:04X} "
                     f"ARGB1555=0x{e['argb1555']:04X}")
    return "\n".join(lines)


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Palette Reference Tool")
    parser.add_argument("palette", nargs="?", default="colormap.pcx",
                        help="Path to colormap.pcx or palette image")
    parser.add_argument("--format", choices=["text", "json"], default="text",
                        help="Output format")
    parser.add_argument("--alpha", type=int, default=255,
                        help="Alpha value for all entries (default: 255)")
    args = parser.parse_args()

    palette = load_palette(args.palette)
    entries = []
    for i, (r, g, b) in enumerate(palette):
        a = 0 if i == 255 else args.alpha
        entries.append({
            "index": i,
            "r": r, "g": g, "b": b, "a": a,
            "rgb565": to_rgb565(r, g, b, a),
            "argb1555": to_argb1555(r, g, b, a),
        })

    print(format_palette(entries, args.format))


if __name__ == "__main__":
    main()
