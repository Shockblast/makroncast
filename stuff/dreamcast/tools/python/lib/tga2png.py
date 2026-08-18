import os
import multiprocessing
from PIL import Image
from lib import report


COLOR_KEY_RGB = (255, 0, 255)


def convert_tga_to_png(src, dst):
    with Image.open(src) as img:
        img.load()
        if img.mode == "P":
            rgba = img.convert("RGBA")
            alpha = rgba.getchannel("A")
            if alpha.getextrema() == (255, 255):
                pixels = list(img.getdata())
                mask = Image.new("L", img.size)
                mask.putdata([0 if p == 255 else 255 for p in pixels])
                rgba.putalpha(mask)
            out = rgba
        else:
            img = img.convert("RGBA")
            data = img.getdata()
            new_data = [(0, 0, 0, 0) if (item[0] == 255 and item[1] == 0 and item[2] == 255) else item for item in data]
            img.putdata(new_data)
            out = img
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        out.save(dst, "PNG", compress_level=0)


def convert_single(args):
    src, dst = args
    rel = os.path.relpath(src)
    try:
        src_size = os.path.getsize(src)
        convert_tga_to_png(src, dst)
        dst_size = os.path.getsize(dst)
        return {"ok": True, "rel": rel, "src_size": src_size, "dst_size": dst_size,
                "src_ext": "TGA", "dst_ext": "PNG"}
    except Exception as e:
        return {"ok": False, "rel": rel, "src_ext": "TGA", "error": str(e)}


def batch_convert(input_folder, output_folder, workers=None, force=False):
    if not os.path.exists(input_folder):
        return {"ok": 0, "fail": 0, "total_src": 0, "total_dst": 0}

    tasks = []
    skipped = 0
    for root, _, files in os.walk(input_folder):
        for f in files:
            if f.lower().endswith(".tga"):
                src = os.path.join(root, f)
                rel = os.path.relpath(src, input_folder)
                dst = os.path.join(output_folder, os.path.splitext(rel)[0] + ".png")
                if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
                    skipped += 1
                    continue
                tasks.append((src, dst))

    if not tasks:
        return {"ok": 0, "fail": 0, "total_src": 0, "total_dst": 0}

    workers = workers or multiprocessing.cpu_count()
    if skipped:
        print(f"  [TGA] {len(tasks)} to convert, {skipped} skipped (up to date)")
    else:
        print(f"  [TGA] Converting {len(tasks)} TGA → PNG ({workers} workers)")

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
        print(f"    {report.conv_summary('TGA', 'PNG', total_src, total_dst, ok)}")
    return {"ok": ok, "fail": fail, "total_src": total_src, "total_dst": total_dst}


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Convert Quake2 TGA images to PNG.")
    parser.add_argument("input_dir")
    parser.add_argument("output_dir")
    parser.add_argument("--jobs", "-j", type=int, default=None)
    args = parser.parse_args()
    batch_convert(args.input_dir, args.output_dir, args.jobs)
