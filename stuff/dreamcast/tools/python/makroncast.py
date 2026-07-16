#!/usr/bin/env python3
"""Makroncast — unified dev tool CLI."""

import sys


def _parse_type(args: list[str]) -> tuple[str, list[str]]:
    rest = []
    type_ = "debug"
    i = 0
    while i < len(args):
        if args[i] == "--type" and i + 1 < len(args):
            type_ = args[i + 1]
            i += 2
        else:
            rest.append(args[i])
            i += 1
    return type_, rest


def _pop_flag(args: list[str], flag: str) -> bool:
    return flag in args


def _flag_value(args: list[str], flag: str) -> str | None:
    for i, a in enumerate(args):
        if a == flag and i + 1 < len(args):
            return args[i + 1]
    return None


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
        type_, _ = _parse_type(args)
        cmd_cdi({"type": type_})
    elif cmd == "strip":
        from assets_strip import cmd_strip
        type_, rest = _parse_type(args)
        flags = {"type": type_, "keep_png": "--keep-png" in rest}
        cmd_strip(flags)
    elif cmd == "unpack":
        from assets_unpack import cmd_unpack
        type_, rest = _parse_type(args)
        cmd_unpack({"type": type_, "delete_unused": "--delete-unused" in rest})
    else:
        print(f"Error: unknown command '{cmd}'")
        show_help()
        sys.exit(1)


def _cmd_cook(args: list[str]):
    import config as _cfg

    lower_case = "--lower-case" in args
    is_atlas = "--atlas" in args

    # Detect format flags directly (no --tex/--snd/--vid middleman)
    tex_fmts = ("--png-conv", "--pvr", "--dxt", "--dt")
    snd_fmts = ("--adpcm", "--wav", "--ogg")
    vid_fmts = ("--roq",)
    bsp_fmts = ("--info", "--extract", "--dump-extents")
    bsplite_fmts = ("--bsplite",)
    md2lite_fmts = ("--md2lite",)

    is_tex = any(f in args for f in tex_fmts)
    is_snd = any(f in args for f in snd_fmts)
    is_vid = any(f in args for f in vid_fmts)
    is_bsp = any(f in args for f in bsp_fmts)
    is_bsplite = any(f in args for f in bsplite_fmts)
    is_md2lite = any(f in args for f in md2lite_fmts)

    if is_atlas:
        _cmd_cook_atlas(args)
    elif is_bsp:
        from assets_bsp import cmd_cook_bsp
        flags = [a for a in args if a not in bsp_fmts]
        cmd_cook_bsp(flags)
    elif is_bsplite:
        from assets_bsp import cmd_bsplite
        flags = [a for a in args if a not in bsplite_fmts]
        cmd_bsplite(flags)
    elif is_md2lite:
        from assets_md2 import cmd_cook_md2lite
        cmd_cook_md2lite(args)
    elif is_tex:
        from assets_tex import cmd_cook_tex
        flags = {"png_conv": "--png-conv" in args,
                 "pvr": "--pvr" in args, "dxt": "--dxt" in args, "dt": "--dt" in args}
        j = _flag_value(args, "--jobs") or _flag_value(args, "-j")
        flags["jobs"] = int(j) if j else None
        cmd_cook_tex(flags)
    elif is_snd:
        from assets_snd import cmd_cook_snd
        flags = {"adpcm": "--adpcm" in args,
                 "wav": "--wav" in args, "ogg": "--ogg" in args}
        j = _flag_value(args, "--jobs") or _flag_value(args, "-j")
        flags["jobs"] = int(j) if j else None
        cmd_cook_snd(flags)
    elif is_vid:
        from assets_vid import cmd_cook_vid
        flags = {"roq": "--roq" in args}
        name = _flag_value(args, "--name")
        if name:
            flags["name"] = name
        cmd_cook_vid(flags)
    elif not is_tex and not is_snd and not is_vid and not is_bsp and not is_bsplite and not is_md2lite and not lower_case and not is_atlas:
        print("Error: cook requires a format flag (e.g. --pvr, --adpcm, --roq, --atlas, --bsp)")
        print("  cook --png-conv [--pvr] [--dxt] [--jobs N]      Textures")
        print("  cook --adpcm [--wav] [--ogg] [--jobs N]         Audio")
        print("  cook --roq [--name NAME]                        Video")
        print("  cook --bsplite -i base1                        BSPLite + external .light")
        print("  cook --md2lite [--force]                          MD2 Lite (strip odd frames)")
        print("  cook --bsp [--info|--extract|--dump-extents]   BSP analysis")
        print("  cook --atlas [--atlas-size N]                   UI atlas bin-packing")
        print("  cook --lower-case                               Lowercase staging only")
        sys.exit(1)

    # Post-processing: lowercase staging (runs even without format flags)
    if lower_case:
        _cfg.lowercase_tree(str(_cfg.ASSETS_DIR))
        print("[COOK] Lowercase applied to staging.")


def _cmd_cook_atlas(args: list[str]):
    """Run atlas_pack.py to generate UI atlas (PNG + .def without extensions)."""
    import subprocess, sys, os, glob

    is_remove = "--remove" in args

    script_dir = os.path.dirname(os.path.abspath(__file__))
    project_root = os.path.normpath(os.path.join(script_dir, "..", "..", "..", ".."))
    atlas_path = os.path.join(project_root, "stuff", "dreamcast", "others", "atlas_pack.py")

    if not os.path.isfile(atlas_path):
        print(f"Error: atlas_pack.py not found at {atlas_path}")
        sys.exit(1)

    import config as _cfg
    output_dir = str(_cfg.ASSETS_DIR / "pics")

    if is_remove:
        for f in glob.glob(os.path.join(output_dir, "ui_atlas_*")):
            os.remove(f)
            print(f"  [CLEAN] Removed {os.path.basename(f)}")
        print("[ATLAS] Atlas files cleaned.")
        return

    input_dir = output_dir
    if not os.path.isdir(input_dir):
        print(f"Error: input directory '{input_dir}' not found. Run unpack + cook --png-conv first.")
        sys.exit(1)

    atlas_size = 512
    i = 0
    while i < len(args):
        if args[i] == "--atlas-size" and i + 1 < len(args):
            try:
                atlas_size = int(args[i + 1])
                i += 2
                continue
            except ValueError:
                pass
        i += 1

    cmd = [sys.executable, atlas_path,
           "--input", input_dir,
           "--output", output_dir,
           "--atlas-size", str(atlas_size),
           "--preset", "menu"]
    print(f"[ATLAS] Running atlas_pack (size={atlas_size})...")
    result = subprocess.run(cmd)
    if result.returncode != 0:
        sys.exit(result.returncode)


def _cmd_sync(args: list[str]):
    from assets_sync import cmd_sync

    type_ = _flag_value(args, "--type") or "debug"

    flags = {
        "type": type_,
        "lowercase": "--lowercase" in args,
        "remove": "--remove" in args,
        "q2": "--q2" in args,
        "cfg": "--cfg" in args,
        "bench": "--bench" in args,
        "wal": "--wal" in args,
        "pcx": "--pcx" in args,
        "tga": "--tga" in args,
        "bsp": "--bsp" in args,
        "ent": "--ent" in args,
        "bsplite": "--bsplite" in args,
        "light": "--light" in args,
        "md2": "--md2" in args,
        "md2lite": "--md2lite" in args,
        "wav": "--wav" in args,
        "ogg": "--ogg" in args,
        "cin": "--cin" in args,
        "png": "--png" in args,
        "dxt": "--dxt" in args,
        "pvr": "--pvr" in args,
        "dt": "--dt" in args,
        "adpcm": "--adpcm" in args,
        "roq": "--roq" in args,
        "atlas": "--atlas" in args,
        "core": "--core" in args,
    }

    cmd_sync(flags)


def show_help():
    print("Makroncast Dev Tool")
    print("====================")
    print("Usage: ./mkdc <command> [options]")
    print()
    print("Build commands:")
    print("  dc [--release] [--rend gl|soft]   Compile Dreamcast binaries")
    print("  pc [--release] [--rend gl|soft]     Compile PC binaries")
    print("  pc --arch 32                        Compile PC 32-bit")
    print("  launcher                            Compile boot loader")
    print("  clean [--debug] [--release] [...]   Remove build artifacts")
    print("  build [--release] [--skip-assets]   Full Dreamcast build")
    print()
    print("Run commands:")
    print("  runpc [--debug|--release] [--rend soft|gl] [--arch 32|64] [--gdb] [-- <args>]")
    print("  rundc [--debug|--release] [--rend soft|gl] [--emulator flycast] [--gdb]")
    print("  shell [<cmd>]")
    print()
    print("Asset commands:")
    print("  cook --png-conv [--pvr] [--dxt] [--jobs N]   Textures")
    print("  cook --adpcm [--wav] [--ogg] [--jobs N]      Audio")
    print("  cook --roq [--name NAME]                     Video")
    print("  cook --bsplite -i base1                        BSPLite + external .light")
    print("  cook --md2lite [--force]                          MD2 Lite (strip odd frames)")
    print("  cook --bsp [--info|--extract|--dump-extents]   BSP analysis")
    print("  cook --atlas [--atlas-size N]                UI atlas bin-packing")
    print("  cook --atlas --remove                        Clean atlas files from staging")
    print("  cook --lower-case                            Lowercase staging only")
    print("  sync --wal|--pcx|--tga|--bsp|--md2 [--md2lite]  Game assets")
    print("  sync --wav|--ogg|--cin             Audio & video")
    print("  sync --png|--dxt|--adpcm|--roq     Converted formats")
    print("  sync --ent                         Yamagi entity fixes (.ent)")
    print("  sync --bsplite                     BSPLite files (.bsplite)")
    print("  sync --light                       External .light files")
    print("  sync --atlas                        UI atlas (convert + copy)")
    print("  sync --core|--cfg|--bench          Core, configs, bench")
    print("  sync [flags] --remove              Remove instead of copy")
    print("  sync --type debug|release          Target mirror")
    print("  unpack [--type debug|release]")
    print("  cdi [--type debug|release]")
    print("  strip [--type T] [--keep-png]")
    print()
    print("See PLAN.md for full flag reference.")


if __name__ == "__main__":
    main()
