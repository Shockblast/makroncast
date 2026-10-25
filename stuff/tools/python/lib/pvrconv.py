import os
import subprocess
import shutil
import multiprocessing
from lib import report


TOOL = "pvrtex"


def check_tool(tool_path: str) -> bool:
    if shutil.which(tool_path):
        return True
    if os.path.exists(tool_path) and os.access(tool_path, os.X_OK):
        return True
    return False


def get_png_dimensions(path: str):
    try:
        with open(path, "rb") as f:
            f.seek(16)
            return (int.from_bytes(f.read(4), "big"), int.from_bytes(f.read(4), "big"))
    except Exception:
        return None


def is_power_of_two(n: int) -> bool:
    return n > 0 and (n & (n - 1)) == 0


def square_vq_side(w: int, h: int):
    """Stretch-to-square VQ candidacy for a POT pair.

    A 2:1 or 4:1 POT texture (256x128, 256x64, ...) stretched to the square
    and VQ-compressed renders with identical mapping (world UVs bake against
    image dims, MD2 glcmds are pre-normalized 0..1, content fills the tile
    so REPEAT stays seamless) at a fraction of the raw-stride VRAM. 4:1
    adds a stronger upscale softening (tested on r_explode frames). Returns
    the square side when the VQ blob (full 256-entry codebook, required by
    both DC renderers, + (side/2)^2 indices) is smaller than raw stride
    (w*h*2); otherwise None (extreme ratios and tiny textures stay raw).
    """
    if w <= 0 or h <= 0 or w == h:
        return None
    lo, hi = (w, h) if w < h else (h, w)
    if hi != lo * 2 and hi != lo * 4:
        return None
    vq_bytes = 2048 + (hi // 2) * (hi // 2)
    if vq_bytes < w * h * 2:
        return hi
    return None


def path_in_prefix_list(rel: str, prefixes) -> bool:
    """True when the posix-normalized relative path contains any prefix
    (used for the TEX_VQ_SQUARE_EXCEPT keep-raw list). Substring match on
    '/'-boundaries so entries like 'models/weapons/v_' hit regardless of
    the staging-dir prefix baked into rel ('build/assets/...')."""
    if not prefixes:
        return False
    rel_posix = rel.replace("\\", "/")
    for p in prefixes:
        p = p.replace("\\", "/")
        if not p:
            continue
        idx = rel_posix.find(p)
        while idx != -1:
            if idx == 0 or rel_posix[idx - 1] == "/":
                return True
            idx = rel_posix.find(p, idx + 1)
    return False


# Trailing orig-dims chunk (cook-written when file dims != original dims):
# lets the engine bake world UVs against original dims while uploading the
# square/POT blob (see LoadPVR). 12 bytes/file, 0 VRAM (subtracted before
# upload). Absent in older files -> header dims (previous behavior).
MKOO_MAGIC = b"MKOO"
MKOO_LEN = 12


def append_orig_chunk(pvr_path: str, orig_w: int, orig_h: int) -> bool:
    """Append (or refresh) the trailing MKOO orig-dims chunk on a .pvr file.

    Idempotent: no-op when the same chunk is already present. Also refreshes
    the PVRT len field so it stays truthful. Returns True if bytes changed.
    """
    import struct

    chunk = MKOO_MAGIC + struct.pack("<IHH", MKOO_LEN, orig_w, orig_h)
    with open(pvr_path, "r+b") as f:
        f.seek(0, 2)
        size = f.tell()
        if size >= MKOO_LEN + 16:
            # Refresh in place when a (different) chunk is already present;
            # the PVRT len already accounts for it.
            f.seek(size - MKOO_LEN)
            tail = f.read(MKOO_LEN)
            if tail[0:4] == MKOO_MAGIC:
                if tail == chunk:
                    return False
                f.seek(size - MKOO_LEN)
                f.write(chunk)
                return True
        # Append path: refresh the PVRT len so it stays truthful.
        f.seek(0)
        hdr = f.read(16)
        if len(hdr) == 16 and hdr[0:4] == b"PVRT":
            (flen,) = struct.unpack("<I", hdr[4:8])
            f.seek(4)
            f.write(struct.pack("<I", flen + MKOO_LEN))
        f.seek(0, 2)
        f.write(chunk)
        return True


def pvr_dims(pvr_path: str):
    """Read the (width, height) of a .pvr file's PVRT header.

    Skips an optional leading GBIX chunk, mirroring the runtime
    LoadPVR parser. Returns None when the header is unreadable.
    """
    import struct

    try:
        with open(pvr_path, "rb") as f:
            head = f.read(16)
            if len(head) >= 16 and head[0:4] == b"GBIX":
                (glen,) = struct.unpack("<I", head[4:8])
                f.seek(glen + 8)
                head = f.read(16)
            if len(head) < 16 or head[0:4] != b"PVRT":
                return None
            (_, _, w, h) = struct.unpack("<IIHH", head[4:16])
            return (w, h)
    except Exception:
        return None


# .pvr pixel-format byte (matches pvrtex -f output: rgb565->1, ...).
_PVR_FMT_BYTE = {"rgb565": 1, "argb1555": 0, "argb4444": 2}


def write_stride_pvr(src_png: str, dst_pvr: str, tex_fmt: str = "rgb565",
                     orig_dims=None):
    """Write a raw stride (linear) .pvr at EXACT PNG dims.

    pvrtex -s refuses widths outside {8, 16, mult32}, so non-conforming
    textures (e.g. 260-wide skins, 48-wide panels) are written here
    instead: PVRT magic, code 9 (rect stride), fmt byte, w/h, LE texels.
    Matches what the runtime LoadPVR expects for FMT_RAW
    (payload == w*h*2). No mipmaps, no dithering (dither kw ignored).
    When orig_dims (ow, oh) differs from the written dims, appends the
    MKOO orig-dims chunk so the engine can bake UVs against originals.
    Returns (w, h, file_bytes).
    """
    import struct
    from PIL import Image

    fmt = _PVR_FMT_BYTE.get(tex_fmt, 1)
    img = Image.open(src_png).convert("RGBA")
    w, h = img.size
    px = list(img.getdata())
    if fmt == 1:
        vals = [((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3)
                for p in px]
    elif fmt == 0:
        vals = [(((1 if p[3] >= 128 else 0) << 15) | ((p[0] >> 3) << 10) |
                 ((p[1] >> 3) << 5) | (p[2] >> 3)) for p in px]
    else:
        vals = [((p[3] >> 4) << 12) | ((p[0] >> 4) << 8) |
                ((p[1] >> 4) << 4) | (p[2] >> 4) for p in px]
    body = struct.pack("<%dH" % len(vals), *vals)
    header = b"PVRT" + struct.pack("<IIHH", 16 + len(body),
                                   (9 << 8) | fmt, w, h)
    with open(dst_pvr, "wb") as f:
        f.write(header)
        f.write(body)
    nbytes = len(header) + len(body)
    if orig_dims and tuple(orig_dims) != (w, h):
        if append_orig_chunk(dst_pvr, orig_dims[0], orig_dims[1]):
            nbytes += MKOO_LEN
    return w, h, nbytes


def convert_single(file_info):
    filename, root, output_fmt, kw = file_info
    full_path = os.path.join(root, filename)
    base_name = os.path.splitext(filename)[0]
    rel = os.path.relpath(os.path.join(root, filename))

    dims = get_png_dimensions(full_path)
    if not dims:
        return {"ok": False, "rel": rel, "src_ext": "PNG", "error": "unreadable PNG"}

    w, h = dims
    # True source dims: MKOO chunk iff the cook changes them below.
    orig_w, orig_h = w, h
    pot = is_power_of_two(w) and is_power_of_two(h)
    pvr_tool = kw.get("tool", TOOL)
    src_size = os.path.getsize(full_path)

    # Hybrid-B applies to world/model textures only (textures/, models/,
    # players/, env/): exact dims keep LM/skin UV divisors exact. UI
    # (pics/, sprites/) draws single full-quad images -- keep the legacy
    # cook there.
    parts = root.replace("\\", "/").split("/")
    hybrid = any(p in ("textures", "models", "players", "env") for p in parts)

    if output_fmt == "pvr":
        ext = ".pvr"
        tex_fmt = kw.get("fmt", "rgb565")
        # Per-file flare override: sprites/f_* always cook to the flare
        # format (argb4444), even if the group was launched with the
        # directory default.
        from model.formats import is_flare_sprite, is_blob_shadow
        flare_fmt = kw.get("flare_fmt")
        if flare_fmt and is_flare_sprite(full_path):
            tex_fmt = flare_fmt
        # Blob shadow skin: smooth radial alpha needs 4444 even though it
        # lives under models/ (opaque default). Same per-file pattern as flares.
        blob_fmt = kw.get("blob_fmt")
        if blob_fmt and is_blob_shadow(full_path):
            tex_fmt = blob_fmt
        vq = kw.get("vq", True)
        cb = kw.get("cb", "256")

        # Hybrid-B: VQ needs square-POT at exact dims. Anything else
        # with vq -> RAW stride linear (no -c/-m; the runtime LoadPVR
        # handles raw blobs and twiddles POT textures at upload so REPEAT
        # tiling works, no map rebake). KOS asserts POT width AND height
        # at submit (pvr_prim.c), so cooked dims are forced POT x POT:
        # skins AND world rescale to the nearest POT box (mapping
        # preserved for 0..1 UVs; world tiling stays seamless with a
        # slight stretch, same as the GL build). Written by
        # write_stride_pvr (pvrtex would pad/alter dims by itself).
        if hybrid and vq and not (pot and w == h):
            from PIL import Image
            import math
            img = Image.open(full_path).convert("RGBA")
            is_skin = any(p in ("models", "players", "env")
                          for p in root.replace("\\", "/").split("/"))
            # Honor the documented per-category cap (TEX_MAX_SIZE_*):
            # without it 512-wide sources ship raw at full res and eat
            # 256KB VRAM each (the sky, uploaded last, starves).
            max_size = kw.get("max_size")
            if max_size and (w > max_size or h > max_size):
                scale = max_size / max(w, h)
                w, h = max(1, int(w * scale)), max(1, int(h * scale))
                img = img.resize((w, h), Image.LANCZOS)
            if is_skin:
                tw = max(8, 1 << round(math.log2(max(w, 1))))
                th = max(8, 1 << round(math.log2(max(h, 1))))
                if (w, h) != (tw, th):
                    img = img.resize((tw, th), Image.LANCZOS)
                    w, h = tw, th
            else:
                # World (texel-unit LM/warp UVs tile with REPEAT): rescale to
                # the POT box (stretch, like the GL build). Content must FILL
                # the tile; edge-padding streaks on every repeat (water/glass
                # UV bug). Slight stretch matches GL parity.
                w2 = w if (w and not (w & (w - 1))) else 1 << (w - 1).bit_length()
                h2 = h if (h and not (h & (h - 1))) else 1 << (h - 1).bit_length()
                if (w, h) != (w2, h2):
                    img = img.resize((w2, h2), Image.LANCZOS)
                    w, h = w2, h2
            # Stretch-to-square VQ (opt-in via square kw, default
            # on): 256x128 -> 256x256 VQ (64KB -> 18KB VRAM, identical
            # mapping). 4:1 pairs (256x64 -> 256x256, 44% saved) add
            # stronger upscale softening. Gated on pvrtex availability --
            # without it we keep raw stride at POT-box dims instead of
            # shipping an upscaled-stride hog. square_except keeps listed
            # prefixes raw (e.g. viewmodel skins).
            squared = False
            if kw.get("square", True) and check_tool(pvr_tool):
                side = square_vq_side(w, h)
                if side and not path_in_prefix_list(rel, kw.get("square_except")):
                    img = img.resize((side, side), Image.LANCZOS)
                    w = h = side
                    squared = True
            tmp_pad = os.path.join(root, base_name + ".sqpad.png")
            img.save(tmp_pad)
            dst_path = os.path.join(root, base_name + ext)
            dst_size = 0
            vq_done = False
            # Square-POT box: VQ instead of RAW stride. Same dims
            # and UVs (no new distortion), ~7x less VRAM (128KB -> 18KB
            # at 256). Covers skins rescaled to a square box AND 2:1
            # pairs stretched to square below (world included: content
            # fills the tile, REPEAT stays seamless). Falls back to
            # stride when pvrtex is unavailable.
            if w == h and (is_skin or squared) and check_tool(pvr_tool):
                vq_cmd = [pvr_tool, "-i", base_name + ".sqpad.png",
                          "-o", base_name + ext, "-f", tex_fmt]
                if cb == "small":
                    vq_cmd.extend(["-c", "small"])
                elif cb:
                    vq_cmd.extend(["-c", str(cb)])
                else:
                    vq_cmd.append("-c")
                if kw.get("mip", False):
                    vq_cmd.append("-m")
                if kw.get("dither", 0.0):
                    vq_cmd.extend(["-d", str(kw["dither"])])
                try:
                    vq_res = subprocess.run(vq_cmd, cwd=root,
                                            capture_output=True, text=True)
                    if vq_res.returncode == 0 and os.path.exists(dst_path):
                        if (orig_w, orig_h) != (w, h):
                            append_orig_chunk(dst_path, orig_w, orig_h)
                        dst_size = os.path.getsize(dst_path)
                        vq_done = True
                except Exception:
                    vq_done = False
            if not vq_done:
                _, _, dst_size = write_stride_pvr(tmp_pad, dst_path, tex_fmt,
                                                  (orig_w, orig_h))
            os.remove(tmp_pad)
            return {"ok": True, "rel": rel, "src_size": src_size,
                    "dst_size": dst_size, "src_ext": "PNG",
                    "dst_ext": "PVR"}

        cmd = [pvr_tool, "-i", filename, "-o", base_name + ext, "-f", tex_fmt]
        if vq:
            if cb == "small" and not pot:
                cmd.append("-c")  # fallback to full codebook for NPOT
            elif cb == "small":
                cmd.extend(["-c", "small"])
            elif cb:
                cmd.extend(["-c", str(cb)])
            else:
                cmd.append("-c")
        if kw.get("mip", True):
            cmd.append("-m")
        if kw.get("dither", 0.0):
            cmd.extend(["-d", str(kw["dither"])])
        if vq and w != h:
            if not pot and kw.get("pad_pot", False):
                cmd.extend(["-r", "UP"])
            pw = 1 << (w - 1).bit_length()
            ph = 1 << (h - 1).bit_length()
            if pw != ph:
                cmd.extend(["-R", "X2"])
        elif not pot and kw.get("pad_pot", False):
            cmd.extend(["-r", "UP"])
        if kw.get("verbose", False):
            cmd.append("-v")

    elif output_fmt == "dds":
        ext = ".dds"
        pc_fmt = kw.get("pc_fmt", "dxt1")
        cmd = [pvr_tool, "-i", filename, "-o", base_name + ext, "-f", pc_fmt.upper()]
        if kw.get("mip", True):
            cmd.append("-m")
        if kw.get("dither", 0.0):
            cmd.extend(["-d", str(kw["dither"])])

    elif output_fmt == "dt":
        ext = ".dt"
        fmt_dt = kw.get("fmt", "AUTO")
        cmd = [pvr_tool, "-i", filename, "-o", base_name + ext, "-f", fmt_dt]
        if not pot:
            cmd.append("-s")
        if kw.get("mip", False):
            cmd.append("-m")
        if kw.get("dither", 0.0):
            cmd.extend(["-d", str(kw["dither"])])

    else:
        return {"ok": False, "rel": rel, "src_ext": "PNG", "error": f"unknown format {output_fmt}"}

    try:
        result = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        if result.returncode == 0:
            dst_path = os.path.join(root, base_name + ext)
            dst_size = os.path.getsize(dst_path) if os.path.exists(dst_path) else 0
            if output_fmt == "pvr" and os.path.exists(dst_path):
                # pvrtex decides the final dims itself here (-r UP / -R X2
                # for the legacy UI cook), so compare against the written
                # file instead of the tracked w/h: whenever they differ
                # from the true source dims, record them in the trailing
                # MKOO chunk so LoadPVR draws at original proportions.
                fdims = pvr_dims(dst_path)
                if fdims and tuple(fdims) != (orig_w, orig_h):
                    if append_orig_chunk(dst_path, orig_w, orig_h):
                        dst_size = os.path.getsize(dst_path)
            return {"ok": True, "rel": rel, "src_size": src_size, "dst_size": dst_size,
                    "src_ext": "PNG", "dst_ext": ext.lstrip(".").upper()}
        else:
            return {"ok": False, "rel": rel, "src_ext": "PNG",
                    "error": (result.stderr or "").strip() or "pvrtex failed"}
    except Exception as e:
        return {"ok": False, "rel": rel, "src_ext": "PNG", "error": str(e)}


def batch_convert(start_dir: str, output_fmt: str, force: bool = False, **kwargs):
    tool_path = kwargs.get("tool", TOOL)
    if not check_tool(tool_path):
        print(f"  [WARN] '{tool_path}' not found on host (may fail in container)")

    tasks = []
    ext = "." + output_fmt
    for root, _, files in os.walk(start_dir):
        for f in files:
            if not f.lower().endswith(".png"):
                continue
            src = os.path.join(root, f)
            dst = os.path.join(root, os.path.splitext(f)[0] + ext)
            if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
                continue
            tasks.append((f, root, output_fmt, kwargs))

    if not tasks:
        return {"ok": 0, "fail": 0, "total_src": 0, "total_dst": 0}

    workers = kwargs.get("workers", multiprocessing.cpu_count())
    print(f"  [PVR] Converting {len(tasks)} PNG → {output_fmt.upper()} ({workers} workers)")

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

    dst_label = output_fmt.upper()
    print(f"    {report.conv_summary('PNG', dst_label, total_src, total_dst, ok)}")
    return {"ok": ok, "fail": fail, "total_src": total_src, "total_dst": total_dst}


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="PNG → PVR/DT/DDS converter")
    parser.add_argument("directory", nargs="?", default=".")
    parser.add_argument("--fmt", default="pvr", choices=["pvr", "dt", "dds"])
    parser.add_argument("--tex-fmt", default="rgb565")
    parser.add_argument("--no-vq", action="store_true")
    parser.add_argument("--cb", default="256")
    parser.add_argument("--pad-pot", action="store_true")
    parser.add_argument("--no-mip", action="store_true")
    parser.add_argument("--dither", type=float, default=0.0)
    parser.add_argument("--pc-fmt", default="dxt1")
    parser.add_argument("--verbose", "-v", action="store_true")
    parser.add_argument("--jobs", "-j", type=int, default=None)
    args = parser.parse_args()

    batch_convert(
        os.path.abspath(args.directory),
        args.fmt,
        tool=TOOL,
        fmt=args.tex_fmt,
        vq=not args.no_vq,
        cb=args.cb,
        pad_pot=args.pad_pot,
        mip=not args.no_mip,
        dither=args.dither,
        pc_fmt=args.pc_fmt,
        verbose=args.verbose,
        workers=args.jobs or multiprocessing.cpu_count(),
    )
