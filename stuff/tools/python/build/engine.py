import shutil
import sys
from pathlib import Path

from config import cfg, enter_container
from lib import naming
from lib.batch_flags import CommandDef
from lib.mkconfig import default_snd, default_q2save


def _q2save_opt(explicit: bool) -> str:
    """Resolve USE_CLASSIC_SAVES for the make CLI.

    Explicit --with-q2save wins; otherwise honor config.mk so a local
    `USE_CLASSIC_SAVES := yes` keeps working; unset means VMU-only."""
    if explicit:
        return "yes"
    return "yes" if default_q2save(cfg.PROJECT_ROOT) else "no"


def _build_cmd(name: str, desc: str, rend_options: tuple, snd_options: tuple = ()) -> CommandDef:
    """Shared parse spec for dc/pc/build (one parser, not three loops)."""
    cmd = CommandDef(name, desc)
    cmd.flag("--release", type="bool", desc="Release binary (default: debug)")
    cmd.flag("--debug", type="bool", desc="Debug binary (default)")
    cmd.flag("--rend", type="value", desc=f"Renderer ({'/'.join(rend_options)})")
    cmd.flag("--arch", type="value", desc="PC arch 32|64 (pc only)")
    cmd.flag("--with-q2save", type="bool", desc="Classic Q2 saves (.sav): opt-in legacy system (default: VMU-only)")
    cmd.flag("--mcmd2", type="bool", desc="Include MCMD2 compressed-model support (default: MD2-only)")
    if snd_options:
        cmd.flag("--snd", type="value", desc=f"Sound backend ({'/'.join(snd_options)}, DC only)")
    return cmd


_DC_CMD = _build_cmd("dc", "Compile Dreamcast binaries", ("gldc", "pvr"), ("off", "aldc", "aica"))
_PC_CMD = _build_cmd("pc", "Compile PC binaries", ("gl",))
_PC_CMD.flag("--editor", type="bool", desc="Flare editor build (src/editor/, PC-only)")
_BUILD_CMD = _build_cmd("build", "Full Dreamcast build", ("gldc", "pvr"), ("off", "aldc", "aica"))

_CLEAN_CMD = CommandDef("clean", "Remove build artifacts")
for _f, _d in (("--debug", "Debug objects, keep release objects"),
               ("--release", "Release objects, keep debug objects"),
               ("--compiled", "Compiled binaries from mirror, keep assets"),
               ("--assets", "Asset staging + quake2 mirror, keep compiled binaries"),
               ("--all", "Everything (default)")):
    _CLEAN_CMD.flag(_f, type="bool", desc=_d)


def _parse_common(args: list[str], spec: CommandDef, allowed_rend, allowed_snd=()) -> dict:
    """Parse build-style flags. Same strictness as the old hand loop:
    unknown --flags AND stray positionals are errors."""
    parsed = spec.parse(args)
    if not parsed.ok:
        for e in parsed.errors:
            print(f"Error: {e}")
        print()
        print(spec.help())
        sys.exit(1)
    if parsed.rest:
        print(f"Error: unknown argument '{parsed.rest[0]}'")
        sys.exit(1)

    f = parsed.flags
    flags = {"type": "debug", "rend": None, "snd": None, "arch": 64, "editor": False, "q2save": False, "mcmd2": False}
    if f.get("--release"):
        flags["type"] = "release"
    if f.get("--rend") is not None:
        flags["rend"] = f["--rend"]
        if flags["rend"] not in allowed_rend:
            print(f"Error: --rend must be {'/'.join(allowed_rend)}, got '{flags['rend']}'")
            sys.exit(1)
    if f.get("--snd") is not None:
        flags["snd"] = f["--snd"]
        if flags["snd"] not in allowed_snd:
            print(f"Error: --snd must be {'/'.join(allowed_snd)}, got '{flags['snd']}'")
            sys.exit(1)
    if f.get("--arch") is not None:
        try:
            flags["arch"] = int(f["--arch"])
        except ValueError:
            print(f"Error: --arch must be 32 or 64, got '{f['--arch']}'")
            sys.exit(1)
        if flags["arch"] not in (32, 64):
            print("Error: --arch must be 32 or 64")
            sys.exit(1)
    if f.get("--editor"):
        flags["editor"] = True
    if f.get("--with-q2save"):
        flags["q2save"] = True
    if f.get("--mcmd2"):
        flags["mcmd2"] = True
    return flags


def _make(platform: str, target: str, extra: str = ""):
    extra = f" {extra}" if extra else ""
    enter_container(f"make PLATFORM={platform}{extra} {target} -j$(nproc)")


def _sync_dc_binaries(out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    # Matrix from lib/naming (both renderers x aldc+aica+off x both modes);
    # only existing build outputs are copied. aldc keeps suffix-less names.
    for rend, snd, variant in naming.dc_matrix(naming.RENDS, naming.SNDS, ("debug", "release")):
        name = naming.dc_bin(rend, snd, variant)
        src = cfg.BUILD_DIR / name
        dst = out_dir / name
        if src.exists():
            shutil.copy2(src, dst)
            print(f"  [BIN] {src.name} -> {dst.name}")


def _sync_pc_binaries(arch: int, out_dir: Path):
    base = cfg.pc_bin_base(arch)
    out_dir.mkdir(parents=True, exist_ok=True)
    for variant in ("debug", "release"):
        suffix = f"_{variant}"
        src = cfg.BUILD_DIR / f"{base}_gl{suffix}"
        dst = out_dir / f"{base}_gl{suffix}"
        if src.exists():
            shutil.copy2(src, dst)
            print(f"  [BIN] {src.name} -> {dst.name}")


# ── commands ──

def cmd_dc(args: list[str]):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc dc [--release] [--rend gldc|pvr] [--snd off|aldc|aica] [--mcmd2] [--with-q2save]")
        print("  Compile Dreamcast binaries -> quake2/ (pvr + config.mk SND_BACKEND, default aica).")
        print("  VMU-only by default; --with-q2save adds classic .sav support; --mcmd2 adds MCMD2 model support.")
        print()
        print("Examples:")
        print("  ./mkdc dc")
        print("  ./mkdc dc --release")
        print("  ./mkdc dc --rend gldc --snd aldc")
        print("  ./mkdc dc --mcmd2              (MCMD2-capable engine)")
        return
    flags = _parse_common(args, _DC_CMD, ("gldc", "pvr"), ("off", "aldc", "aica"))
    # Sin --snd se honra config.mk (SND_BACKEND); el default del Makefile
    # es aica nativo. --rend/--snd explícitos compilan solo esa variante.
    rends = ("pvr",) if flags["rend"] is None else (flags["rend"],)
    snds = (default_snd(cfg.PROJECT_ROOT),) if flags["snd"] is None else (flags["snd"],)
    for rend in rends:
        rend_targets = {
            ("debug", "gldc"): ("debug.gl",),
            ("release", "gldc"): ("gl",),
            ("debug", "pvr"): ("debug.pvr",),
            ("release", "pvr"): ("pvr",),
        }.get((flags["type"], rend))
        if rend_targets is None:
            print("Error: invalid combination of flags")
            sys.exit(1)
        for make_target in rend_targets:
            for snd in snds:
                extra = (f"SND_BACKEND={snd} USE_CLASSIC_SAVES={_q2save_opt(flags['q2save'])}"
                         + (" MCMD2=1" if flags["mcmd2"] else ""))
                _make("dreamcast", make_target, extra)
    _sync_dc_binaries(cfg.QUAKE2_DIR)


def cmd_pc(args: list[str]):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc pc [--release] [--rend gl] [--arch 32|64] [--editor] [--mcmd2] [--with-q2save]")
        print("  Compile PC binaries -> quake2/ (64-bit debug by default, VMU-only by default).")
        print("  --with-q2save compiles classic .sav support (F5/F9); --mcmd2 adds MCMD2 model support.")
        print()
        print("Examples:")
        print("  ./mkdc pc")
        print("  ./mkdc pc --release --arch 32")
        print("  ./mkdc pc --arch 32 --with-q2save   (PC with classic saves)")
        print("  ./mkdc pc --editor --arch 32   (flare editor build)")
        print("  ./mkdc pc --mcmd2              (MCMD2-capable engine)")
        return
    flags = _parse_common(args, _PC_CMD, ("gl",))
    make_targets = {
        ("debug", None): "pc.debug.gl",
        ("release", None): "pc.gl",
        ("debug", "gl"): "pc.debug.gl",
        ("release", "gl"): "pc.gl",
    }.get((flags["type"], flags["rend"]))
    if make_targets is None:
        print("Error: invalid combination of flags")
        sys.exit(1)

    extra = f"PC_ARCH={flags['arch']}"
    if flags["editor"]:
        extra += " EDITOR=1"
    if flags["mcmd2"]:
        extra += " MCMD2=1"
    # PC has no --snd flag: honor config.mk (aica is Dreamcast-only, so it
    # falls back to the legacy desktop-OpenAL aldc, as before).
    pc_snd = default_snd(cfg.PROJECT_ROOT)
    if pc_snd == "aica":
        pc_snd = "aldc"
    extra += f" SND_BACKEND={pc_snd}"
    extra += f" USE_CLASSIC_SAVES={_q2save_opt(flags['q2save'])}"
    if flags["arch"]:
        _make("pc", f"{extra} {make_targets}")
    else:
        _make("pc", make_targets)

    _sync_pc_binaries(flags["arch"], cfg.QUAKE2_DIR)


def cmd_clean(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc clean [flags]")
        print("  --debug          Debug objects, keep release objects")
        print("  --release        Release objects, keep debug objects")
        print("  --compiled       Compiled binaries from mirror, keep assets")
        print("  --assets         Asset staging + quake2 mirror, keep compiled binaries")
        print("  --all            Everything (default)")
        print()
        print("Examples:")
        print("  ./mkdc clean --debug")
        print("  ./mkdc clean --assets")
        return

    parsed = _CLEAN_CMD.parse(args)
    if not parsed.ok:
        for e in parsed.errors:
            print(f"Error: {e}")
        print()
        print(_CLEAN_CMD.help())
        sys.exit(1)
    if parsed.rest:
        print(f"Error: unknown argument '{parsed.rest[0]}'")
        sys.exit(1)
    f = parsed.flags

    clean_debug = f["--debug"] or f["--all"]
    clean_release = f["--release"] or f["--all"]
    clean_compiled = f["--compiled"]
    clean_assets = f["--assets"]

    if not any((clean_debug, clean_release, clean_compiled, clean_assets)):
        clean_debug = clean_release = True

    if clean_assets:
        _clean_assets()

    if clean_compiled or (clean_debug and clean_release and not clean_assets):
        enter_container("make cleanall")
        _rmtree(cfg.BUILD_DIR)
        _clean_mirror_bins()
    elif clean_debug and clean_release and not clean_compiled:
        _clean_objects("debug")
        _clean_objects("release")
        _clean_mirror_bins()
    elif clean_debug and not clean_release:
        _clean_objects("debug")
    elif clean_release and not clean_debug:
        _clean_objects("release")


def _clean_objects(type_: str):
    for arch_dir in ["pc32", "pc64"]:
        d = cfg.BUILD_DIR / arch_dir / type_
        if d.exists():
            shutil.rmtree(d)
            print(f"  [CLEAN] {d}")
    # DC object dirs: dc/ (Maple default) + dc-sdl2/ (WITH_SDL2=yes).
    for plat_dir in ["dc", "dc-sdl2"]:
        d = cfg.BUILD_DIR / plat_dir / type_
        if d.exists():
            shutil.rmtree(d)
            print(f"  [CLEAN] {d}")


def _clean_mirror_bins():
    if cfg.QUAKE2_DIR.exists():
        for f in cfg.QUAKE2_DIR.iterdir():
            if f.suffix in (".bin", ".elf", "") and not f.is_dir():
                f.unlink()


def _clean_assets():
    assets_dir = cfg.GAMEDATA_DIR / "assets"
    if assets_dir.exists():
        shutil.rmtree(assets_dir)
        print(f"  [CLEAN] {assets_dir}")
    if cfg.QUAKE2_DIR.exists():
        shutil.rmtree(cfg.QUAKE2_DIR)
        print(f"  [CLEAN] {cfg.QUAKE2_DIR}")


def _rmtree(p: Path):
    if p.exists():
        shutil.rmtree(p)
        print(f"  [CLEAN] {p}")


def cmd_build(args: list[str]):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc build [--release] [--rend gldc|pvr] [--snd off|aldc|aica] [--mcmd2] [--skip-assets] [--with-q2save]")
        print("  Full Dreamcast build: renderer x sound backend + assets + CDI (pvr + config.mk SND_BACKEND, default aica).")
        print("  VMU-only by default; --with-q2save adds classic .sav support; --mcmd2 compiles and packages MCMD2 models.")
        print()
        print("Examples:")
        print("  ./mkdc build")
        print("  ./mkdc build --release")
        print("  ./mkdc build --rend gldc --snd aldc --skip-assets")
        print("  ./mkdc build --release --mcmd2   (MCMD2-capable engine + .mcmd2 assets)")
        return
    flags = _parse_common(args, _BUILD_CMD, ("gldc", "pvr"), ("off", "aldc", "aica"))
    release = flags["type"] == "release"
    skip_assets = "--skip-assets" in args
    rends = ("pvr",) if flags["rend"] is None else (flags["rend"],)
    snds = (default_snd(cfg.PROJECT_ROOT),) if flags["snd"] is None else (flags["snd"],)

    # Default: pvr + config.mk SND_BACKEND. --rend/--snd explícitos limitan la matriz.
    for rend in rends:
        rend_targets = ("gl",) if rend == "gldc" else ("pvr",)
        if not release:
            rend_targets = tuple(f"debug.{t}" for t in rend_targets)
        for make_target in rend_targets:
            for snd in snds:
                extra = (f"SND_BACKEND={snd} USE_CLASSIC_SAVES={_q2save_opt(flags['q2save'])}"
                         + (" MCMD2=1" if flags["mcmd2"] else ""))
                _make("dreamcast", make_target, extra)

    _sync_dc_binaries(cfg.QUAKE2_DIR)

    if skip_assets:
        return

    from cook.q2stuff import stage_q2stuff
    from cook.tex import cmd_cook_tex
    from sync.engine import sync_view
    from sync.cdi import cmd_cdi, DC_DISC_COOK_TEX_FLAGS

    stage_q2stuff()
    cmd_cook_tex(dict(DC_DISC_COOK_TEX_FLAGS))

    sync_view("dc", mcmd2=flags["mcmd2"])
    cmd_cdi({"rend": rends[0], "snd": snds[0], "release": release,
             "mcmd2": flags["mcmd2"]})
