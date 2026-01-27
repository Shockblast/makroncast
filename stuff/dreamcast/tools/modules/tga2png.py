import os
from PIL import Image


# Standard Quake Magenta (R=255, G=0, B=255)
COLOR_KEY_RGB = (255, 0, 255)

def convert_tga_to_png(src, dst):
    # Open the image
    with Image.open(src) as img:
        img.load()

        # --- CASE A: INDEXED IMAGE ---
        if img.mode == "P":
            pixels = list(img.getdata())

            # Alpha channel: transparent if index = 255
            alpha_channel = [0 if p == 255 else 255 for p in pixels]

            rgba_img = img.convert("RGBA")
            mask = Image.new("L", img.size)
            mask.putdata(alpha_channel)

            rgba_img.putalpha(mask)
            out = rgba_img

        # --- CASE B: RGB/RGBA IMAGE ---
        else:
            img = img.convert("RGBA")
            data = img.getdata()
            new_data = []

            for item in data:
                if item[0] == 255 and item[1] == 0 and item[2] == 255:
                    new_data.append((0, 0, 0, 0))
                else:
                    new_data.append(item)

            img.putdata(new_data)
            out = img

        # Ensure destination folder exists
        os.makedirs(os.path.dirname(dst), exist_ok=True)

        # Save as PNG
        out.save(dst, "PNG")


import multiprocessing

def convert_single_tga(args):
    src, dst = args
    try:
        convert_tga_to_png(src, dst)
        return (True, os.path.relpath(src))
    except Exception as e:
        return (False, f"{os.path.relpath(src)} — {e}")

def batch_convert(input_folder, output_folder, workers=None):
    if not os.path.exists(input_folder):
        print(f"The folder '{input_folder}' does not exist.")
        return

    tasks = []
    for root, _, files in os.walk(input_folder):
        for f in files:
            if f.lower().endswith(".tga"):
                src_path = os.path.join(root, f)
                rel_path = os.path.relpath(src_path, input_folder)
                dst_path = os.path.join(output_folder, os.path.splitext(rel_path)[0] + ".png")
                tasks.append((src_path, dst_path))

    if not tasks:
        return

    print(f"Converting {len(tasks)} TGA files using {workers or 'auto'} workers...")
    
    with multiprocessing.Pool(processes=workers) as pool:
        for success, msg in pool.imap_unordered(convert_single_tga, tasks):
            if success:
                print(f"✔ Processed: {msg}")
            else:
                print(f"✘ Error in {msg}")

if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Convert Quake2 TGA images to PNG.")
    parser.add_argument("input_dir", help="Input directory")
    parser.add_argument("output_dir", help="Output directory")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Number of parallel jobs")

    args = parser.parse_args()
    batch_convert(args.input_dir, args.output_dir, args.jobs)
