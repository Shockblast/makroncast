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
cook_cmd.group("flare",       ["--flare", "--flares"])
cook_cmd.group("mcbsp",       ["--mcbsp"])
cook_cmd.group("mcmd2",       ["--mcmd2"])
cook_cmd.group("glowmask",    ["--glowmask"])
cook_cmd.group("glowlist",    ["--glowlist"])
cook_cmd.group("spinner2",    ["--spinner2"])

cook_cmd.group("atlas",       ["--atlas"])
cook_cmd.group("other",       ["--lower-case", "--delete-unused"])
cook_cmd.group("preset",      ["--dc", "--pc"])
cook_cmd.flag("--dc",         type="bool",                desc="Preset: full DC cook set (png+pvr+adpcm+roq+mcbsp)")
cook_cmd.flag("--pc",         type="bool",                desc="Preset: PC cook set (dxt)")
cook_cmd.flag("--dry-run",    type="bool",                desc="List what would run, convert nothing")
cook_cmd.flag("--jobs",       type="value", short="-j",   desc="Parallel workers")
cook_cmd.flag("--remove",     type="bool",                desc="Remove output instead of converting")
cook_cmd.flag("--force",      type="bool",                desc="Force reprocess")
cook_cmd.flag("--name",       type="value",               desc="Filter by name")
cook_cmd.flag("--no-fuse",    type="bool",               desc="MCBSP: skip surface fusion (bake raw faces)")
cook_cmd.flag("--apply",      type="value",               desc="MCBSP: review JSON (veto faces / force groups)")
cook_cmd.flag("--out",        type="value",               desc="MCBSP: trial output path (single map, staging untouched)")
cook_cmd.flag("--import",     type="bool",                desc="Flare: BSP->JSON import (default: JSON->.flare compile)")

sync_cmd = CommandDef("sync", "Sync assets to mirror")
sync_cmd.group("sync_fmt", [
    "--wal", "--pcx", "--tga", "--bsp", "--flare", "--flares", "--md2", "--mcmd2", "--sp2", "--ent", "--mcbsp",
    "--wav", "--ogg", "--cin",
    "--png", "--dxt", "--pvr", "--dt", "--adpcm", "--roq",
    "--atlas", "--core", "--cfg", "--bench", "--q2", "--blob-shadows",
])
sync_cmd.flag("--remove",    type="bool",  desc="Remove instead of copy")
sync_cmd.flag("--lowercase", type="bool",  desc="Lowercase all paths")
sync_cmd.group("preset", ["--dc", "--pc"])
sync_cmd.flag("--dc", type="bool", desc="Preset: DC mirror view (pvr+md2+mcmd2+sp2+adpcm+roq+mcbsp+ent+core+cfg+blob+bench)")
sync_cmd.flag("--pc", type="bool", desc="Preset: PC mirror view (dxt+wav+ogg+md2+mcmd2+sp2+bsp+core+cfg+bench)")
sync_cmd.flag("--dry-run", type="bool", desc="List actions without writing")

cdi_cmd = CommandDef("cdi", "Package CDI image")
cdi_cmd.flag("--minimal",    type="bool",  desc="Quick-test disc from the minimal tree")
cdi_cmd.flag("--force",      type="bool",  desc="Rebuild the minimal tree")
cdi_cmd.flag("--update-bin", type="bool",  desc="Refresh bins + boot files, repack")
cdi_cmd.flag("--dry-run", type="bool", desc="Plan only: assemble temp stage, print mkdcdisc args, pack nothing")
cdi_cmd.flag("--rend", type="value", desc="Boot renderer: pvr (default) or gldc (game ELF as 1ST_READ.BIN)")
cdi_cmd.flag("--snd", type="value", desc="Boot sound backend: config.mk SND_BACKEND (default aica), aldc or off")
cdi_cmd.flag("--release", type="bool",  desc="Release ELF (default: debug)")
cdi_cmd.flag("--sort-file", type="value", desc="mkdcdisc -S sort file (load-order placement, see loadreport.py --sort)")

strip_cmd = CommandDef("strip", "Strip debug assets")
strip_cmd.flag("--keep-png", type="bool", desc="Keep PNG sources")

unpack_cmd = CommandDef("unpack", "Extract PAKs to staging")

dedup_cmd = CommandDef("dedup", "Texture dedup: analyze (default), --apply moves dupes")
dedup_cmd.flag("--json",       type="bool",  desc="Machine-readable report")
dedup_cmd.flag("--db",         type="value", desc="Fingerprints DB path")
dedup_cmd.flag("--assets-dir", type="value", desc="Staging root override")
dedup_cmd.flag("--apply",      type="bool",  desc="Move dupes to textures/common/")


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
    elif cmd == "lint-menu":
        from lint.menulint import cmd_lint_menu
        cmd_lint_menu(args)
    elif cmd == "doctor":
        from doctor.engine import cmd_doctor
        cmd_doctor(args)
    elif cmd == "status":
        from status.engine import cmd_status
        cmd_status(args)

    # ── Build commands ──
    elif cmd == "dc":
        from build.engine import cmd_dc
        cmd_dc(args)
    elif cmd == "pc":
        from build.engine import cmd_pc
        cmd_pc(args)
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
        if args and args[0] in ("--help", "-h"):
            print("Usage: ./mkdc dedup [--json] [--db PATH] [--apply]")
            print("  Texture dedup: analyze (default), --apply moves dupes to textures/common/")
            print()
            print("Examples:")
            print("  ./mkdc dedup")
            print("  ./mkdc dedup --apply")
            return
        from cook.dedup import cmd_dedup
        parsed = dedup_cmd.parse(args)
        if not parsed.ok:
            for e in parsed.errors:
                print(f"Error: {e}")
            print()
            print(dedup_cmd.help())
            sys.exit(1)
        # NOTE: stray positionals ignored (legacy leniency, same as before M4.3).
        f = parsed.flags
        cmd_dedup({"db": f["--db"], "assets_dir": f["--assets-dir"],
                   "json": f["--json"], "apply": f["--apply"]})
    elif cmd == "sync":
        _cmd_sync(args)
    elif cmd == "cdi":
        if args and args[0] in ("--help", "-h"):
            print("Usage: ./mkdc cdi [--minimal] [--force] [--update-bin] [--rend pvr|gldc] [--snd aica|aldc|off] [--release]")
            print("  Package a direct-boot CDI from sources (game ELF as 1ST_READ.BIN).")
            print()
            print("Examples:")
            print("  ./mkdc cdi                          Full direct-boot disc (pvr+aica debug)")
            print("  ./mkdc cdi --release                Full direct-boot disc (pvr+aica release)")
            print("  ./mkdc cdi --rend gldc --snd aldc   Full disc, GLdc + ALDC fallback")
            print("  ./mkdc cdi --minimal                Quick-test disc (reuse tree)")
            print("  ./mkdc cdi --minimal --force        Rebuild minimal tree, repack")
            print("  ./mkdc cdi --update-bin             Refresh bins + boot files, repack")
            return
        parsed = cdi_cmd.parse(args)
        if not parsed.ok:
            for e in parsed.errors:
                print(f"Error: {e}")
            print()
            print(cdi_cmd.help())
            sys.exit(1)
        # NOTE: stray positionals ignored (legacy leniency, same as before M4.3).
        f = parsed.flags
        AssetPipeline.cdi({"minimal": f["--minimal"],
                           "force": f["--force"],
                           "update_bin": f["--update-bin"],
                           "dry_run": f["--dry-run"],
                           "rend": f["--rend"],
                           "snd": f["--snd"],
                           "release": f["--release"],
                           "sort_file": f["--sort-file"]})
    elif cmd == "strip":
        if args and args[0] in ("--help", "-h"):
            print("Usage: ./mkdc strip [--keep-png]")
            print("  Strip debug-heavy assets from the mirror.")
            print()
            print("Examples:")
            print("  ./mkdc strip")
            print("  ./mkdc strip --keep-png")
            return
        parsed = strip_cmd.parse(args)
        if not parsed.ok:
            for e in parsed.errors:
                print(f"Error: {e}")
            print()
            print(strip_cmd.help())
            sys.exit(1)
        # NOTE: stray positionals ignored (legacy leniency, same as before M4.3).
        AssetPipeline.strip({"keep_png": parsed.flags["--keep-png"]})
    elif cmd == "unpack":
        if args and args[0] in ("--help", "-h"):
            print("Usage: ./mkdc unpack")
            print("  Extract PAKs to staging.")
            return
        parsed = unpack_cmd.parse(args)
        if not parsed.ok:
            for e in parsed.errors:
                print(f"Error: {e}")
            print()
            print(unpack_cmd.help())
            sys.exit(1)
        # NOTE: stray positionals ignored (legacy leniency, same as before M4.3).
        AssetPipeline.unpack({})
    else:
        print(f"Error: unknown command '{cmd}'")
        show_help()
        sys.exit(1)


def _cmd_cook(args: list[str]):
    if len(args) == 1 and args[0] in ("--help", "-h"):
        print(cook_cmd.help())
        print("Examples:")
        print("  ./mkdc cook --png --pvr             All UI/world textures (DC)")
        print("  ./mkdc cook --adpcm                 All audio (DC)")
        print("  ./mkdc cook --flares                Compile curated flare JSONs -> maps/*.flare")
        print("  ./mkdc cook --flares --import       Rebuild curated JSONs from staging BSPs")
        print("  ./mkdc cook --mcbsp --force --name base1   Re-bake one map")
        print("  ./mkdc cook --mcmd2 --force --name male   Re-bake one model family")
        print("  ./mkdc cook --glowmask                 Bake glow-triangle masks")
        print("  ./mkdc cook --glowlist                 Bake glow allowlist (textures/glow.list)")
        print("  ./mkdc cook --roq                   All cinematics")
        return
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

    _apply_cook_preset(f, groups)

    if f.get("--dry-run"):
        plan = sorted(g for g in
                      ("atlas", "flare", "bsp", "mcbsp", "mcmd2", "glowmask", "glowlist", "spinner2", "tex", "snd", "vid")
                      if g in groups)
        detail = {"tex": "(png={}, pvr={}, dxt={}, dt={})".format(
                      f["--png"], f["--pvr"], f["--dxt"], f["--dt"]),
                  "snd": "(adpcm={}, wav={}, ogg={})".format(
                      f["--adpcm"], f["--wav"], f["--ogg"]),
                  "vid": "(roq={})".format(f["--roq"]),
                  "flare": "(import={}, name={})".format(f["--import"], f["--name"]),
                  "mcbsp": "(name={}, force={})".format(f["--name"], f["--force"]),
                  "mcmd2": "(name={}, force={})".format(f["--name"], f["--force"]),
                  "glowmask": "(name={}, force={})".format(f["--name"], f["--force"]),
                  "glowlist": "(name={}, force={})".format(f["--name"], f["--force"]),
                  "spinner2": "(force={})".format(f["--force"])}
        print("[DRY-RUN] would cook groups: " +
              (", ".join(f"{g} {detail.get(g, '')}".rstrip() for g in plan)
               or "(none)"))
        if f.get("--lower-case"):
            print("[DRY-RUN] would lowercase staging")
        if f.get("--delete-unused"):
            print("[DRY-RUN] would delete unused assets from staging")
        return

    lower_case = f.get("--lower-case", False)
    delete_unused = f.get("--delete-unused", False)

    # M4.4: every active group runs (e.g. cook --png --adpcm cooks both).
    # Order preserved from the old elif chain.
    if "atlas" in groups:
        AssetPipeline.cook_atlas(f)
    if "flare" in groups:
        AssetPipeline.cook_flares({
            "import": f.get("--import"),
            "name": f.get("--name"),
            "force": f.get("--force"),
        })
    if "bsp" in groups:
        AssetPipeline.cook_bsp(rest)
    if "mcbsp" in groups:
        flags = {
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
            "fuse": not f.get("--no-fuse"),
            "apply": f.get("--apply"),
            "out": f.get("--out"),
        }
        AssetPipeline.cook_mcbsp(flags)
    if "mcmd2" in groups:
        flags = {
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
        }
        AssetPipeline.cook_mcmd2(flags)
    if "glowmask" in groups:
        flags = {
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
        }
        AssetPipeline.cook_glowmask(flags)
    if "glowlist" in groups:
        AssetPipeline.cook_glowlist({
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
        })
    if "spinner2" in groups:
        flags = {
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
            "dry_run": f.get("--dry-run", False),
        }
        AssetPipeline.cook_spinner2(flags)
    if "tex" in groups:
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
    if "snd" in groups:
        flags = {
            "adpcm": f["--adpcm"],
            "wav": f["--wav"],
            "ogg": f["--ogg"],
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
        }
        AssetPipeline.cook_snd(flags)
    if "vid" in groups:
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


def _apply_cook_preset(f: dict, groups: set) -> None:
    """M5.1: --dc/--pc expand to fine flags. Presets only turn things ON,
    so they compose with explicit flags (and --remove/--force/--jobs).
    --dc includes the flare group (JSON -> .flare compile; import stays
    explicit via --import)."""
    if f.get("--dc"):
        for k in ("--png", "--pvr", "--adpcm", "--roq"):
            f[k] = True
        groups.update({"tex", "snd", "vid", "mcbsp", "flare", "glowlist"})
    if f.get("--pc"):
        f["--dxt"] = True
        groups.add("tex")


def _apply_sync_preset(f: dict) -> None:
    """M5.1: mirror-view presets. --dc deliberately omits raw --bsp
    (regular maps ship as .mcbsp; bench test maps come via --bench)."""
    f["--lowercase"] = True
    if f.get("--dc"):
        for k in ("pvr", "md2", "mcmd2", "sp2", "adpcm", "roq", "mcbsp", "ent", "flare",
                  "core", "cfg", "blob", "bench"):
            f[f"--{k}"] = True
    if f.get("--pc"):
        for k in ("dxt", "wav", "ogg", "md2", "mcmd2", "sp2", "bsp", "core", "cfg", "bench"):
            f[f"--{k}"] = True


def _cmd_sync(args: list[str]):
    if len(args) == 1 and args[0] in ("--help", "-h"):
        print(sync_cmd.help())
        print("Examples:")
        print("  ./mkdc sync --dc                    Full DC mirror view (preset)")
        print("  ./mkdc sync --pvr --adpcm --roq --mcbsp --flare --core --cfg   DC view (manual)")
        print("  ./mkdc sync --flare                 Flare binaries + curated JSONs")
        print("  ./mkdc sync --core --cfg          Engine files + menus")
        print("  ./mkdc sync --mcbsp               Pre-parsed maps only")
        print("  ./mkdc sync --mcmd2               Compressed models only")
        return
    from sync.engine import cmd_sync

    parsed = sync_cmd.parse(args)
    if not parsed.ok:
        for e in parsed.errors:
            print(f"Error: {e}")
        print()
        print(sync_cmd.help())
        sys.exit(1)

    f = parsed.flags
    _apply_sync_preset(f)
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
        "flare": f["--flare"] or f["--flares"],
        "ent": f["--ent"],
        "mcbsp": f["--mcbsp"],
        "md2": f["--md2"],
        "mcmd2": f["--mcmd2"],
        "sp2": f["--sp2"],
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
        "dry_run": f["--dry-run"],
    }

    cmd_sync(flags)


def show_help():
    print("Makroncast Dev Tool")
    print("====================")
    print("Usage: ./mkdc <command> [options]")
    print()
    print("Pipeline (unpack -> cook -> sync -> cdi -> run):")
    print("  unpack  PAKs -> staging (gamedata/assets)")
    print("  cook    staging -> staging (converted formats)")
    print("  sync    staging -> mirror (gamedata/quake2, run dir)")
    print("  cdi     sources -> disc image (release/*.cdi)")
    print("  runpc/rundc  launch from mirror (or minimal tree)")
    print()
    print("Build commands:")
    print("  dc, pc, clean, build")
    print()
    print("Check commands:")
    print("  lint, lint-menu, doctor, status")
    print()
    print("Run commands:")
    print("  runpc, rundc, shell")
    print()
    print("Asset commands:")
    print("  cook, dedup, sync, cdi, strip, unpack")
    print()
    print("Recipes:")
    print("  fresh DC disc .... ./mkdc build --release  (bins+assets+cdi)")
    print("  quick test ....... ./mkdc dc && ./mkdc rundc --minimal")
    print("  re-cook audio .... ./mkdc cook --adpcm && ./mkdc sync --adpcm")
    print("  inspect .......... ./mkdc status / ./mkdc doctor")
    print()
    print("For detailed flag reference, use:  ./mkdc <command> --help")


if __name__ == "__main__":
    main()
