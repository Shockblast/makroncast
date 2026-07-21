#!/usr/bin/env python3
"""Makroncast — unified dev tool CLI."""

import sys

from lib.batch_flags import CommandDef


cook_cmd = CommandDef("cook", "Cook/process game assets")
cook_cmd.group("tex",         ["--png", "--pvr", "--dxt", "--dt"])
cook_cmd.group("snd",         ["--adpcm", "--wav", "--ogg"])
cook_cmd.group("vid",         ["--roq"])
cook_cmd.group("bsp",         ["--info", "--extract", "--dump-extents"])
cook_cmd.group("bsplite",     ["--bsplite"])
cook_cmd.group("md2lite",     ["--md2lite"])
cook_cmd.group("blob",        ["--blob-shadows"])
cook_cmd.group("atlas",       ["--atlas"])
cook_cmd.group("other",       ["--lower-case", "--delete-unused"])
cook_cmd.flag("--jobs",       type="value", short="-j",   desc="Parallel workers")
cook_cmd.flag("--remove",     type="bool",                desc="Remove output instead of converting")
cook_cmd.flag("--force",      type="bool",                desc="Force reprocess")
cook_cmd.flag("--name",       type="value",               desc="Filter by name")
cook_cmd.flag("--atlas-size", type="value",               desc="Atlas size (default: 512)")

sync_cmd = CommandDef("sync", "Sync assets to mirror")
sync_cmd.group("sync_fmt", [
    "--wal", "--pcx", "--tga", "--bsp", "--md2", "--md2lite", "--ent", "--bsplite", "--light",
    "--wav", "--ogg", "--cin",
    "--png", "--dxt", "--pvr", "--dt", "--adpcm", "--roq",
    "--atlas", "--core", "--cfg", "--bench", "--q2",
])
sync_cmd.flag("--type",      type="value", desc="debug|release")
sync_cmd.flag("--remove",    type="bool",  desc="Remove instead of copy")
sync_cmd.flag("--lowercase", type="bool",  desc="Lowercase all paths")


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("--help", "-h"):
        show_help()
        return

    cmd = sys.argv[1]
    args = sys.argv[2:]

    # ── Build commands ──
    if cmd == "dc":
        from build import cmd_dc
        cmd_dc(args)
    elif cmd == "pc":
        from build import cmd_pc
        cmd_pc(args)
    elif cmd == "launcher":
        from build import cmd_launcher
        cmd_launcher(args)
    elif cmd == "clean":
        from build import cmd_clean
        cmd_clean(args)
    elif cmd == "build":
        from build import cmd_build
        cmd_build(args)

    # ── Run commands ──
    elif cmd in ("runpc", "rundc", "shell"):
        from run import cmd_runpc, cmd_rundc, cmd_shell
        handlers = {"runpc": cmd_runpc, "rundc": cmd_rundc, "shell": cmd_shell}
        handlers[cmd](args)

    # ── Asset commands ──
    elif cmd == "cook":
        _cmd_cook(args)
    elif cmd == "sync":
        _cmd_sync(args)
    elif cmd == "cdi":
        from assets_cdi import cmd_cdi
        type_ = _flag_value(args, "--type")
        cmd_cdi({"type": type_ or "debug"})
    elif cmd == "strip":
        from assets_strip import cmd_strip
        type_ = _flag_value(args, "--type")
        cmd_strip({"type": type_ or "debug", "keep_png": "--keep-png" in args})
    elif cmd == "unpack":
        from assets_unpack import cmd_unpack
        type_ = _flag_value(args, "--type")
        flags = {"type": type_ or "debug"}
        flags["full_md2"] = "--full-md2" in args
        flags["q2_n64"] = "--q2-n64" in args
        flags["chaingun"] = "--chaingun" in args
        cmd_unpack(flags)
    else:
        print(f"Error: unknown command '{cmd}'")
        show_help()
        sys.exit(1)


def _flag_value(args: list[str], flag: str) -> str | None:
    for i, a in enumerate(args):
        if a == flag and i + 1 < len(args):
            return args[i + 1]
    return None


def _cmd_cook(args: list[str]):
    import config as _cfg

    parsed = cook_cmd.parse(args)
    if not parsed.ok:
        for e in parsed.errors:
            print(f"Error: {e}")
        print()
        print(cook_cmd.help())
        sys.exit(1)

    groups = parsed.groups
    f = parsed.flags
    rest = parsed.rest

    lower_case = f.get("--lower-case", False)
    delete_unused = f.get("--delete-unused", False)

    if "atlas" in groups:
        _cmd_cook_atlas(rest, f)
    elif "bsp" in groups:
        from assets_bsp import cmd_cook_bsp
        cmd_cook_bsp(rest)
    elif "bsplite" in groups:
        from assets_bsp import cmd_bsplite
        cmd_bsplite(rest)
    elif "md2lite" in groups:
        from assets_md2 import cmd_cook_md2lite
        cmd_cook_md2lite(rest)
    elif "blob" in groups:
        _cmd_cook_blob()
    elif "tex" in groups:
        from assets_tex import cmd_cook_tex
        flags = {
            "png": f["--png"],
            "pvr": f["--pvr"],
            "dxt": f["--dxt"],
            "dt": f["--dt"],
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
        }
        cmd_cook_tex(flags)
    elif "snd" in groups:
        from assets_snd import cmd_cook_snd
        flags = {
            "adpcm": f["--adpcm"],
            "wav": f["--wav"],
            "ogg": f["--ogg"],
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
        }
        cmd_cook_snd(flags)
    elif "vid" in groups:
        from assets_vid import cmd_cook_vid
        flags = {"roq": f["--roq"], "name": f["--name"], "remove": f["--remove"]}
        cmd_cook_vid(flags)
    elif not groups and not lower_case and not delete_unused:
        print()
        print(cook_cmd.help())
        sys.exit(1)

    if lower_case:
        _cfg.lowercase_tree(str(_cfg.ASSETS_DIR))
        print("[COOK] Lowercase applied to staging.")

    if delete_unused:
        from assets_unpack import _delete_unused
        _delete_unused(str(_cfg.ASSETS_DIR))


def _cmd_cook_atlas(rest: list[str], flags: dict):
    """Run atlas_pack.py to generate UI atlas (PNG + .def without extensions)."""
    import subprocess, os, glob

    if flags.get("--remove"):
        import config as _cfg
        output_dir = str(_cfg.ASSETS_DIR / "pics")
        for f in glob.glob(os.path.join(output_dir, "ui_atlas_*")):
            os.remove(f)
            print(f"  [CLEAN] Removed {os.path.basename(f)}")
        print("[ATLAS] Atlas files cleaned.")
        return

    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.normpath(os.path.join(script_dir, "..", "..", "..", ".."))
    atlas_path = os.path.join(project_root, "stuff", "dreamcast", "others", "atlas_pack.py")

    if not os.path.isfile(atlas_path):
        print(f"Error: atlas_pack.py not found at {atlas_path}")
        sys.exit(1)

    import config as _cfg
    output_dir = str(_cfg.ASSETS_DIR / "pics")

    if not os.path.isdir(output_dir):
        print(f"Error: directory '{output_dir}' not found. Run unpack + cook --png first.")
        sys.exit(1)

    atlas_size = int(flags["--atlas-size"]) if flags["--atlas-size"] else 512

    cmd = [sys.executable, atlas_path,
           "--input", output_dir,
           "--output", output_dir,
           "--atlas-size", str(atlas_size),
           "--preset", "menu"]
    print(f"[ATLAS] Running atlas_pack (size={atlas_size})...")
    result = subprocess.run(cmd)
    if result.returncode != 0:
        sys.exit(result.returncode)

    from lib import report
    total = 0
    count = 0
    for f in sorted(glob.glob(os.path.join(output_dir, "ui_atlas_*"))):
        sz = os.path.getsize(f)
        total += sz
        count += 1
        name = os.path.basename(f)
        ext = os.path.splitext(name)[1].lstrip(".").upper() or "FILE"
        print(f"    {name} | {ext} {report.human_size(sz)}")
    if count:
        print(f"    Total: {count} files | {report.human_size(total)}")


def _cmd_sync(args: list[str]):
    from assets_sync import cmd_sync

    parsed = sync_cmd.parse(args)
    if not parsed.ok:
        for e in parsed.errors:
            print(f"Error: {e}")
        print()
        print(sync_cmd.help())
        sys.exit(1)

    f = parsed.flags
    flags = {
        "type": f["--type"] or "debug",
        "lowercase": f["--lowercase"],
        "remove": f["--remove"],
        "q2": f["--q2"],
        "cfg": f["--cfg"],
        "bench": f["--bench"],
        "wal": f["--wal"],
        "pcx": f["--pcx"],
        "tga": f["--tga"],
        "bsp": f["--bsp"],
        "ent": f["--ent"],
        "bsplite": f["--bsplite"],
        "light": f["--light"],
        "md2": f["--md2"],
        "md2lite": f["--md2lite"],
        "wav": f["--wav"],
        "ogg": f["--ogg"],
        "cin": f["--cin"],
        "png": f["--png"],
        "dxt": f["--dxt"],
        "pvr": f["--pvr"],
        "dt": f["--dt"],
        "adpcm": f["--adpcm"],
        "roq": f["--roq"],
        "atlas": f["--atlas"],
        "core": f["--core"],
    }

    cmd_sync(flags)


def _cmd_cook_blob():
    """Copy blob shadow assets from stuff/ to staging."""
    import shutil, os
    import config as _cfg

    src = _cfg.STUFF_DIR / "assets" / "blob_shadow"
    dst = _cfg.ASSETS_DIR / "models" / "objects" / "blob_shadow"

    if not src.exists():
        print(f"Error: blob shadow assets not found at {src}")
        sys.exit(1)

    dst.mkdir(parents=True, exist_ok=True)
    for f in src.iterdir():
        if f.is_file():
            shutil.copy2(str(f), str(dst / f.name))
            print(f"  [CP] {f.name}")

    print(f"[BLOB] Copied to {dst}")


def show_help():
    print("Makroncast Dev Tool")
    print("====================")
    print("Usage: ./mkdc <command> [options]")
    print()
    print("Build commands:")
    print("  dc, pc, launcher, clean, build")
    print()
    print("Run commands:")
    print("  runpc, rundc, shell")
    print()
    print("Asset commands:")
    print("  cook         Convert/process game assets")
    print("  sync         Sync assets to mirror")
    print("  cdi          Package CDI image")
    print("  strip        Strip debug assets")
    print("  unpack       Extract PAKs to staging")
    print()
    print("For detailed flag reference, use:  ./mkdc <command> --help")


if __name__ == "__main__":
    main()
