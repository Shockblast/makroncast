"""Cook VMU save icon frames from the m_cursor pics.

The Dreamcast VMS file header requires at least one 32x32 4bpp icon
frame (and the boot ROM file manager hides saves without one). Instead
of embedding frames in the executable, the selected cursor art is baked
into small raw files shipped loose as pics/<name>.vmi and loaded with
FS_LoadFile when a save is written.

Format per .vmi (544 B):
  32 B  palette: 16 x u16 LE ARGB4444 (index 15 = transparent)
  512 B bitmap : 32 rows x 16 bytes, high nibble = even x

All frames share one palette (quantized together) so the VMS single
palette renders the animated icon correctly.
"""

from pathlib import Path

from model.formats import VMU_ICON_PICS, VMU_ICON_EXT, VMU_ICON_SIZE

VMU_ICON_PALETTE_BYTES = 32
VMU_ICON_BITMAP_BYTES = 512
VMU_ICON_FILE_BYTES = VMU_ICON_PALETTE_BYTES + VMU_ICON_BITMAP_BYTES
VMU_ICON_MAX_COLORS = 15  # index 15 = transparent


def _load_frame_pixels(path: Path):
    from PIL import Image

    img = Image.open(str(path)).convert("RGBA")
    w, h = img.size
    px = img.load()
    return w, h, px


def _quantize_rgb(r: int, g: int, b: int):
    return (
        min(15, (r + 8) >> 4),
        min(15, (g + 8) >> 4),
        min(15, (b + 8) >> 4),
    )


def _cook_vmu_icons(staging_dir: str, force: bool = False) -> int:
    pics = Path(staging_dir) / "pics"
    frames = []
    out_paths = []

    for name in VMU_ICON_PICS:
        src_png = pics / f"{name}.png"
        src_pcx = pics / f"{name}.pcx"
        src = src_png if src_png.is_file() else src_pcx
        if not src.is_file():
            print(f"  [VMU] skip {name}: source PNG/PCX not found")
            return 0
        out = pics / f"{name}{VMU_ICON_EXT}"
        out_paths.append((src, out))
        frames.append((name, src))

    # Shared quantization across all frames: count 4-bit colors globally.
    src_mtime_max = max(src.stat().st_mtime for _, src in out_paths)
    counts = {}
    loaded = []
    for name, src in frames:
        w, h, px = _load_frame_pixels(src)
        for y in range(h):
            for x in range(w):
                r, g, b, a = px[x, y]
                if a == 0:
                    continue
                key = _quantize_rgb(r, g, b)
                counts[key] = counts.get(key, 0) + 1
        loaded.append((name, w, h, px))

    ranked = sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))
    palette_cols = [k for k, _ in ranked[:VMU_ICON_MAX_COLORS]]
    while len(palette_cols) < VMU_ICON_MAX_COLORS:
        palette_cols.append((0, 0, 0))

    def nearest_index(rgb):
        for i, pal in enumerate(palette_cols):
            if pal == rgb:
                return i
        best = 0
        best_d = 1 << 30
        for i, (pr, pg, pb) in enumerate(palette_cols):
            d = (rgb[0] - pr) ** 2 + (rgb[1] - pg) ** 2 + (rgb[2] - pb) ** 2
            if d < best_d:
                best_d = d
                best = i
        return best

    palette_bytes = bytearray(VMU_ICON_PALETTE_BYTES)
    for i, (r, g, b) in enumerate(palette_cols):
        entry = 0xF000 | (r << 8) | (g << 4) | b
        palette_bytes[i * 2] = entry & 0xFF
        palette_bytes[i * 2 + 1] = (entry >> 8) & 0xFF
    # index 15 transparent: palette entry stays 0x0000

    written = 0
    for idx, (name, w, h, px) in enumerate(loaded):
        src, out = out_paths[idx]
        if (not force and out.is_file()
                and out.stat().st_mtime >= src_mtime_max):
            continue
        bitmap = bytearray([0xFF] * VMU_ICON_BITMAP_BYTES)
        ox = (VMU_ICON_SIZE - w) // 2
        oy = (VMU_ICON_SIZE - h) // 2
        for y in range(h):
            ty = oy + y
            if ty < 0 or ty >= VMU_ICON_SIZE:
                continue
            for x in range(w):
                tx = ox + x
                if tx < 0 or tx >= VMU_ICON_SIZE:
                    continue
                r, g, b, a = px[x, y]
                if a == 0:
                    continue
                ci = nearest_index(_quantize_rgb(r, g, b))
                off = ty * 16 + (tx >> 1)
                if tx & 1:
                    bitmap[off] = (bitmap[off] & 0xF0) | ci
                else:
                    bitmap[off] = (bitmap[off] & 0x0F) | (ci << 4)
        out.write_bytes(bytes(palette_bytes) + bytes(bitmap))
        print(f"  [VMU] bakes pics/{out.name} ({VMU_ICON_FILE_BYTES} B)")
        written += 1
    return written


def cook_vmu_icons(staging_dir: str, force: bool = False) -> int:
    return _cook_vmu_icons(staging_dir, force=force)
