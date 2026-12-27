import os
import sys
import shutil
import multiprocessing
from pathlib import Path

import config
from lib import wal2png, pcx2png, tga2png, report
from lib.pvrconv import batch_convert as pvr_batch_convert
from model.formats import (
    TEX_COOK_SUBDIRS, BLOB_SHADOW_SUBDIRS, is_flare_sprite, is_blob_shadow,
    VMU_ICON_EXT, VMU_LCD_EXT,
)


def _to_container_path(host_path: str) -> str:
    host_root = str(config.cfg.PROJECT_ROOT)
    if host_path.startswith(host_root):
        rel = host_path[len(host_root):].lstrip("/")
        return f"{config.cfg.PROJECT_DIR}/{rel}"
    return host_path


def _pvr_batch_convert(start_dir: str, output_fmt: str, force: bool = False, **kw):
    tool = kw.get("tool", "pvrtex")
    if output_fmt == "dds":
        _dds_convert(start_dir, kw, force=force)
    elif shutil.which(tool) or (os.path.exists(tool) and os.access(tool, os.X_OK)):
        pvr_batch_convert(start_dir, output_fmt, force=force, **kw)
    else:
        _pvr_convert_in_container(start_dir, output_fmt, kw)


def _dds_convert(start_dir: str, kw: dict, force: bool = False):
    from concurrent.futures import ThreadPoolExecutor, as_completed
    import subprocess

    cmpcli_path = config.cfg.CMPCLI_PATH
    if not os.path.exists(str(cmpcli_path)):
        return

    pc_fmt = kw.get("pc_fmt", "dxt1")
    if pc_fmt not in ("dxt1", "dxt5"):
        return

    pngs = []
    for root, _, files in os.walk(start_dir):
        for f in files:
            if not f.lower().endswith(".png"):
                continue
            full = os.path.join(root, f)
            dst = os.path.join(root, os.path.splitext(f)[0] + ".dds")
            if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(full):
                continue
            pngs.append((full, f))
    if not pngs:
        return

    workers = kw.get("workers", 4)

    _env = os.environ.copy()
    _cmpcli_dir = os.path.dirname(str(cmpcli_path))
    _pkglibs = os.path.join(_cmpcli_dir, "pkglibs")
    if os.path.isdir(_pkglibs):
        _env["LD_LIBRARY_PATH"] = f"{_pkglibs}:{_env.get('LD_LIBRARY_PATH', '')}"

    def _convert_one(fullpath: str, filename: str) -> dict:
        d = os.path.dirname(fullpath)
        base = os.path.splitext(filename)[0]
        dst = os.path.join(d, base + ".dds")
        rel = os.path.relpath(fullpath)
        try:
            src_size = os.path.getsize(fullpath)
            # Blob shadow skin: smooth radial alpha needs DXT5, no mips
            # (it lives under models/, whose default is DXT1 + mips).
            is_blob = is_blob_shadow(fullpath)
            fmt_one = "dxt5" if is_blob else pc_fmt
            mip_one = False if is_blob else kw.get("mip", True)
            if fmt_one in ("dxt1", "dxt5"):
                from PIL import Image
                _img = Image.open(fullpath).convert("RGBA")
                _px = _img.load()
                _w, _h = _img.size
                _needs_fix = False
                for _y in range(_h):
                    for _x in range(_w):
                        _r, _g, _b, _a = _px[_x, _y]
                        if _a == 0 and (_r or _g or _b):
                            _px[_x, _y] = (0, 0, 0, 0)
                            _needs_fix = True
                if _needs_fix:
                    _img.save(fullpath, compress_level=0)

            cmd = [str(cmpcli_path), "-fd", fmt_one.upper(), "-noprogress", "-silent"]
            if fmt_one == "dxt1":
                cmd += ["-AlphaThreshold", "1"]
            if mip_one:
                cmd += ["-miplevels", "20"]
            cmd += [fullpath, dst]
            subprocess.run(cmd, check=True, capture_output=True, text=True, env=_env)
            dst_size = os.path.getsize(dst) if os.path.exists(dst) else 0
            return {"ok": True, "rel": rel, "src_size": src_size, "dst_size": dst_size,
                    "src_ext": "PNG", "dst_ext": "DDS"}
        except subprocess.CalledProcessError as e:
            return {"ok": False, "rel": rel, "error": e.stderr[:100] if e.stderr else str(e)}

    ok = fail = total_src = total_dst = 0
    failed = []
    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {pool.submit(_convert_one, fp, fn): (fp, fn) for fp, fn in pngs}
        for future in as_completed(futures):
            r = future.result()
            if r["ok"]:
                ok += 1
                total_src += r["src_size"]
                total_dst += r["dst_size"]
                print(report.conv_line(r["rel"], r["src_ext"], r["src_size"], r["dst_ext"], r["dst_size"]))
            else:
                fail += 1
                failed.append(r["rel"])
                print(report.conv_error(r["rel"], "PNG", r.get("error", "")))

    if ok:
        print(f"    {report.conv_summary('PNG', 'DDS', total_src, total_dst, ok)}")
    if fail:
        print(f"    Failures: {fail}")
        for f in failed:
            print(f"      {f}")


def _pvr_convert_in_container(start_dir: str, output_fmt: str, kw: dict, files: list = None):
    from concurrent.futures import ThreadPoolExecutor, as_completed
    from lib.pvrconv import get_png_dimensions, is_power_of_two
    import subprocess

    pvr_tool = kw.get("tool", "pvrtex")
    workers = kw.get("workers", 4)

    if files:
        pngs = files
    else:
        pngs = [os.path.join(root, f) for root, _, files in os.walk(start_dir) for f in files if f.lower().endswith(".png")]
    if not pngs:
        return

    ok = fail = total_src = total_dst = 0
    failed = []
    pad_pot = kw.get("pad_pot", False)

    def _run_in_container(cmd: str) -> tuple[bool, str]:
        if not shutil.which("podman"):
            return False, "podman not found"
        try:
            result = subprocess.run(
                ["podman", "inspect", "-f", "{{.State.Running}}", config.cfg.CONTAINER_NAME],
                capture_output=True, text=True
            )
            if result.returncode != 0:
                return False, f"Container '{config.cfg.CONTAINER_NAME}' not found"
            if result.stdout.strip() != "true":
                subprocess.run(["podman", "start", config.cfg.CONTAINER_NAME], check=True)
            podman_args = ["podman", "exec", config.cfg.CONTAINER_NAME, "bash", "-c",
                           f"cd {config.cfg.PROJECT_DIR} && {config.cfg.SOURCE_ENV} && {cmd}"]
            r = subprocess.run(podman_args, capture_output=True, text=True)
            if r.returncode == 0:
                return True, ""
            full = (r.stderr + "\n" + r.stdout).strip()
            return False, full
        except Exception as e:
            return False, str(e)

    def _convert_one(fullpath: str) -> dict:
        d = os.path.dirname(fullpath)
        base = os.path.splitext(os.path.basename(fullpath))[0]
        rel = os.path.relpath(fullpath)
        ctr_d = _to_container_path(d)
        src = os.path.join(ctr_d, base + ".png")
        dst = os.path.join(ctr_d, base + "." + output_fmt)

        src_size = os.path.getsize(fullpath)
        dst_ext = output_fmt.upper()

        if output_fmt == "pvr":
            tex_fmt = kw.get("fmt", "rgb565")
            flare_fmt = kw.get("flare_fmt")
            if flare_fmt and is_flare_sprite(fullpath):
                tex_fmt = flare_fmt
            blob_fmt = kw.get("blob_fmt")
            is_blob = bool(blob_fmt and is_blob_shadow(fullpath))
            if is_blob:
                tex_fmt = blob_fmt
            cb = kw.get("cb", "256")
            vq = kw.get("vq", True)
            cmd = f"{pvr_tool} -i {src} -o {dst} -f {tex_fmt}"

            dims = get_png_dimensions(fullpath)
            w, h = dims if dims else (0, 0)
            # True source dims: MKOO chunk iff the cook changes them below.
            orig_w, orig_h = w, h
            pot = is_power_of_two(w) and is_power_of_two(h)

            # Downscale oversized sources (uniform, aspect-preserving).
            # (The Dreamcast renderer uploads level-0 only, so no -m; without
            # mipmaps pvrtex's -R X2 no longer squares, and VQ refuses
            # non-square -- squaring is done in Python below.)
            if rel.startswith(("models/", "players/", "env/")):
                max_size = config.cfg.TEX_MAX_SIZE_MODELS
            elif rel.startswith(("pics/", "sprites/")):
                max_size = config.cfg.TEX_MAX_SIZE_UI
            else:
                max_size = config.cfg.TEX_MAX_SIZE_TEXTURES
            # Hybrid-B applies to world/model textures only (textures/,
            # models/, players/, env/): VQ needs square-POT at exact dims.
            # Anything else with vq -> RAW stride linear at exact dims
            # (pvrtex -s, no -c/-m; runtime LoadPVR handles raw, UV divisors
            # stay exact, tiling intact). UI (pics/, sprites/) draws single
            # full-quad images -- keep the legacy cook there (below).
            subparts = rel.replace("\\", "/").split("/")
            hybrid = any(p in ("textures", "models", "players", "env")
                         for p in subparts)
            file_vq = vq
            file_stride = False
            squared = False
            if hybrid and ((vq and not (pot and w == h)) or is_blob):
                file_vq = False
                file_stride = True
            scaled_tmp = None
            if hybrid:
                # KOS asserts POT width AND height at submit (pvr_prim.c).
                # Skins AND world rescale to the nearest POT box: 0..1 UVs
                # keep mapping; world tiling (REPEAT, UV >1) stays seamless
                # with a slight stretch, same as the GL build. Edge-padding
                # would streak on every repeat (water/glass UV bug).
                # UI legacy below.
                import math
                from PIL import Image
                # Skins + world: rescale to the POT box (mapping preserved
                # for 0..1 UVs, seamless tiling for world). Handled below.
                is_skin = any(p in ("models", "players", "env")
                              for p in subparts)
                img = Image.open(fullpath).convert("RGBA")
                if max_size and (w > max_size or h > max_size):
                    scale = max_size / max(w, h)
                    w, h = max(1, int(w * scale)), max(1, int(h * scale))
                    img = img.resize((w, h), Image.LANCZOS)
                if file_stride:
                    if is_skin:
                        tw = max(8, 1 << round(math.log2(max(w, 1))))
                        th = max(8, 1 << round(math.log2(max(h, 1))))
                        if (w, h) != (tw, th):
                            img = img.resize((tw, th), Image.LANCZOS)
                            w, h = tw, th
                    else:
                        # World (texel-unit LM/warp UVs tile with REPEAT):
                        # rescale to the POT box (stretch, like the GL build
                        # and like skins). The content must FILL the tile so
                        # UV >1 wraps seamlessly; edge-padding leaves a pad
                        # band that streaks on every repeat (water/glass UV
                        # bug). Slight stretch matches GL parity.
                        w2 = w if (w and not (w & (w - 1))) else 1 << (w - 1).bit_length()
                        h2 = h if (h and not (h & (h - 1))) else 1 << (h - 1).bit_length()
                        if (w, h) != (w2, h2):
                            img = img.resize((w2, h2), Image.LANCZOS)
                            w, h = w2, h2
                    pot = is_power_of_two(w) and is_power_of_two(h)
                    # Stretch-to-square VQ (mirrors lib/pvrconv host
                    # path): 256x128 -> 256x256 VQ (64KB -> 18KB VRAM,
                    # identical mapping, content fills the tile so world
                    # REPEAT stays seamless). 4:1 pairs convert too (44%
                    # saved, stronger softening). square_except keeps
                    # listed prefixes raw (e.g. viewmodel skins).
                    from lib.pvrconv import square_vq_side, path_in_prefix_list
                    squared = False
                    if (kw.get("square", True) and file_stride and pot):
                        side = square_vq_side(w, h)
                        if side and not path_in_prefix_list(
                                rel, kw.get("square_except")):
                            img = img.resize((side, side), Image.LANCZOS)
                            w = h = side
                            pot = True
                            squared = True
                    # Square-POT box: VQ (~18KB) instead of RAW stride
                    # (~128KB). Same dims/UVs (no new distortion); pvrtex
                    # handles it (mirrors lib/pvrconv host path).
                    if not is_blob and w == h and (is_skin or squared):
                        file_stride = False
                        file_vq = True
                        scaled_tmp = os.path.join(d, base + ".scaled.png")
                        img.save(scaled_tmp)
                        src = os.path.join(ctr_d, base + ".scaled.png")
                        pot = True
                    else:
                        scaled_tmp = os.path.join(d, base + ".scaled.png")
                        img.save(scaled_tmp)
                        # Raw stride: written locally, exact dims (pvrtex -s
                        # refuses widths outside {8,16,mult32}).
                        from lib.pvrconv import write_stride_pvr
                        host_dst = os.path.join(d, base + "." + output_fmt)
                        try:
                            _, _, dst_size = write_stride_pvr(
                                scaled_tmp, host_dst, tex_fmt,
                                (orig_w, orig_h))
                        finally:
                            if os.path.exists(scaled_tmp):
                                os.remove(scaled_tmp)
                        return {"ok": True, "rel": rel, "src_size": src_size,
                                "dst_size": dst_size, "src_ext": "PNG",
                                "dst_ext": dst_ext}
            else:
                # Legacy UI cook, byte-identical to the pre-hybrid path:
                # uniform downscale + LANCZOS stretch to square.
                needs_save = False
                if max_size and (w > max_size or h > max_size):
                    scale = max_size / max(w, h)
                    w, h = max(1, int(w * scale)), max(1, int(h * scale))
                    needs_save = True
                if vq and w != h:
                    sq = 1 << (max(w, h) - 1).bit_length()
                    w = h = sq
                    needs_save = True
                if needs_save:
                    from PIL import Image
                    img = Image.open(fullpath).convert("RGBA")
                    img = img.resize((w, h), Image.LANCZOS)
                    scaled_tmp = os.path.join(d, base + ".scaled.png")
                    img.save(scaled_tmp)
                    src = os.path.join(ctr_d, base + ".scaled.png")
                    pot = is_power_of_two(w) and is_power_of_two(h)

            if file_vq:
                if cb == "small" and (not pot or not pot):
                    cmd += " -c"
                elif cb == "small":
                    cmd += " -c small"
                elif cb:
                    cmd += f" -c {cb}"
                else:
                    cmd += " -c"

            if file_vq and w != h:
                if not pot and pad_pot:
                    cmd += " -r UP"
                pw = 1 << (w - 1).bit_length()
                ph = 1 << (h - 1).bit_length()
                if pw != ph:
                    cmd += " -R X2"
            elif not file_stride and not pot and pad_pot:
                cmd += " -r UP"
            if file_stride:
                cmd += " -s"

            # DC .PVR: the native PVR renderer uploads only level 0 (no mipmap
            # sampling), so mip bytes are pure disc waste. Skip -m for PVR;
            # keep it for the desktop .DDS path (GL uses hardware mipmaps).
            if output_fmt == "dds" and kw.get("mip", True):
                cmd += " -m"
            if kw.get("dither", 0.0):
                cmd += f" -d {kw['dither']}"
        elif output_fmt == "dds":
            pc_fmt = kw.get("pc_fmt", "dxt1")
            cmd = f"{pvr_tool} -i {src} -o {dst} -f {pc_fmt.upper()}"
            if kw.get("mip", True):
                cmd += " -m"
        else:
            return {"ok": False, "rel": rel, "error": f"unknown format {output_fmt}"}

        success, err = _run_in_container(cmd)
        if scaled_tmp:
            if os.path.exists(scaled_tmp):
                os.remove(scaled_tmp)
        if not success and squared and output_fmt == "pvr":
            # pvrtex missing/broken in container: fall back to raw stride
            # at ORIGINAL PNG dims (never ship an upscaled-stride hog).
            from lib.pvrconv import write_stride_pvr
            host_dst = os.path.join(d, base + "." + output_fmt)
            _, _, dst_size = write_stride_pvr(fullpath, host_dst, tex_fmt,
                                              (orig_w, orig_h))
            return {"ok": True, "rel": rel, "src_size": src_size,
                    "dst_size": dst_size, "src_ext": "PNG",
                    "dst_ext": dst_ext}
        if success:
            from lib.pvrconv import append_orig_chunk
            host_dst = os.path.join(d, base + "." + output_fmt)
            if output_fmt == "pvr" and (orig_w, orig_h) != (w, h):
                append_orig_chunk(host_dst, orig_w, orig_h)
            dst_size = os.path.getsize(host_dst) if os.path.exists(host_dst) else 0
            return {"ok": True, "rel": rel, "src_size": src_size, "dst_size": dst_size,
                    "src_ext": "PNG", "dst_ext": dst_ext}
        else:
            lines = [l for l in err.split("\n") if l.strip()]
            msg = "pvrtex failed"
            for l in lines:
                if l.startswith("Error:"):
                    msg = l
                    break
            else:
                if lines:
                    msg = lines[-1]
            return {"ok": False, "rel": rel, "error": msg}

    with ThreadPoolExecutor(max_workers=workers) as pool:
        futures = {pool.submit(_convert_one, f): f for f in pngs}
        for future in as_completed(futures):
            r = future.result()
            if r["ok"]:
                ok += 1
                total_src += r["src_size"]
                total_dst += r["dst_size"]
                print(report.conv_line(r["rel"], r["src_ext"], r["src_size"], r["dst_ext"], r["dst_size"]))
            else:
                fail += 1
                failed.append(r["rel"])
                print(report.conv_error(r["rel"], "PNG", r.get("error", "")))

    if ok:
        print(f"    {report.conv_summary('PNG', output_fmt.upper(), total_src, total_dst, ok)}")
    if fail:
        print(f"    Failures: {fail}")
        for f in failed:
            print(f"      {f}")


# ── PNG conversion (wal2png, pcx2png, tga2png) ──

def _convert_wal_to_png(staging_dir: str, jobs: int, force: bool = False):
    tex_dir = os.path.join(staging_dir, "textures")
    palette = os.path.join(staging_dir, "pics", "colormap.pcx")
    if os.path.exists(tex_dir) and os.path.exists(palette):
        pal_data = wal2png.load_palette_from_colormap_pcx(palette)
        wal2png.batch_convert(tex_dir, tex_dir, pal_data, workers=jobs, force=force)


def _convert_pcx_to_png(staging_dir: str, jobs: int, force: bool = False):
    for sub in ("pics", "models", "players", "sprites"):
        d = os.path.join(staging_dir, sub)
        if os.path.exists(d):
            pcx2png.batch_convert(d, d, workers=jobs, force=force)


def _convert_tga_to_png(staging_dir: str, jobs: int, force: bool = False):
    for sub in ("env", "textures", "models", "players", "sprites"):
        d = os.path.join(staging_dir, sub)
        if os.path.exists(d):
            tga2png.batch_convert(d, d, workers=jobs, force=force)


# ── Determine format per directory ──

def _is_blob_shadow(path: str) -> bool:
    return any(sd in path.replace("\\", "/") for sd in BLOB_SHADOW_SUBDIRS)


def _tex_fmt_for_dir(path: str) -> str:
    if _is_blob_shadow(path):
        return config.cfg.TEX_FMT_UI
    rel = path.replace("\\", "/").rstrip("/")
    dirname = os.path.basename(rel)
    if dirname in ("pics", "sprites"):
        return config.cfg.TEX_FMT_UI
    elif dirname in ("models", "players", "env"):
        return config.cfg.TEX_FMT_MODELS
    else:
        return config.cfg.TEX_FMT_TEXTURES


def _mip_for_dir(path: str) -> bool:
    if _is_blob_shadow(path):
        return False
    dirname = os.path.basename(path.replace("\\", "/").rstrip("/"))
    if dirname in ("env", "pics"):
        return False
    return config.cfg.TEX_MIP


def _dxt_fmt_for_dir(path: str) -> str:
    if config.cfg.TEX_PC_FMT:
        return config.cfg.TEX_PC_FMT
    if _is_blob_shadow(path):
        return "dxt5"
    rel = path.replace("\\", "/").rstrip("/")
    dirname = os.path.basename(rel)
    if dirname in ("pics", "sprites"):
        return "dxt5"
    return "dxt1"


def _vq_for_dir(path: str) -> bool:
    dirname = os.path.basename(path.replace("\\", "/").rstrip("/"))
    key = f"TEX_VQ_{dirname.upper()}"
    return getattr(config.cfg, key, True)


def _max_size_for_dir(path: str) -> int:
    dirname = os.path.basename(path.replace("\\", "/").rstrip("/"))
    if dirname in ("models", "players", "env"):
        return config.cfg.TEX_MAX_SIZE_MODELS
    if dirname in ("pics", "sprites"):
        return config.cfg.TEX_MAX_SIZE_UI
    return config.cfg.TEX_MAX_SIZE_TEXTURES


def _is_power_of_two(n: int) -> bool:
    return n > 0 and (n & (n - 1)) == 0


def _png_dimensions(path: str):
    try:
        with open(path, "rb") as f:
            f.seek(16)
            return (int.from_bytes(f.read(4), "big"), int.from_bytes(f.read(4), "big"))
    except Exception:
        return None


def _split_flare_pngs(png_list):
    """Split (root, file) tuples into (main, flare) by the f_* prefix rule."""
    flare = [(root, f) for root, f in png_list
             if is_flare_sprite(os.path.join(root, f))]
    main = [(root, f) for root, f in png_list
            if not is_flare_sprite(os.path.join(root, f))]
    return main, flare


def _split_pngs_by_pot(start_dir: str):
    pot = []
    npot_list = []
    for root, _, files in os.walk(start_dir):
        for f in files:
            if not f.lower().endswith(".png"):
                continue
            path = os.path.join(root, f)
            dims = _png_dimensions(path)
            if dims:
                w, h = dims
                if _is_power_of_two(w) and _is_power_of_two(h):
                    pot.append((root, f))
                else:
                    npot_list.append((root, f))
    return pot, npot_list


def _convert_png_group(png_list, start_dir, output_fmt, force: bool = False, **kw):
    from lib.pvrconv import convert_single as _convert_single

    if not png_list:
        return

    tool = kw.get("tool", "pvrtex")
    workers = kw.get("workers", 4)

    tasks = []
    skipped = 0
    ext = "." + output_fmt
    for root, f in png_list:
        src = os.path.join(root, f)
        dst = os.path.join(root, os.path.splitext(f)[0] + ext)
        if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
            skipped += 1
            continue
        tasks.append((f, root, output_fmt, kw))

    if not tasks:
        if skipped:
            print(f"  [PVR] All {skipped} PNG → {output_fmt.upper()} up to date")
        return

    if not (shutil.which(tool) or (os.path.exists(tool) and os.access(tool, os.X_OK))):
        container_list = [os.path.join(root, f) for f, root, *_ in tasks]
        _pvr_convert_in_container(start_dir, output_fmt, kw, files=container_list)
        return

    if skipped:
        print(f"  [PVR] {len(tasks)} to convert, {skipped} skipped (up to date)")
    else:
        print(f"  [PVR] Converting {len(tasks)} PNG → {output_fmt.upper()} ({workers} workers)")

    import multiprocessing
    with multiprocessing.Pool(processes=workers) as pool:
        results = pool.map(_convert_single, tasks)

    ok = 0
    fail = 0
    total_src = 0
    total_dst = 0
    failed = []
    for r in results:
        if r["ok"]:
            total_src += r["src_size"]
            total_dst += r["dst_size"]
            ok += 1
            print(report.conv_line(r["rel"], r["src_ext"], r["src_size"], r["dst_ext"], r["dst_size"]))
        else:
            fail += 1
            failed.append(r["rel"])
            print(report.conv_error(r["rel"], r["src_ext"], r.get("error", "")))

    dst_label = output_fmt.upper()
    if ok:
        print(f"    {report.conv_summary('PNG', dst_label, total_src, total_dst, ok)}")
    if fail:
        print(f"    Failures: {fail}")
        for f in failed:
            print(f"      {f}")


def _remove_by_ext(staging_dir: str, exts: set, label: str = ""):
    count = 0
    total = 0
    for root, _, files in os.walk(staging_dir):
        for f in files:
            if any(f.lower().endswith(e) for e in exts):
                path = os.path.join(root, f)
                total += os.path.getsize(path)
                os.remove(path)
                count += 1
    tag = label or f"{'/'.join(exts)}"
    print(f"[TEX] Removed {count} {tag} files ({total / 1048576:.1f} MB) from staging.")


def cmd_cook_tex(flags: dict):
    staging_dir = str(config.cfg.ASSETS_DIR)
    jobs = flags.get("jobs") or multiprocessing.cpu_count()
    png = flags.get("png", False)
    remove = flags.get("remove", False)
    pvr = flags.get("pvr", False)
    dxt = flags.get("dxt", False)
    force = flags.get("force", False)

    if not os.path.exists(staging_dir):
        print(f"Error: staging directory '{staging_dir}' not found. Run unpack first.")
        sys.exit(1)

    if remove:
        targets = {}
        if png:
            targets["PNG"] = {".png"}
        if pvr:
            targets["PVR"] = {".pvr"}
        if dxt:
            targets["DDS"] = {".dds"}
        if png or pvr:
            targets["VMU-ICON"] = {VMU_ICON_EXT, VMU_LCD_EXT}
        if targets:
            for label, exts in targets.items():
                _remove_by_ext(staging_dir, exts, label)
            return

    if png:
        _convert_wal_to_png(staging_dir, jobs, force=force)
        _convert_pcx_to_png(staging_dir, jobs, force=force)
        _convert_tga_to_png(staging_dir, jobs, force=force)

    if png or pvr:
        from cook.vmuicon import cook_vmu_icons
        cook_vmu_icons(staging_dir, force=force)

    for subdir in TEX_COOK_SUBDIRS:
        full = os.path.join(staging_dir, subdir)
        if not os.path.isdir(full):
            continue
        tex_fmt = _tex_fmt_for_dir(full)
        mip = _mip_for_dir(full)

        has_pngs = any(f.lower().endswith(".png")
                       for root, _, files in os.walk(full)
                       for f in files)
        if not has_pngs:
            continue

        if pvr:
            vq = _vq_for_dir(full)
            flare_fmt = getattr(config.cfg, "TEX_FMT_FLARE", tex_fmt)
            pot_pngs, npot_pngs = _split_pngs_by_pot(full)
            total = len(pot_pngs) + len(npot_pngs)
            if total == 0:
                continue
            # Flare/lens glow sprites (sprites/f_*) cook to ARGB4444 for
            # smooth alpha; everything else keeps the directory format.
            pot_main, pot_flare = _split_flare_pngs(pot_pngs)
            npot_main, npot_flare = _split_flare_pngs(npot_pngs)
            groups = [(pot_main, tex_fmt, False), (npot_main, tex_fmt, True),
                      (pot_flare, flare_fmt, False), (npot_flare, flare_fmt, True)]
            n_flare = len(pot_flare) + len(npot_flare)
            print(f"[TEX] PNG→PVR ({subdir}/, fmt={tex_fmt}, VQ={'yes' if vq else 'no'}, "
                  f"POT={len(pot_pngs)}, NPOT={len(npot_pngs)}, flare={n_flare}x{flare_fmt})")

            for pngs, fmt, is_npot in groups:
                if not pngs:
                    continue
                kw = dict(tool=config.cfg.PVRTEX_PATH,
                          fmt=fmt, flare_fmt=flare_fmt, vq=vq,
                          blob_fmt=getattr(config.cfg, "TEX_FMT_BLOB", "argb4444"),
                          mip=False, dither=config.cfg.TEX_DITHER,
                          workers=jobs,
                          max_size=_max_size_for_dir(full),
                          square=getattr(config.cfg, "TEX_VQ_SQUARE", True),
                          square_except=list(getattr(
                              config.cfg, "TEX_VQ_SQUARE_EXCEPT", None) or []),
                          verbose=config.cfg.TEX_CB == "small")
                if vq:
                    kw["cb"] = config.cfg.TEX_CB
                if is_npot:
                    kw["pad_pot"] = True
                _convert_png_group(pngs, full, "pvr", force=force, **kw)

        if dxt:
            fmt = _dxt_fmt_for_dir(full)
            _pvr_batch_convert(full, "dds", force=force,
                               tool=config.cfg.PVRTEX_PATH,
                               pc_fmt=fmt, mip=mip, workers=jobs)

    print("[TEX] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Texture Cooker")
    parser.add_argument("--png", action="store_true", help="Convert WAL/PCX/TGA→PNG")
    parser.add_argument("--remove", action="store_true", help="Delete PNGs instead of converting")
    parser.add_argument("--pvr", action="store_true", help="Convert PNG→PVR VQ (DC)")
    parser.add_argument("--dxt", action="store_true", help="Convert PNG→DDS DXT (PC)")
    parser.add_argument("--jobs", "-j", type=int, default=None, help="Parallel workers (default: all cores)")
    args = parser.parse_args()
    if not any((args.png, args.pvr, args.dxt)):
        parser.print_help()
        sys.exit(1)
    cmd_cook_tex(vars(args))


if __name__ == "__main__":
    main()
