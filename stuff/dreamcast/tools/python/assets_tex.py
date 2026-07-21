#!/usr/bin/env python3
"""Texture pipeline: WAL→PNG, PCX→PNG, TGA→PNG, PNG→PVR/DT/DDS."""

import os
import sys
import shutil
import multiprocessing
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config
from lib import wal2png, pcx2png, tga2png, report
from lib.pvrconv import batch_convert as pvr_batch_convert


def _to_container_path(host_path: str) -> str:
    """Translate a host absolute path to the container path."""
    host_root = str(config.PROJECT_ROOT)
    if host_path.startswith(host_root):
        rel = host_path[len(host_root):].lstrip("/")
        return f"{config.PROJECT_DIR}/{rel}"
    return host_path


def _pvr_batch_convert(start_dir: str, output_fmt: str, **kw):
    """Run pvrtex conversion, falling back to container if tool not on host."""
    tool = kw.get("tool", "pvrtex")
    if output_fmt == "dds":
        _dds_convert(start_dir, kw)
    elif shutil.which(tool) or (os.path.exists(tool) and os.access(tool, os.X_OK)):
        pvr_batch_convert(start_dir, output_fmt, **kw)
    else:
        _pvr_convert_in_container(start_dir, output_fmt, kw)


def _dds_convert(start_dir: str, kw: dict):
    from concurrent.futures import ThreadPoolExecutor, as_completed
    import subprocess

    if not shutil.which("convert"):
        print("  [FAIL] ImageMagick 'convert' not found.")
        return

    pc_fmt = kw.get("pc_fmt", "dxt1")
    if pc_fmt not in ("dxt1", "dxt5"):
        print(f"  [SKIP] Unsupported DDS format: {pc_fmt}")
        return

    pngs = [(os.path.join(root, f), f) for root, _, files in os.walk(start_dir) for f in files if f.lower().endswith(".png")]
    if not pngs:
        return

    workers = kw.get("workers", 4)

    def _convert_one(fullpath: str, filename: str) -> dict:
        d = os.path.dirname(fullpath)
        base = os.path.splitext(filename)[0]
        dst = os.path.join(d, base + ".dds")
        rel = os.path.relpath(fullpath)
        try:
            src_size = os.path.getsize(fullpath)
            if pc_fmt in ("dxt1", "dxt5"):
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

            cmd = ["convert", fullpath]
            if not config.TEX_DITHER:
                cmd += ["-dither", "None"]
            cmd += ["-define", f"dds:compression={pc_fmt}", "-define", "dds:alpha_threshold=1"]
            if kw.get("mip", True):
                cmd += ["-define", "dds:mipmaps=auto"]
            cmd += [dst]
            subprocess.run(cmd, check=True, capture_output=True, text=True)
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

def _pvr_convert_in_container(start_dir: str, output_fmt: str, kw: dict):
    from concurrent.futures import ThreadPoolExecutor, as_completed
    from lib.pvrconv import get_png_dimensions, is_power_of_two
    import subprocess

    pvr_tool = kw.get("tool", "pvrtex")
    workers = kw.get("workers", 4)

    pngs = [os.path.join(root, f) for root, _, files in os.walk(start_dir) for f in files if f.lower().endswith(".png")]
    if not pngs:
        return

    ok = fail = total_src = total_dst = 0
    failed = []
    pad_pot = kw.get("pad_pot", False)

    def _run_in_container(cmd: str) -> tuple[bool, str]:
        """Run pvrtex in container, capture output, return (ok, error_msg)."""
        if not shutil.which("podman"):
            return False, "podman not found"
        try:
            result = subprocess.run(
                ["podman", "inspect", "-f", "{{.State.Running}}", config.CONTAINER_NAME],
                capture_output=True, text=True
            )
            if result.returncode != 0:
                return False, f"Container '{config.CONTAINER_NAME}' not found"
            if result.stdout.strip() != "true":
                subprocess.run(["podman", "start", config.CONTAINER_NAME], check=True)
            podman_args = ["podman", "exec", config.CONTAINER_NAME, "bash", "-c",
                           f"cd {config.PROJECT_DIR} && {config.SOURCE_ENV} && {cmd}"]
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
            cb = kw.get("cb", "256")
            vq = kw.get("vq", True)
            cmd = f"{pvr_tool} -i {src} -o {dst} -f {tex_fmt}"

            dims = get_png_dimensions(fullpath)
            w, h = dims if dims else (0, 0)
            pot = is_power_of_two(w) and is_power_of_two(h)

            if vq:
                if cb == "small" and (not pot or not pot):
                    cmd += " -c"
                elif cb == "small":
                    cmd += " -c small"
                elif cb:
                    cmd += f" -c {cb}"
                else:
                    cmd += " -c"

            if vq and w != h:
                if not pot and pad_pot:
                    cmd += " -r UP"
                pw = 1 << (w - 1).bit_length()
                ph = 1 << (h - 1).bit_length()
                if pw != ph:
                    cmd += " -R X2"
            elif not pot and pad_pot:
                cmd += " -r UP"

            if kw.get("mip", True):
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
        if success:
            host_dst = os.path.join(d, base + "." + output_fmt)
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

def _convert_wal_to_png(staging_dir: str, jobs: int):
    tex_dir = os.path.join(staging_dir, "textures")
    palette = os.path.join(staging_dir, "pics", "colormap.pcx")
    if os.path.exists(tex_dir) and os.path.exists(palette):
        print("Converting WAL → PNG...")
        pal_data = wal2png.load_palette_from_colormap_pcx(palette)
        wal2png.batch_convert(tex_dir, tex_dir, pal_data, workers=jobs)


def _convert_pcx_to_png(staging_dir: str, jobs: int):
    for sub in ("pics", "models", "players", "sprites"):
        d = os.path.join(staging_dir, sub)
        if os.path.exists(d):
            print(f"Converting PCX → PNG in {sub}...")
            pcx2png.batch_convert(d, d, workers=jobs)


def _convert_tga_to_png(staging_dir: str, jobs: int):
    env_dir = os.path.join(staging_dir, "env")
    if os.path.exists(env_dir):
        print("Converting TGA → PNG in env...")
        tga2png.batch_convert(env_dir, env_dir, workers=jobs)


# ── Determine format per directory ──

def _is_blob_shadow(path: str) -> bool:
    return "blob_shadow" in path.replace("\\", "/")


def _tex_fmt_for_dir(path: str) -> str:
    """Return the pvrtex format for the given subdirectory."""
    if _is_blob_shadow(path):
        return config.TEX_FMT_UI
    rel = path.replace("\\", "/").rstrip("/")
    dirname = os.path.basename(rel)
    if dirname in ("pics", "sprites"):
        return config.TEX_FMT_UI
    elif dirname in ("models", "players", "env"):
        return config.TEX_FMT_MODELS
    else:
        return config.TEX_FMT_TEXTURES


def _mip_for_dir(path: str) -> bool:
    """Return whether mipmaps should be generated for this directory."""
    if _is_blob_shadow(path):
        return False
    dirname = os.path.basename(path.replace("\\", "/").rstrip("/"))
    if dirname in ("env", "pics", "sprites"):
        return False
    return config.TEX_MIP


def _dxt_fmt_for_dir(path: str) -> str:
    """Return DDS format per directory: DXT5 for alpha, DXT1 otherwise."""
    if config.TEX_PC_FMT:
        return config.TEX_PC_FMT
    if _is_blob_shadow(path):
        return "dxt1"
    rel = path.replace("\\", "/").rstrip("/")
    dirname = os.path.basename(rel)
    if dirname in ("pics", "sprites"):
        return "dxt5"
    return "dxt1"


def _vq_for_dir(path: str) -> bool:
    """Return whether VQ should be enabled for this subdirectory."""
    dirname = os.path.basename(path.replace("\\", "/").rstrip("/"))
    key = f"TEX_VQ_{dirname.upper()}"
    return getattr(config, key, True)


def _is_power_of_two(n: int) -> bool:
    return n > 0 and (n & (n - 1)) == 0


def _png_dimensions(path: str):
    """Read PNG dimensions without PIL."""
    try:
        with open(path, "rb") as f:
            f.seek(16)
            return (int.from_bytes(f.read(4), "big"), int.from_bytes(f.read(4), "big"))
    except Exception:
        return None


def _split_pngs_by_pot(start_dir: str):
    """Walk directory, classify PNGs by POT/NPOT. Returns (pot_pngs, npot_pngs) as
    lists of (root, filename)."""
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


def _convert_png_group(png_list, start_dir, output_fmt, **kw):
    from lib.pvrconv import convert_single as _convert_single

    if not png_list:
        return

    tool = kw.get("tool", "pvrtex")
    workers = kw.get("workers", 4)

    if not (shutil.which(tool) or (os.path.exists(tool) and os.access(tool, os.X_OK))):
        _pvr_convert_in_container(start_dir, output_fmt, kw)
        return

    tasks = [(f, root, output_fmt, kw) for root, f in png_list]
    print(f"  [PVR] Converting {len(png_list)} PNG → {output_fmt.upper()} ({workers} workers)")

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


# ── Remove files by extension ──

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

# ── Main ──

def cmd_cook_tex(flags: dict):
    """Run cook --tex with the given flags."""
    staging_dir = str(config.ASSETS_DIR)
    jobs = flags.get("jobs") or multiprocessing.cpu_count()
    png = flags.get("png", False)
    remove = flags.get("remove", False)
    pvr = flags.get("pvr", False)
    dxt = flags.get("dxt", False)

    if not os.path.exists(staging_dir):
        print(f"Error: staging directory '{staging_dir}' not found. Run unpack first.")
        sys.exit(1)

    # --remove with any format flag: delete output files instead of converting
    if remove:
        targets = {}
        if png:
            targets["PNG"] = {".png"}
        if pvr:
            targets["PVR"] = {".pvr"}
        if dxt:
            targets["DDS"] = {".dds"}
        if targets:
            for label, exts in targets.items():
                _remove_by_ext(staging_dir, exts, label)
            return

    # Step 1: --png (WAL/PCX/TGA → PNG)
    if png:
        print("[TEX] Converting WAL/PCX/TGA to PNG...")
        _convert_wal_to_png(staging_dir, jobs)
        _convert_pcx_to_png(staging_dir, jobs)
        _convert_tga_to_png(staging_dir, jobs)

    # Step 2: PNG → target formats
    for subdir in ("textures", "pics", "sprites", "models", "players", "env"):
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
            pot_pngs, npot_pngs = _split_pngs_by_pot(full)
            total = len(pot_pngs) + len(npot_pngs)
            if total == 0:
                continue
            print(f"[TEX] PNG→PVR ({subdir}/, fmt={tex_fmt}, VQ={'yes' if vq else 'no'}, "
                  f"POT={len(pot_pngs)}, NPOT={len(npot_pngs)})")

            # POT + VQ → PVR con VQ
            if pot_pngs and vq:
                _convert_png_group(pot_pngs, full, "pvr",
                                   tool=config.PVRTEX_PATH,
                                   fmt=tex_fmt,
                                   vq=True,
                                   cb=config.TEX_CB,
                                   mip=mip,
                                   dither=config.TEX_DITHER,
                                   workers=jobs,
                                   verbose=config.TEX_CB == "small")
            # POT + no VQ → PVR sin comprimir
            if pot_pngs and not vq:
                _convert_png_group(pot_pngs, full, "pvr",
                                   tool=config.PVRTEX_PATH,
                                   fmt=tex_fmt,
                                   vq=False,
                                   mip=mip,
                                   dither=config.TEX_DITHER,
                                   workers=jobs)
            # NPOT + VQ → PVR con pad a POT + VQ
            if npot_pngs and vq:
                _convert_png_group(npot_pngs, full, "pvr",
                                   tool=config.PVRTEX_PATH,
                                   fmt=tex_fmt,
                                   vq=True,
                                   cb=config.TEX_CB,
                                   pad_pot=True,
                                   mip=mip,
                                   dither=config.TEX_DITHER,
                                   workers=jobs,
                                   verbose=config.TEX_CB == "small")
            # NPOT + no VQ → PVR con pad a POT (sin -c)
            if npot_pngs and not vq:
                _convert_png_group(npot_pngs, full, "pvr",
                                   tool=config.PVRTEX_PATH,
                                   fmt=tex_fmt,
                                   vq=False,
                                   pad_pot=True,
                                   mip=mip,
                                   dither=config.TEX_DITHER,
                                   workers=jobs)

        if dxt:
            fmt = _dxt_fmt_for_dir(full)
            print(f"[TEX] PNG→DDS ({subdir}/, fmt={fmt})...")
            _pvr_batch_convert(full, "dds",
                               tool=config.PVRTEX_PATH,
                               pc_fmt=fmt,
                               mip=mip,
                               workers=jobs)

    print("[TEX] Done.")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Texture Cooker")
    parser.add_argument("--png", action="store_true",
                        help="Convert WAL/PCX/TGA→PNG")
    parser.add_argument("--remove", action="store_true",
                        help="Delete PNGs instead of converting")
    parser.add_argument("--pvr", action="store_true",
                        help="Convert PNG→PVR VQ (DC)")
    parser.add_argument("--dxt", action="store_true",
                        help="Convert PNG→DDS DXT (PC)")
    parser.add_argument("--jobs", "-j", type=int, default=None,
                        help=f"Parallel workers (default: all cores)")
    args = parser.parse_args()

    if not any((args.png, args.pvr, args.dxt)):
        parser.print_help()
        sys.exit(1)

    cmd_cook_tex(vars(args))


if __name__ == "__main__":
    main()
