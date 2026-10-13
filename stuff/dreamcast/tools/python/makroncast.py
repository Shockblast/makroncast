#!/usr/bin/env python3
"""Makroncast - unified dev tool CLI."""

import sys
import config

from lib.batch_flags import CommandDef
from pipeline.flow import AssetPipeline


cook_cmd = CommandDef("cook", "Cook/process game assets")
cook_cmd.group("tex",         ["--png", "--pvr", "--dxt", "--dt"])
cook_cmd.group("snd",         ["--adpcm", "--wav", "--ogg"])
cook_cmd.group("vid",         ["--roq"])
cook_cmd.group("bsp",         ["--info", "--extract", "--dump-extents"])
cook_cmd.group("flare",       ["--flares"])
cook_cmd.group("mcbsp",       ["--mcbsp"])

cook_cmd.group("atlas",       ["--atlas"])
cook_cmd.group("other",       ["--lower-case", "--delete-unused"])
cook_cmd.flag("--jobs",       type="value", short="-j",   desc="Parallel workers")
cook_cmd.flag("--remove",     type="bool",                desc="Remove output instead of converting")
cook_cmd.flag("--force",      type="bool",                desc="Force reprocess")
cook_cmd.flag("--name",       type="value",               desc="Filter by name")

sync_cmd = CommandDef("sync", "Sync assets to mirror")
sync_cmd.group("sync_fmt", [
    "--wal", "--pcx", "--tga", "--bsp", "--flare", "--md2", "--ent", "--mcbsp",
    "--wav", "--ogg", "--cin",
    "--png", "--dxt", "--pvr", "--dt", "--adpcm", "--roq",
    "--atlas", "--core", "--cfg", "--bench", "--q2", "--blob-shadows",
])
sync_cmd.flag("--remove",    type="bool",  desc="Remove instead of copy")
sync_cmd.flag("--lowercase", type="bool",  desc="Lowercase all paths")


def main():
    if len(sys.argv) < 2 or sys.argv[1] in ("--help", "-h"):
        show_help()
        return

    cmd = sys.argv[1]
    args = sys.argv[2:]

    # ── Check commands ──
    if cmd == "lint":
        from lint.vectypes import cmd_lint
        cmd_lint(args)

    # ── Build commands ──
    elif cmd == "dc":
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
    elif cmd == "dedup":
        from cook.dedup import cmd_dedup
        flags = {"db": _flag_value(args, "--db"), "assets_dir": _flag_value(args, "--assets-dir"),
                 "json": "--json" in args, "apply": "--apply" in args}
        cmd_dedup(flags)
    elif cmd == "sync":
        _cmd_sync(args)
    elif cmd == "cdi":
        AssetPipeline.cdi({"minimal": "--minimal" in args,
                           "force": "--force" in args,
                           "update_bin": "--update-bin" in args})
    elif cmd == "strip":
        AssetPipeline.strip({"keep_png": "--keep-png" in args})
    elif cmd == "unpack":
        flags = {"full_md2": "--full-md2" in args,
                 "q2_n64": "--q2-n64" in args,
                 "chaingun": "--chaingun" in args}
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
    elif "flare" in groups:
        AssetPipeline.cook_flares(rest)
    elif "bsp" in groups:
        AssetPipeline.cook_bsp(rest)
    elif "mcbsp" in groups:
        flags = {
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
        }
        AssetPipeline.cook_mcbsp(flags)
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
        "lowercase": f["--lowercase"],
        "remove": f["--remove"],
        "q2": f["--q2"],
        "cfg": f["--cfg"],
        "bench": f["--bench"],
        "wal": f["--wal"],
        "pcx": f["--pcx"],
        "tga": f["--tga"],
        "bsp": f["--bsp"],
        "flare": f["--flare"],
        "ent": f["--ent"],
        "mcbsp": f["--mcbsp"],
        "md2": f["--md2"],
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
        "blob": f["--blob-shadows"],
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
    print("Check commands:")
    print("  lint         Audit SH-4 vector-macro operand types (short/int misuse)")
    print()
    print("Run commands:")
    print("  runpc, rundc, shell")
    print()
    print("Asset commands:")
    print("  cook         Convert/process game assets")
    print("  dedup        Texture dedup: analyze (default), --apply moves dupes to textures/common/")
    print("  sync         Sync assets to mirror")
    print("  cdi          Package CDI image (--minimal for quick-test disc, --force rebuilds the minimal tree, --update-bin refreshes only the binaries)")
    print("  strip        Strip debug assets")
    print("  unpack       Extract PAKs to staging")
    print()
    print("For detailed flag reference, use:  ./mkdc <command> --help")


if __name__ == "__main__":
    main()
