#!/usr/bin/env python3
"""Makroncast - unified dev tool CLI."""

import sys
import config

from lib.batch_flags import CommandDef
from pipeline.flow import AssetPipeline


cook_cmd = CommandDef("cook", "Cook/process game assets")
cook_cmd.group("tex",         ["--png", "--pvr", "--dxt"])
cook_cmd.group("snd",         ["--adpcm", "--wav", "--ogg"])
cook_cmd.group("vid",         ["--roq"])
cook_cmd.group("bsp",         ["--info", "--extract", "--dump-extents"])
cook_cmd.group("flare",       ["--flare", "--flares"])
cook_cmd.group("mcbsp",       ["--mcbsp"])
cook_cmd.group("fanstrip",    ["--fanstrip"])
cook_cmd.group("mcmd2",       ["--mcmd2"])
cook_cmd.group("glowmask",    ["--glowmask"])
cook_cmd.group("glowlist",    ["--glowlist"])
cook_cmd.group("spinner2",    ["--spinner2"])
cook_cmd.group("pak",         ["--pak"])

cook_cmd.group("atlas",       ["--atlas"])
cook_cmd.group("other",       ["--lower-case", "--delete-unused"])
cook_cmd.group("preset",      ["--dc", "--pc"])
cook_cmd.flag("--dc",         type="bool",                desc="Preset: full DC cook set (png+pvr+adpcm+roq+mcbsp+fanstrip+atlas+flare+glowmask+glowlist)")
cook_cmd.flag("--pc",         type="bool",                desc="Preset: PC cook set (dxt+fanstrip)")
cook_cmd.flag("--dry-run",    type="bool",                desc="List what would run, convert nothing")
cook_cmd.flag("--jobs",       type="value", short="-j",   desc="Parallel workers")
cook_cmd.flag("--remove",     type="bool",                desc="Remove output instead of converting")
cook_cmd.flag("--force",      type="bool",                desc="Force reprocess")
cook_cmd.flag("--name",       type="value",               desc="Filter by name")
cook_cmd.flag("--no-fuse",    type="bool",               desc="MCBSP: skip surface fusion (bake raw faces)")
cook_cmd.flag("--apply",      type="value",               desc="MCBSP: review JSON (veto faces / force groups)")
cook_cmd.flag("--out",        type="value",               desc="MCBSP: trial output path (single map, staging untouched)")
cook_cmd.flag("--import",     type="bool",                desc="Flare: BSP->JSON import (default: JSON->.flare compile)")
cook_cmd.flag("--pak-order",  type="value",               desc="PAK: MLOAD report used to order files (e.g. logs/MKLOAD00.TXT)")

sync_cmd = CommandDef("sync", "Sync assets to mirror")
sync_cmd.flag("--only", type="value", desc="Comma-separated groups: textures,pics,models,maps,audio,video,core,cfg,bench")
sync_cmd.flag("--mcmd2", type="bool", desc="Use cooked .mcmd2 models when present (default: MD2-only)")
sync_cmd.flag("--prune", type="bool", desc="Delete mirror files no longer belonging to the selected view/groups")
sync_cmd.flag("--prune-other", type="bool", desc="Also delete the other platform's asset formats (e.g. .dds on DC)")
sync_cmd.flag("--dry-run", type="bool", desc="List actions without writing")
sync_cmd.flag("--with-fusemap", type="bool", desc="Include .fusemap.json review sidecars (dev)", hidden=True)

cdi_cmd = CommandDef("cdi", "Package CDI image")
cdi_cmd.flag("--minimal",    type="bool",  desc="Quick-test disc from the minimal tree")
cdi_cmd.flag("--force",      type="bool",  desc="Rebuild the minimal tree")
cdi_cmd.flag("--update-bin", type="bool",  desc="Minimal tree only: refresh bins + boot files, repack")
cdi_cmd.flag("--dry-run", type="bool", desc="Plan only: assemble temp stage, print mkdcdisc args, pack nothing")
cdi_cmd.flag("--rend", type="value", desc="Boot renderer: pvr (default) or gldc (game ELF as 1ST_READ.BIN)")
cdi_cmd.flag("--snd", type="value", desc="Boot sound backend: config.mk SND_BACKEND (default aica), aldc or off")
cdi_cmd.flag("--mcmd2", type="bool", desc="Package MCMD2 models when present (default: MD2-only)")
cdi_cmd.flag("--release", type="bool",  desc="Release ELF (default: debug)")
cdi_cmd.flag("--sort-file", type="value", desc="mkdcdisc -S sort file (load-order placement, see loadreport.py --sort)")

strip_cmd = CommandDef("strip", "Strip debug assets")
strip_cmd.flag("--keep-png", type="bool", desc="Keep PNG sources")

unpack_cmd = CommandDef("unpack", "Extract PAKs to staging")

dedup_cmd = CommandDef("dedup", "Texture dedup: analyze (default), --apply moves dupes")
dedup_cmd.flag("--json",       type="bool",  desc="Machine-readable report")
dedup_cmd.flag("--db",         type="value", desc="Fingerprints DB path")
dedup_cmd.flag("--assets-dir", type="value", desc="Staging root override")
dedup_cmd.flag("--apply",      type="bool",  desc="Move dupes to textures/cmon/")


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
        from lint.guardrails import cmd_lint_guardrails
        cmd_lint_guardrails(args)
    elif cmd == "lint-guardrails":
        from lint.guardrails import cmd_lint_guardrails
        cmd_lint_guardrails(args)
    elif cmd == "lint-menu":
        from lint.menulint import cmd_lint_menu
        cmd_lint_menu(args)
    elif cmd == "lint-headers":
        from lint.headers import cmd_lint_headers
        cmd_lint_headers(args)
    elif cmd == "doctor":
        from doctor.engine import cmd_doctor
        cmd_doctor(args)
    elif cmd == "status":
        from status.engine import cmd_status
        cmd_status(args)
    elif cmd == "ci":
        from ci.engine import cmd_ci
        cmd_ci(args)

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
            print("  Texture dedup: analyze (default), --apply moves dupes to textures/cmon/")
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
        # NOTE: stray positionals are ignored for backwards compatibility.
        f = parsed.flags
        cmd_dedup({"db": f["--db"], "assets_dir": f["--assets-dir"],
                   "json": f["--json"], "apply": f["--apply"]})
    elif cmd == "sync":
        _cmd_sync(args)
    elif cmd == "cdi":
        if args and args[0] in ("--help", "-h"):
            print("Usage: ./mkdc cdi [--minimal] [--force] [--update-bin] [--rend pvr|gldc] [--snd aica|aldc|off] [--mcmd2] [--release]")
            print("  Package a direct-boot CDI from sources (game ELF as 1ST_READ.BIN).")
            print("  --mcmd2 packages .mcmd2 models (requires a --mcmd2 build for runtime support); default MD2-only.")
            print()
            print("Examples:")
            print("  ./mkdc cdi                          Full direct-boot disc (pvr+aica debug)")
            print("  ./mkdc cdi --release                Full direct-boot disc (pvr+aica release)")
            print("  ./mkdc cdi --rend gldc --snd aldc   Full disc, GLdc + ALDC fallback")
            print("  ./mkdc cdi --mcmd2                  Full disc with MCMD2 models")
            print("  ./mkdc cdi --minimal                Quick-test disc (reuse tree)")
            print("  ./mkdc cdi --minimal --force        Rebuild minimal tree, repack")
            print("  ./mkdc cdi --minimal --update-bin   Refresh minimal tree bins/boot, repack")
            print()
            print("  --update-bin implies --minimal (minimal tree only; full disc needs plain ./mkdc cdi).")
            return
        parsed = cdi_cmd.parse(args)
        if not parsed.ok:
            for e in parsed.errors:
                print(f"Error: {e}")
            print()
            print(cdi_cmd.help())
            sys.exit(1)
        # NOTE: stray positionals are ignored for backwards compatibility.
        f = parsed.flags
        AssetPipeline.cdi({"minimal": f["--minimal"],
                           "force": f["--force"],
                           "update_bin": f["--update-bin"],
                           "dry_run": f["--dry-run"],
                           "rend": f["--rend"],
                           "snd": f["--snd"],
                           "mcmd2": f["--mcmd2"],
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
        # NOTE: stray positionals are ignored for backwards compatibility.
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
        # NOTE: stray positionals are ignored for backwards compatibility.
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
        print("  ./mkdc cook --fanstrip               Rewrite MD2 glcmd fans -> strips")
        print("  ./mkdc cook --mcmd2 --force --name male   Re-bake one model family (MCMD2)")
        print("  ./mkdc cook --glowmask                 Bake glow-triangle masks")
        print("  ./mkdc cook --glowlist                 Bake glow/glowmask allowlist (textures/glow.list)")
        print("  ./mkdc cook --roq                   All cinematics")
        print("  ./mkdc cook --pak                   Pack DC runtime baseq2 assets into pak0.pak")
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

    if (not groups and not f.get("--lower-case")
            and not f.get("--delete-unused") and not f.get("--dry-run")):
        print()
        print(cook_cmd.help())
        sys.exit(1)

    # Stage all curated q2stuff inputs (textures/models/JSON/pk3) before
    # any cook group so atlas and texture conversion see them.
    from cook.q2stuff import stage_q2stuff
    stage_q2stuff(dry_run=bool(f.get("--dry-run", False)),
                  force=bool(f.get("--force", False)))

    if f.get("--dry-run"):
        plan = sorted(g for g in
                      ("atlas", "flare", "bsp", "mcbsp", "fanstrip", "mcmd2", "glowmask", "glowlist", "spinner2", "tex", "snd", "vid", "pak")
                      if g in groups)
        detail = {"tex": "(png={}, pvr={}, dxt={})".format(
                      f["--png"], f["--pvr"], f["--dxt"]),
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

    # every active group runs (e.g. cook --png --adpcm cooks both).
    # Order: spinner2 before atlas (its icon must be in staging pics for the
    # atlas packer), atlas before tex (generated atlas PNGs get converted).
    if "spinner2" in groups:
        flags = {
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
            "dry_run": f.get("--dry-run", False),
        }
        AssetPipeline.cook_spinner2(flags)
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
    if "fanstrip" in groups:
        flags = {
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
        }
        AssetPipeline.cook_fanstrip(flags)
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
    if "tex" in groups:
        flags = {
            "png": f["--png"],
            "pvr": f["--pvr"],
            "dxt": f["--dxt"],
            "jobs": int(f["--jobs"]) if f["--jobs"] else None,
            "remove": f["--remove"],
            "force": f["--force"],
        }
        AssetPipeline.cook_tex(flags)
    if "glowlist" in groups:
        # After tex + glowmask: the allowlist only includes glows with a
        # cooked .pvr/.dds artifact plus baked .glowmask sidecars, so dead
        # q2stuff source PNGs (deduped/excluded) are not listed.
        AssetPipeline.cook_glowlist({
            "remove": f["--remove"],
            "force": f["--force"],
            "name": f["--name"],
        })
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
    if "pak" in groups:
        AssetPipeline.cook_pak({
            "remove": f["--remove"],
            "dry_run": f.get("--dry-run", False),
            "order": f.get("--pak-order"),
        })

    if lower_case:
        AssetPipeline.lowercase_staging()

    if delete_unused:
        AssetPipeline.delete_unused(str(config.cfg.ASSETS_DIR))


def _apply_cook_preset(f: dict, groups: set) -> None:
    """--dc/--pc expand to fine flags. Presets only turn things ON,
    so they compose with explicit flags (and --remove/--force/--jobs).
    --dc includes the atlas (UI atlas) and flare groups (JSON -> .flare
    compile; import stays explicit via --import)."""
    if f.get("--dc"):
        for k in ("--png", "--pvr", "--adpcm", "--roq"):
            f[k] = True
        groups.update({"atlas", "tex", "snd", "vid", "mcbsp", "flare",
                       "glowmask", "glowlist", "fanstrip"})
    if f.get("--pc"):
        f["--dxt"] = True
        groups.update({"tex", "fanstrip"})


def _sync_help():
    from sync.views import SYNC_GROUPS
    print("Sync cooked assets from staging to the run mirror (or a stage).")
    print()
    print("Usage: ./mkdc sync [dc|pc] [options]")
    print()
    print("Views:")
    print("  dc    (default) DC run mirror: pvr, md2 (mcmd2 with --mcmd2), adpcm, roq,")
    print("        mcbsp/bsp fallback, compiled flares, atlas pics, core/cfg/bench")
    print("  pc    PC run mirror: dds, same model/map selection, wav+ogg+adpcm music, roq,")
    print("        compiled flares + curated JSON for the editor, atlas pics")
    print()
    print("Options:")
    print("  --only GROUPS   Comma-separated subset of: " + ",".join(SYNC_GROUPS))
    print("  --mcmd2         Select .mcmd2 models when present (default: MD2-only)")
    print("  --prune         Delete mirror files no longer belonging to the view/groups")
    print("  --prune-other   Also delete the other platform's formats (.dds on DC, .pvr on PC)")
    print("  --dry-run       Show the plan without writing")
    print()
    print("Examples:")
    print("  ./mkdc sync                     Sync full DC mirror (incremental)")
    print("  ./mkdc sync --prune             Sync + clean stale loose pics/JSON/etc")
    print("  ./mkdc sync --prune-other       Same + remove PC .dds/.wav/.ogg (DC-only mirror)")
    print("  ./mkdc sync pc                  Sync full PC mirror")
    print("  ./mkdc sync --only audio        Re-sync DC audio after cook --adpcm")
    print("  ./mkdc sync --only maps,models  Re-sync maps+models only")
    print("  ./mkdc sync --prune --dry-run   Preview copy + prune plan")


def _cmd_sync(args: list[str]):
    if len(args) == 1 and args[0] in ("--help", "-h"):
        _sync_help()
        return

    from sync.engine import cmd_sync
    from sync.views import DEFAULT_VIEW

    parsed = sync_cmd.parse(args)
    if not parsed.ok:
        for e in parsed.errors:
            print(f"Error: {e}")
        print()
        _sync_help()
        sys.exit(1)

    f = parsed.flags
    rest = list(parsed.rest)
    view = DEFAULT_VIEW
    if rest:
        tok = rest[0].lower()
        if tok in ("dc", "pc"):
            view = tok
            rest = rest[1:]
        else:
            print(f"Error: unknown sync view '{rest[0]}' (expected: dc or pc)")
            sys.exit(1)
    if rest:
        print(f"Error: unexpected argument '{rest[0]}'")
        sys.exit(1)

    cmd_sync({
        "view": view,
        "only": f.get("--only"),
        "dry_run": bool(f.get("--dry-run", False)),
        "prune": bool(f.get("--prune", False)),
        "prune_other": bool(f.get("--prune-other", False)),
        "fusemap_json": bool(f.get("--with-fusemap", False)),
        "mcmd2": bool(f.get("--mcmd2", False)),
    })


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
    print("  dc, pc, clean")
    print()
    print("Check commands:")
    print("  lint, lint-guardrails, lint-menu, lint-headers, doctor, status, ci")
    print()
    print("Run commands:")
    print("  runpc, rundc, shell")
    print()
    print("Asset commands:")
    print("  cook, dedup, sync, cdi, strip, unpack")
    print()
    print("Recipes:")
    print("  cook DC assets ... ./mkdc cook --dc")
    print("  DC release ....... ./mkdc dc --release && ./mkdc sync && ./mkdc cdi --release")
    print("  quick test ....... ./mkdc dc && ./mkdc rundc --minimal")
    print("  re-cook audio .... ./mkdc cook --adpcm && ./mkdc sync --only audio")
    print("  clean PC mirror .. ./mkdc sync --prune-other (see sync --help)")
    print("  inspect .......... ./mkdc status / ./mkdc doctor")
    print()
    print("For detailed flag reference, use:  ./mkdc <command> --help")


if __name__ == "__main__":
    main()
