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


def convert_single(file_info):
    filename, root, output_fmt, kw = file_info
    full_path = os.path.join(root, filename)
    base_name = os.path.splitext(filename)[0]
    rel = os.path.relpath(os.path.join(root, filename))

    dims = get_png_dimensions(full_path)
    if not dims:
        return {"ok": False, "rel": rel, "src_ext": "PNG", "error": "unreadable PNG"}

    w, h = dims
    pot = is_power_of_two(w) and is_power_of_two(h)
    pvr_tool = kw.get("tool", TOOL)
    src_size = os.path.getsize(full_path)

    if output_fmt == "pvr":
        ext = ".pvr"
        tex_fmt = kw.get("fmt", "rgb565")
        vq = kw.get("vq", True)
        cb = kw.get("cb", "256")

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
