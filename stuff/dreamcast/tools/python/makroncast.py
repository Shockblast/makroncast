#!/usr/bin/env python3
"""Makroncast — unified dev tool CLI."""

import sys
import config

from lib.batch_flags import CommandDef
from pipeline.flow import AssetPipeline


cook_cmd = CommandDef("cook", "Cook/process game assets")
cook_cmd.group("tex",         ["--png", "--pvr", "--dxt", "--dt"])
cook_cmd.group("snd",         ["--adpcm", "--wav", "--ogg"])
cook_cmd.group("vid",         ["--roq"])
cook_cmd.group("bsp",         ["--info", "--extract", "--dump-extents"])
cook_cmd.group("bsplite",     ["--bsplite"])
cook_cmd.group("md2lite",     ["--md2lite"])
cook_cmd.group("md2stripped", ["--md2stripped"])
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
    "--wal", "--pcx", "--tga", "--bsp", "--md2", "--md2lite", "--ent", "--bsplite",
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
        from build.engine import cmd_dc
        cmd_dc(args)
    elif cmd == "pc":
        from build.engine import cmd_pc
        cmd_pc(args)
    elif cmd == "launcher":
        from build.engine import cmd_launcher
        cmd_launcher(args)
    elif cmd == "clean":
        from build.engine import cmd_clean
        cmd_clean(args)
    elif cmd == "build":
        from build.engine import cmd_build
        cmd_build(args)

    # ── Run commands ──
    elif cmd in ("runpc", "rundc", "shell"):
        from run.engine import cmd_runpc, cmd_rundc, cmd_shell
        handlers = {"runpc": cmd_runpc, "rundc": cmd_rundc, "shell": cmd_shell}
        handlers[cmd](args)

    # ── Asset commands ──
    elif cmd == "cook":
        _cmd_cook(args)
    elif cmd == "sync":
        _cmd_sync(args)
    elif cmd == "cdi":
        type_ = _flag_value(args, "--type")
        AssetPipeline.cdi({"type": type_ or "debug"})
    elif cmd == "strip":
        type_ = _flag_value(args, "--type")
        AssetPipeline.strip({"type": type_ or "debug", "keep_png": "--keep-png" in args})
    elif cmd == "unpack":
        flags = {"type": _flag_value(args, "--type") or "debug"}
        flags["full_md2"] = "--full-md2" in args
        flags["q2_n64"] = "--q2-n64" in args
        flags["chaingun"] = "--chaingun" in args
        AssetPipeline.unpack(flags)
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
        AssetPipeline.cook_atlas(f)
    elif "bsp" in groups:
        AssetPipeline.cook_bsp(rest)
    elif "bsplite" in groups:
        AssetPipeline.cook_bsplite(rest, remove=f.get("--remove", False))
    elif "md2lite" in groups:
        AssetPipeline.cook_md2lite(rest)
    elif "md2stripped" in groups:
        AssetPipeline.cook_md2stripped(rest)
    elif "blob" in groups:
        AssetPipeline.cook_blob()
    elif "tex" in groups:
        flags = {
            "png": f["--png"],
            "pvr": f["--pvr"],
            "dxt": f["--dxt"],
            "dt": f["--dt"],
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
        }
        AssetPipeline.cook_tex(flags)
    elif "snd" in groups:
        flags = {
            "adpcm": f["--adpcm"],
            "wav": f["--wav"],
            "ogg": f["--ogg"],
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
        }
        AssetPipeline.cook_snd(flags)
    elif "vid" in groups:
        flags = {"roq": f["--roq"], "name": f["--name"], "remove": f["--remove"], "force": f["--force"],
                 "jobs": int(f["--jobs"]) if f["--jobs"] else None}
        AssetPipeline.cook_vid(flags)
    elif not groups and not lower_case and not delete_unused:
        print()
        print(cook_cmd.help())
        sys.exit(1)

    if lower_case:
        AssetPipeline.lowercase_staging()

    if delete_unused:
        AssetPipeline.delete_unused(str(config.cfg.ASSETS_DIR))


def _cmd_sync(args: list[str]):
    from sync.engine import cmd_sync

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
