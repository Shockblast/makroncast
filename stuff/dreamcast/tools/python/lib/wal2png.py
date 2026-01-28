import os
import struct
from PIL import Image


# ----------------------------
# Configuration: Now passed via arguments
# ----------------------------

WAL_HEADER_SIZE = 56  # name[32] + width + height + offsets[4]

# ----------------------------
# Quake 2 Palette (robust)
# ----------------------------

def load_palette_from_colormap_pcx(path):
    # First try to read raw palette at the end of the PCX file:
    try:
        with open(path, "rb") as f:
            f.seek(-769, os.SEEK_END)
            marker = f.read(1)
            if marker == b'\x0c':
                pal_bytes = f.read(768)
                if len(pal_bytes) == 768:
                    palette = [(pal_bytes[i], pal_bytes[i+1], pal_bytes[i+2]) for i in range(0, 768, 3)]
                    return palette
    except Exception:
        pass

    # If not a PCX with palette at the end, try with PIL:
    img = Image.open(path)
    # If image is in 'P' mode (palettized), getpalette() returns a list of 768 ints
    if img.mode == "P":
        raw = img.getpalette()
        if raw and len(raw) >= 768:
            palette = [(raw[i], raw[i+1], raw[i+2]) for i in range(0, 768, 3)]
            return palette

    # Fallback: use the last row (your original heuristic)
    img = img.convert("RGB")
    if img.width < 256:
        raise ValueError("Invalid colormap.pcx (width < 256) and could not extract palette")
    y = img.height - 1
    palette = [img.getpixel((x, y)) for x in range(256)]
    return palette


# ----------------------------
# WAL parsing
# ----------------------------

def load_wal_texture(path):
    with open(path, "rb") as f:
        header = f.read(WAL_HEADER_SIZE)
        if len(header) != WAL_HEADER_SIZE:
            raise ValueError("Incomplete WAL (short header)")

        name, width, height = struct.unpack("<32sii", header[:40])
        offsets = struct.unpack("<4i", header[40:56])

        offset0 = offsets[0]

        if width <= 0 or height <= 0:
            raise ValueError("Invalid dimensions")

        f.seek(0, os.SEEK_END)
        file_size = f.tell()

        pixel_count = width * height

        if offset0 < 0 or offset0 + pixel_count > file_size:
            raise ValueError("Invalid WAL offset or corrupt file")

        f.seek(offset0)
        pixel_data = f.read(pixel_count)

        if len(pixel_data) != pixel_count:
            raise ValueError("Incomplete pixel data")

        return width, height, pixel_data


# ----------------------------
# WAL → PNG Conversion (with transparency)
# ----------------------------

def convert_wal_to_png(wal_path, png_path, palette):
    width, height, pixel_data = load_wal_texture(wal_path)

    # Ensure palette has 256 entries
    if len(palette) < 256:
        raise ValueError("Invalid palette: fewer than 256 colors")

    # Build RGBA pixel list; index 255 -> transparent
    pixels = []
    for idx in pixel_data:
        # idx is already int if pixel_data is bytes; otherwise, force int()
        i = int(idx)
        if i == 255:
            pixels.append((0, 0, 0, 0))  # transparente
        else:
            r, g, b = palette[i]
            pixels.append((r, g, b, 255))

    img = Image.new("RGBA", (width, height))
    img.putdata(pixels)

    os.makedirs(os.path.dirname(png_path), exist_ok=True)
    img.save(png_path, "PNG")


# ----------------------------
# Batch processing
# ----------------------------



import multiprocessing

# ----------------------------
# Batch processing
# ----------------------------

def convert_single_wal(args):
    src, dst, palette = args
    try:
        convert_wal_to_png(src, dst, palette)
        return (True, os.path.relpath(src))
    except Exception as e:
        return (False, f"{os.path.relpath(src)} — {e}")

def batch_convert(input_base, output_base, palette, workers=None):
    tasks = []
    for root, _, files in os.walk(input_base):
        for fname in files:
            if not fname.lower().endswith(".wal"):
                continue

            src = os.path.join(root, fname)
            rel = os.path.relpath(src, input_base)
            dst = os.path.join(
                output_base,
                os.path.splitext(rel)[0] + ".png"
            )
            tasks.append((src, dst, palette))

    if not tasks:
        return

    print(f"Converting {len(tasks)} WAL files using {workers or 'auto'} workers...")
    
    with multiprocessing.Pool(processes=workers) as pool:
        for success, msg in pool.imap_unordered(convert_single_wal, tasks):
            if success:
                print(f"✔ {msg}")
            else:
                print(f"✘ {msg}")


# ----------------------------
# Entry point
# ----------------------------

if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Convert Quake2 WAL textures to PNG.")
    parser.add_argument("input_dir", help="Input directory containing WAL files")
    parser.add_argument("output_dir", help="Output directory for PNG files")
    parser.add_argument("--palette", "-p", required=True, help="Path to colormap.pcx")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Number of parallel jobs")

    args = parser.parse_args()

    palette = load_palette_from_colormap_pcx(args.palette)
    batch_convert(args.input_dir, args.output_dir, palette, args.jobs)
