from PIL import Image
import struct

filename = "pop.lmp"

with open(filename, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes")

try:
    # Most Quake .lmp files have an 8-byte header:
    # [4 bytes Width] [4 bytes Height]
    width, height = struct.unpack("<II", data[:8])
    pixel_data = data[8:]

    print(f"Detected dimensions: {width}x{height}")

    if len(pixel_data) == width * height:
        # 'L' is for grayscale (8 bits per pixel)
        img = Image.frombytes('L', (width, height), pixel_data)

        # Optional: Scale it up to look better (it is very small)
        img = img.resize((width * 10, height * 10), resample=Image.NEAREST)

        img.show()
        img.save("pop_visualizado.png")
        print("Image saved as pop_visualizado.png")
    else:
        print("Error: Pixel data does not match header dimensions.")
        # Alternative attempt if it has no header (assuming 16x16)
        if len(data) == 256:
            img = Image.frombytes('L', (16, 16), data)
            img.show()

except Exception as e:
    print(f"Could not process as image: {e}")
