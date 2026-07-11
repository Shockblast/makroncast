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

    has_format = any(f in args for f in ("--tex", "--snd", "--vid"))
    lower_case = "--lower-case" in args

    if "--tex" in args:
        from assets_tex import cmd_cook_tex
        flags = {"png_conv": "--png-conv" in args,
                 "pvr": "--pvr" in args, "dxt": "--dxt" in args}
        j = _flag_value(args, "--jobs") or _flag_value(args, "-j")
        flags["jobs"] = int(j) if j else None
        cmd_cook_tex(flags)
    elif "--snd" in args:
        from assets_snd import cmd_cook_snd
        flags = {"adpcm": "--adpcm" in args,
                 "sfx": "--sfx" in args, "ost": "--ost" in args}
        j = _flag_value(args, "--jobs") or _flag_value(args, "-j")
        flags["jobs"] = int(j) if j else None
        cmd_cook_snd(flags)
    elif "--vid" in args:
        from assets_vid import cmd_cook_vid
        flags = {"roq": "--roq" in args}
        name = _flag_value(args, "--name")
        if name:
            flags["name"] = name
        cmd_cook_vid(flags)
    elif not has_format and not lower_case:
        print("Error: cook requires --tex, --snd, or --vid")
        print("  cook --tex [--png-conv] [--pvr] [--dxt] [--jobs N]")
        print("  cook --snd [--adpcm] [--sfx] [--ost] [--jobs N]")
        print("  cook --vid [--roq]")
        print("  cook --lower-case              Lowercase staging only")
        sys.exit(1)

    # Post-processing: lowercase staging (runs even without format flags)
    if lower_case:
        _cfg.lowercase_tree(str(_cfg.ASSETS_DIR))
        print("[COOK] Lowercase applied to staging.")


def _cmd_sync(args: list[str]):
    from assets_sync import cmd_sync
    import config

    type_ = _flag_value(args, "--type") or "debug"
    manifest = _flag_value(args, "--manifest")

    flags = {
        "type": type_,
        "manifest": manifest,
        "lowercase": "--lowercase" in args,
        "tex": "--tex" in args,
        "snd": "--snd" in args,
        "vid": "--vid" in args,
        "cfg": "--cfg" in args,
        "bench": "--bench" in args,
        "q2": "--q2" in args,
        "png": "--png" in args,
        "dxt": "--dxt" in args,
        "adpcm": "--adpcm" in args,
        "roq": "--roq" in args,
        "sfx": "--sfx" in args,
        "ost": "--ost" in args,
    }

    if not any(flags.get(k) for k in ("tex", "snd", "vid", "cfg", "bench")):
        if not manifest:
            manifest = str(config.DEV_ASSETS_MANIFEST if type_ == "debug"
                          else config.RELEASE_ASSETS_MANIFEST)
        flags["manifest"] = manifest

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
    print("  cook --tex [--png-conv] [--pvr] [--dxt] [--jobs N]")
    print("  cook --snd [--adpcm] [--sfx] [--ost] [--jobs N]")
    print("  cook --vid [--roq]")
    print("  cook --lower-case          Lowercase staging directory")
    print("  sync [--tex --q2/--png/--dxt] [--snd --q2/--adpcm] [--vid --q2/--roq]")
    print("       [--cfg] [--bench] [--manifest P] [--lowercase] [--type T]")
    print("  unpack [--type debug|release]")
    print("  cdi [--type debug|release]")
    print("  strip [--type T] [--keep-png]")
    print()
    print("See PLAN.md for full flag reference.")


if __name__ == "__main__":
    main()
