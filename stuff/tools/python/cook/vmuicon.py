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

The frames are restyled to the classic Quake II cover look (green
emblem on a black background with sparse dark-green pixels) while
baking; the source cursor PNGs used by the in-game menu stay untouched.

Also bakes the VMU LCD screen bitmaps (loose pics/<name>.lcd files: 8-byte
header "VLCD" + u16 LE width + u16 LE height, then 1bpp rows, row-major
MSB-left top-left, no color/gradient):
  - stuff/q2stuff/vmu_icons/*.png: static 48x32 icons and wider scrolling
    strips (with a blank gap before the repeat; q2logo is the default idle
    animation);
  - every staging pics/m_cursor0..14.png frame: the gameplay/demo animation,
    packed side by side into one 48*N x 32 atlas (pics/vmu_cursor.lcd).
The engine loads them on demand and never embeds them in the executable.
"""

from pathlib import Path
import struct

import config
from model.formats import (
    VMU_ICON_PICS,
    VMU_ICON_SRC_PICS,
    VMU_ICON_EXT,
    VMU_ICON_SIZE,
    VMU_LCD_MAGIC,
    VMU_LCD_W,
    VMU_LCD_H,
    VMU_LCD_EXT,
    VMU_LCD_ICONS,
    VMU_LCD_SCROLL_ICONS,
    VMU_LCD_SCROLL_GAP,
    VMU_LCD_CURSOR_SRC_PREFIX,
    VMU_LCD_CURSOR_FRAMES,
    VMU_LCD_CURSOR_OUT,
)

VMU_ICON_PALETTE_BYTES = 32
VMU_ICON_BITMAP_BYTES = 512
VMU_ICON_FILE_BYTES = VMU_ICON_PALETTE_BYTES + VMU_ICON_BITMAP_BYTES
VMU_ICON_MAX_COLORS = 15  # index 15 = transparent

# Classic Quake II box-art restyle for the VMU save icon: green emblem
# on a black cover with sparse dark-green pixels. Colors are 4-bit RGB
# nibbles because the VMU icon palette is ARGB4444.
COVER_BG = (0, 0, 0)
COVER_SPECKLE = (1, 3, 1)
COVER_GREEN_RAMP = (
    (1, 3, 1),
    (1, 4, 1),
    (2, 5, 2),
    (2, 6, 2),
    (3, 7, 3),
    (4, 8, 3),
    (4, 9, 4),
    (5, 10, 4),
    (6, 11, 5),
    (7, 12, 5),
    (8, 13, 6),
    (9, 14, 7),
    (10, 15, 8),
)
COVER_SPECKLE_MOD = 1000
COVER_SPECKLE_CUTOFF = 100  # ~10% of background pixels
COVER_LUMA_MAX = 75.0       # m_cursor frames peak around luma 75
COVER_GAMMA = 0.85


def _load_frame_pixels(path: Path):
    from PIL import Image

    img = Image.open(str(path)).convert("RGBA")
    w, h = img.size
    px = img.load()
    return w, h, px


def _cover_hash(x: int, y: int) -> int:
    # Deterministic per-pixel hash shared by all frames (no background
    # flicker between animation frames).
    h = (x * 374761393 + y * 668265263 + 0x5123 * 2246822519) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 1274126177) & 0xFFFFFFFF
    h ^= h >> 16
    return h


def _style_cover_frame(w: int, h: int, px):
    from PIL import Image

    img = Image.new("RGBA", (VMU_ICON_SIZE, VMU_ICON_SIZE),
                    (COVER_BG[0] << 4, COVER_BG[1] << 4, COVER_BG[2] << 4, 255))
    out = img.load()

    def put(x: int, y: int, nib):
        # n << 4 (not n * 17) so _quantize_rgb((v + 8) >> 4) yields
        # exactly nibble n.
        out[x, y] = (nib[0] << 4, nib[1] << 4, nib[2] << 4, 255)

    for y in range(VMU_ICON_SIZE):
        for x in range(VMU_ICON_SIZE):
            if _cover_hash(x, y) % COVER_SPECKLE_MOD < COVER_SPECKLE_CUTOFF:
                put(x, y, COVER_SPECKLE)

    ox = (VMU_ICON_SIZE - w) // 2
    oy = (VMU_ICON_SIZE - h) // 2
    ramp_max = len(COVER_GREEN_RAMP) - 1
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
            luma = (0.299 * r + 0.587 * g + 0.114 * b) * (a / 255.0)
            t = max(0.0, min(1.0, luma / COVER_LUMA_MAX)) ** COVER_GAMMA
            put(tx, ty, COVER_GREEN_RAMP[int(round(t * ramp_max))])

    return VMU_ICON_SIZE, VMU_ICON_SIZE, out


def _quantize_rgb(r: int, g: int, b: int):
    return (
        min(15, (r + 8) >> 4),
        min(15, (g + 8) >> 4),
        min(15, (b + 8) >> 4),
    )


def _lcd_mask(src: Path):
    from PIL import Image

    img = Image.open(str(src)).convert("RGBA")
    alpha = img.getchannel("A")
    if alpha.getextrema()[0] == 255:
        # Opaque art: dark pixels on a light background are the shape.
        mask = img.convert("L").point(lambda v: 255 - v)
    else:
        mask = alpha
    bbox = mask.getbbox()
    return mask.crop(bbox) if bbox else mask


def _pack_vmu_lcd(mask):
    w, h = mask.size
    row_bytes = (w + 7) // 8
    px = mask.load()
    bitmap = bytearray(row_bytes * h)
    for y in range(h):
        for x in range(w):
            if px[x, y] >= 128:
                bitmap[y * row_bytes + (x >> 3)] |= 0x80 >> (x & 7)
    header = VMU_LCD_MAGIC + struct.pack("<HH", w, h)
    return header + bytes(bitmap)


def _cook_vmu_lcd_icons(staging_dir: str, force: bool = False) -> int:
    from PIL import Image

    src_dir = Path(config.cfg.STUFF_ASSETS_DIR) / "vmu_icons"
    pics = Path(staging_dir) / "pics"
    script_mtime = Path(__file__).stat().st_mtime
    written = 0
    margin = 1

    def out_path(src_name, out_name):
        src = src_dir / f"{src_name}.png"
        out = pics / f"{out_name}{VMU_LCD_EXT}"
        if not src.is_file():
            print(f"  [VMU] skip {out_name}: source PNG not found ({src})")
            return None, None, out
        src_mtime_max = max(script_mtime, src.stat().st_mtime)
        if (not force and out.is_file()
                and out.stat().st_mtime >= src_mtime_max):
            return None, None, out
        return src, _lcd_mask(src), out

    def write(out, data):
        nonlocal written
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        print(f"  [VMU] bakes pics/{out.name} ({len(data)} B)")
        written += 1

    # Static 48x32 icons: fit inside the screen and center.
    for src_name, out_name in VMU_LCD_ICONS:
        src, mask, out = out_path(src_name, out_name)
        if mask is None:
            continue
        aw, ah = mask.size
        scale = min((VMU_LCD_W - 2 * margin) / aw,
                    (VMU_LCD_H - 2 * margin) / ah)
        w = min(VMU_LCD_W - 2 * margin, max(1, int(round(aw * scale))))
        h = min(VMU_LCD_H - 2 * margin, max(1, int(round(ah * scale))))
        scaled = mask.resize((w, h), Image.LANCZOS)
        canvas = Image.new("L", (VMU_LCD_W, VMU_LCD_H), 0)
        canvas.paste(scaled, ((VMU_LCD_W - w) // 2, (VMU_LCD_H - h) // 2))
        write(out, _pack_vmu_lcd(canvas))

    # Wide scrolling strips: fit height, append blank columns so the UV
    # wrap leaves a gap between the wordmark end and its next repeat.
    for src_name, out_name in VMU_LCD_SCROLL_ICONS:
        src, mask, out = out_path(src_name, out_name)
        if mask is None:
            continue
        aw, ah = mask.size
        scale = (VMU_LCD_H - 2 * margin) / ah
        w = max(1, int(round(aw * scale)))
        h = min(VMU_LCD_H - 2 * margin, max(1, int(round(ah * scale))))
        scaled = mask.resize((w, h), Image.LANCZOS)
        canvas = Image.new("L", (w + VMU_LCD_SCROLL_GAP, VMU_LCD_H), 0)
        canvas.paste(scaled, (0, (VMU_LCD_H - h) // 2))
        write(out, _pack_vmu_lcd(canvas))

    # Gameplay/demo animation atlas: all m_cursor frames side by side
    # (48x32 each) in one .lcd. The 22x29 art is kept at native pixel size
    # and centered in each 48x32 cell so the motion stays stable.
    cursor_out = pics / f"{VMU_LCD_CURSOR_OUT}{VMU_LCD_EXT}"
    cursor_srcs = []
    missing = None
    for i in range(VMU_LCD_CURSOR_FRAMES):
        stem = f"{VMU_LCD_CURSOR_SRC_PREFIX}{i}"
        src_png = pics / f"{stem}.png"
        src_pcx = pics / f"{stem}.pcx"
        src = src_png if src_png.is_file() else src_pcx
        if not src.is_file():
            missing = src
            break
        cursor_srcs.append(src)
    if missing is not None:
        print(f"  [VMU] skip {VMU_LCD_CURSOR_OUT}: source missing ({missing})")
    else:
        src_mtime_max = max(
            [script_mtime] + [src.stat().st_mtime for src in cursor_srcs])
        if (force or not cursor_out.is_file()
                or cursor_out.stat().st_mtime < src_mtime_max):
            atlas = Image.new(
                "L", (VMU_LCD_W * VMU_LCD_CURSOR_FRAMES, VMU_LCD_H), 0)
            for i, src in enumerate(cursor_srcs):
                img = Image.open(str(src)).convert("RGBA")
                alpha = img.getchannel("A")
                if alpha.getextrema()[0] == 255:
                    mask = img.convert("L").point(lambda v: 255 - v)
                else:
                    mask = alpha
                w, h = mask.size
                if (w > VMU_LCD_W) or (h > VMU_LCD_H):
                    scale = min(VMU_LCD_W / w, VMU_LCD_H / h)
                    w = max(1, int(round(w * scale)))
                    h = max(1, int(round(h * scale)))
                    mask = mask.resize((w, h), Image.LANCZOS)
                atlas.paste(mask, (i * VMU_LCD_W + (VMU_LCD_W - w) // 2,
                                   (VMU_LCD_H - h) // 2))
            write(cursor_out, _pack_vmu_lcd(atlas))
    return written


def _cook_vmu_icons(staging_dir: str, force: bool = False) -> int:
    pics = Path(staging_dir) / "pics"
    frames = []
    out_paths = []

    for src_name, out_name in zip(VMU_ICON_SRC_PICS, VMU_ICON_PICS):
        src_png = pics / f"{src_name}.png"
        src_pcx = pics / f"{src_name}.pcx"
        src = src_png if src_png.is_file() else src_pcx
        if not src.is_file():
            print(f"  [VMU] skip {out_name}: source PNG/PCX not found")
            return 0
        out = pics / f"{out_name}{VMU_ICON_EXT}"
        out_paths.append((src, out))
        frames.append((out_name, src))

    # Shared quantization across all frames: count 4-bit colors globally.
    # Include this script's mtime so recipe/restyle edits rebuild stale .vmi.
    src_mtime_max = max(
        [Path(__file__).stat().st_mtime]
        + [src.stat().st_mtime for src, _ in out_paths]
    )
    counts = {}
    loaded = []
    for name, src in frames:
        w, h, px = _load_frame_pixels(src)
        w, h, px = _style_cover_frame(w, h, px)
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
    written = _cook_vmu_icons(staging_dir, force=force)
    written += _cook_vmu_lcd_icons(staging_dir, force=force)
    return written
