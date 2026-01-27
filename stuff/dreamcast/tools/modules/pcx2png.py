import os
from PIL import Image


# Standard Quake Magenta (R=255, G=0, B=255)
# Used if the image does not have an indexed palette
COLOR_KEY_RGB = (255, 0, 255)

def convert_pcx_to_png(src, dst):
    # Open the image
    with Image.open(src) as img:
        # Some Quake 2 PCX files have palettes that Pillow doesn't read well initially
        # Force load and check mode
        img.load()

        # --- CASE A: INDEXED IMAGE (Most common in Quake 2) ---
        if img.mode == "P":
            # Extract pixel data (indices 0-255)
            pixels = list(img.getdata())

            # Create Alpha channel:
            # If index is 255 (Quake magenta), alpha = 0 (transparent)
            # Otherwise, alpha = 255 (opaque)
            alpha_channel = [0 if p == 255 else 255 for p in pixels]

            # Convert base image to RGBA
            rgba_img = img.convert("RGBA")

            # Create a mask image for alpha
            mask = Image.new("L", img.size)
            mask.putdata(alpha_channel)

            # Apply the mask
            rgba_img.putalpha(mask)
            out = rgba_img

        # --- CASE B: RGB/RGBA IMAGE (If already processed) ---
        else:
            img = img.convert("RGBA")
            data = img.getdata()
            new_data = []

            for item in data:
                # If color is pure magenta, make it transparent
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

def convert_single_pcx(args):
    src, dst = args
    try:
        convert_pcx_to_png(src, dst)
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
            if f.lower().endswith(".pcx"):
                src_path = os.path.join(root, f)
                rel_path = os.path.relpath(src_path, input_folder)
                dst_path = os.path.join(output_folder, os.path.splitext(rel_path)[0] + ".png")
                tasks.append((src_path, dst_path))

    if not tasks:
        return

    print(f"Converting {len(tasks)} PCX files using {workers or 'auto'} workers...")
    
    with multiprocessing.Pool(processes=workers) as pool:
        for success, msg in pool.imap_unordered(convert_single_pcx, tasks):
            if success:
                print(f"✔ Processed: {msg}")
            else:
                print(f"✘ Error in {msg}")

if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Convert Quake2 PCX images to PNG.")
    parser.add_argument("input_dir", help="Input directory")
    parser.add_argument("output_dir", help="Output directory")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Number of parallel jobs")
    
    args = parser.parse_args()
    batch_convert(args.input_dir, args.output_dir, args.jobs)
