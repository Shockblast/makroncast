import os
import struct
import multiprocessing
from PIL import Image
from lib import report


WAL_HEADER_SIZE = 56


def load_palette_from_colormap_pcx(path):
    try:
        with open(path, "rb") as f:
            f.seek(-769, os.SEEK_END)
            marker = f.read(1)
            if marker == b'\x0c':
                pal_bytes = f.read(768)
                if len(pal_bytes) == 768:
                    return [(pal_bytes[i], pal_bytes[i+1], pal_bytes[i+2]) for i in range(0, 768, 3)]
    except Exception:
        pass

    img = Image.open(path)
    if img.mode == "P":
        raw = img.getpalette()
        if raw and len(raw) >= 768:
            return [(raw[i], raw[i+1], raw[i+2]) for i in range(0, 768, 3)]

    img = img.convert("RGB")
    if img.width < 256:
        raise ValueError("Invalid colormap.pcx (width < 256)")
    return [img.getpixel((x, img.height - 1)) for x in range(256)]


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


def convert_wal_to_png(wal_path, png_path, palette):
    width, height, pixel_data = load_wal_texture(wal_path)
    if len(palette) < 256:
        raise ValueError("Invalid palette: fewer than 256 colors")
    pixels = [(0, 0, 0, 0) if i == 255 else (*palette[i], 255) for i in pixel_data]
    img = Image.new("RGBA", (width, height))
    img.putdata(pixels)
    os.makedirs(os.path.dirname(png_path), exist_ok=True)
    img.save(png_path, "PNG", compress_level=0)


def convert_single(args):
    src, dst, palette = args
    rel = os.path.relpath(src)
    try:
        src_size = os.path.getsize(src)
        convert_wal_to_png(src, dst, palette)
        dst_size = os.path.getsize(dst)
        return {"ok": True, "rel": rel, "src_size": src_size, "dst_size": dst_size,
                "src_ext": "WAL", "dst_ext": "PNG"}
    except Exception as e:
        return {"ok": False, "rel": rel, "src_ext": "WAL", "error": str(e)}


def batch_convert(input_base, output_base, palette, workers=None, force=False):
    tasks = []
    skipped = 0
    for root, _, files in os.walk(input_base):
        for fname in files:
            if not fname.lower().endswith(".wal"):
                continue
            src = os.path.join(root, fname)
            rel = os.path.relpath(src, input_base)
            dst = os.path.join(output_base, os.path.splitext(rel)[0] + ".png")
            if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
                skipped += 1
                continue
            tasks.append((src, dst, palette))

    if not tasks:
        return {"ok": 0, "fail": 0, "total_src": 0, "total_dst": 0}

    workers = workers or multiprocessing.cpu_count()
    if skipped:
        print(f"  [WAL] {len(tasks)} to convert, {skipped} skipped (up to date)")
    else:
        print(f"  [WAL] Converting {len(tasks)} WAL → PNG ({workers} workers)")

    with multiprocessing.Pool(processes=workers) as pool:
        results = pool.map(convert_single, tasks)

    ok = 0
    fail = 0
    total_src = 0
    total_dst = 0
    for r in results:
        if r["ok"]:
            total_src += r["src_size"]
            total_dst += r["dst_size"]
            ok += 1
            print(report.conv_line(r["rel"], r["src_ext"], r["src_size"], r["dst_ext"], r["dst_size"]))
        else:
            fail += 1
            print(report.conv_error(r["rel"], r["src_ext"], r.get("error", "")))

    if ok:
        print(f"    {report.conv_summary('WAL', 'PNG', total_src, total_dst, ok)}")
    return {"ok": ok, "fail": fail, "total_src": total_src, "total_dst": total_dst}


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Convert Quake2 WAL textures to PNG.")
    parser.add_argument("input_dir")
    parser.add_argument("output_dir")
    parser.add_argument("--palette", "-p", required=True)
    parser.add_argument("--jobs", "-j", type=int, default=None)
    args = parser.parse_args()
    palette = load_palette_from_colormap_pcx(args.palette)
    batch_convert(args.input_dir, args.output_dir, palette, args.jobs)
