import os
import struct
import csv
from colorama import Fore, Style, init

init(autoreset=True)

# ----------------------------
# General utilities
# ----------------------------

def is_power_of_two(n):
    return n > 0 and (n & (n - 1)) == 0


def human_bytes(n):
    for unit in ("B", "KiB", "MiB"):
        if n < 1024:
            return f"{n:.1f} {unit}"
        n /= 1024
    return f"{n:.1f} GiB"


# ----------------------------
# WAL parsing
# ----------------------------

WAL_HEADER_SIZE = 56  # name[32] + width + height + offsets[4]

def read_wal_header(path):
    try:
        with open(path, "rb") as f:
            header = f.read(WAL_HEADER_SIZE)
            if len(header) != WAL_HEADER_SIZE:
                return None

            name, width, height = struct.unpack("<32s2i", header[:40])
            offsets = struct.unpack("<4i", header[40:56])

            name = name.split(b"\x00", 1)[0].decode("ascii", errors="ignore")

            if width <= 0 or height <= 0:
                return None
            if width > 4096 or height > 4096:
                return None

            return {
                "type": "WAL",
                "name": name,
                "width": width,
                "height": height,
                "has_mipmaps": True,
            }

    except Exception:
        return None


# ----------------------------
# PNG parsing (without PIL)
# ----------------------------

def read_png_header(path):
    try:
        with open(path, "rb") as f:
            sig = f.read(8)
            if sig != b"\x89PNG\r\n\x1a\n":
                return None

            ihdr = f.read(16)
            if ihdr[4:8] != b"IHDR":
                return None

            width, height = struct.unpack(">II", ihdr[8:16])

            if width <= 0 or height <= 0:
                return None
            if width > 8192 or height > 8192:
                return None

            return {
                "type": "PNG",
                "name": os.path.basename(path),
                "width": width,
                "height": height,
                "has_mipmaps": False,
            }

    except Exception:
        return None


# ----------------------------
# Sizes
# ----------------------------

def wal_base_level_size(w, h):
    return w * h  # 8bpp indexed


def estimate_vq_size(w, h, mipmaps=False):
    base = (w * h) // 4  # 2bpp efectivo
    if mipmaps:
        base = int(base * 1.33)
    return base


# ----------------------------
# Main scan
# ----------------------------

def scan_textures(base_dir="textures", export_csv=True):
    totals = {
        "wal_bytes": 0,
        "wal_nomip": 0,
        "vq_nomip": 0,
        "vq_mip": 0,
    }

    rows = []

    for root, _, files in os.walk(base_dir):
        for fname in files:
            path = os.path.join(root, fname)
            rel = os.path.relpath(path, base_dir)
            ext = fname.lower()

            info = None
            if ext.endswith(".wal"):
                info = read_wal_header(path)
            elif ext.endswith(".png"):
                info = read_png_header(path)
            else:
                continue

            if not info:
                continue

            w = info["width"]
            h = info["height"]
            pot = is_power_of_two(w) and is_power_of_two(h)

            color = Fore.GREEN if pot else Fore.RED

            file_size = os.path.getsize(path)
            wal_nomip = wal_base_level_size(w, h)
            vq_nomip = estimate_vq_size(w, h, mipmaps=False)
            vq_mip = estimate_vq_size(w, h, mipmaps=info["has_mipmaps"])

            if info["type"] == "WAL":
                totals["wal_bytes"] += file_size
                totals["wal_nomip"] += wal_nomip

            totals["vq_nomip"] += vq_nomip
            totals["vq_mip"] += vq_mip

            print(
                f"{color}{info['type']} | {rel} "
                f"{w}x{h} "
                f"{'POT' if pot else 'NPOT'} | "
                f"file: {human_bytes(file_size)} | "
                f"VQ: {human_bytes(vq_nomip)}"
            )

            rows.append({
                "type": info["type"],
                "path": rel,
                "width": w,
                "height": h,
                "pot": pot,
                "file_bytes": file_size,
                "vq_no_mip_bytes": vq_nomip,
                "vq_with_mip_bytes": vq_mip,
            })

    print("\n" + Style.BRIGHT + "-" * 60)
    print(f"VQ no mip (total): {human_bytes(totals['vq_nomip'])}")
    print(f"VQ with mip (total): {human_bytes(totals['vq_mip'])}")
    print("-" * 60)

    if export_csv and rows:
        with open("texture_info.csv", "w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=rows[0].keys())
            writer.writeheader()
            writer.writerows(rows)

        print(f"{Style.BRIGHT}CSV exported: texture_info.csv")


# ----------------------------
# Main entry point
# ----------------------------

if __name__ == "__main__":
    scan_textures("textures")
