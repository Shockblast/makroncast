import shutil
import sys
from pathlib import Path

from config import cfg, enter_container
from lib.batch_flags import CommandDef


def _build_cmd(name: str, desc: str, rend_options: tuple) -> CommandDef:
    """Shared parse spec for dc/pc/build (M4.1: one parser, not three loops)."""
    cmd = CommandDef(name, desc)
    cmd.flag("--release", type="bool", desc="Release binary (default: debug)")
    cmd.flag("--debug", type="bool", desc="Debug binary (default)")
    cmd.flag("--rend", type="value", desc=f"Renderer ({'/'.join(rend_options)})")
    cmd.flag("--arch", type="value", desc="PC arch 32|64 (pc only)")
    return cmd


_DC_CMD = _build_cmd("dc", "Compile Dreamcast binaries", ("gl", "gldc", "pvr"))
_PC_CMD = _build_cmd("pc", "Compile PC binaries", ("gl",))
_BUILD_CMD = _build_cmd("build", "Full Dreamcast build", ("gl", "gldc", "pvr"))

_CLEAN_CMD = CommandDef("clean", "Remove build artifacts")
for _f, _d in (("--debug", "Debug objects, keep release objects"),
               ("--release", "Release objects, keep debug objects"),
               ("--compiled", "Compiled binaries from mirror, keep assets"),
               ("--assets", "Asset staging + quake2 mirror, keep compiled binaries"),
               ("--all", "Everything (default)")):
    _CLEAN_CMD.flag(_f, type="bool", desc=_d)


def _parse_common(args: list[str], spec: CommandDef, allowed_rend) -> dict:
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
    flags = {"type": "debug", "rend": None, "arch": 64}
    if f.get("--release"):
        flags["type"] = "release"
    if f.get("--rend") is not None:
        flags["rend"] = f["--rend"]
        if flags["rend"] not in allowed_rend:
            print(f"Error: --rend must be {'/'.join(allowed_rend)}, got '{flags['rend']}'")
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
    return flags


def _make(platform: str, target: str):
    enter_container(f"make PLATFORM={platform} {target} -j$(nproc)")


def _sync_dc_binaries(out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    # gldc (fallback) + pvr (nativo). "gl" legacy se copia solo durante la
    # transicion para no romper el mirror con binarios viejos.
    for variant in ("debug", "release"):
        suffix = f"_{variant}"
        for rend in ("gldc", "pvr", "gl"):
            src = cfg.BUILD_DIR / f"makroncast_dc_{rend}{suffix}.bin"
            dst = out_dir / f"makroncast_dc_{rend}{suffix}.bin"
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
        print("Usage: ./mkdc dc [--release] [--rend gldc|pvr]")
        print("  Compile Dreamcast binaries -> quake2/ (both renderers by default).")
        print()
        print("Examples:")
        print("  ./mkdc dc")
        print("  ./mkdc dc --release --rend pvr")
        print("  ./mkdc dc --rend gldc")
        return
    flags = _parse_common(args, _DC_CMD, ("gl", "gldc", "pvr"))
    # Alias transitorio: --rend gl == gldc (el GL de DC es GLdc).
    rend = "gldc" if flags["rend"] == "gl" else flags["rend"]
    targets = {
        ("debug", None): ("debug.gl", "debug.pvr"),
        ("release", None): ("gl", "pvr"),
        ("debug", "gldc"): ("debug.gl",),
        ("release", "gldc"): ("gl",),
        ("debug", "pvr"): ("debug.pvr",),
        ("release", "pvr"): ("pvr",),
    }.get((flags["type"], rend))
    if targets is None:
        print("Error: invalid combination of flags")
        sys.exit(1)
    for make_target in targets:
        _make("dreamcast", make_target)
    _sync_dc_binaries(cfg.QUAKE2_DIR)


def cmd_pc(args: list[str]):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc pc [--release] [--rend gl] [--arch 32|64]")
        print("  Compile PC binaries -> quake2/ (64-bit debug by default).")
        print()
        print("Examples:")
        print("  ./mkdc pc")
        print("  ./mkdc pc --release --arch 32")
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

    if flags["arch"]:
        _make("pc", f"PC_ARCH={flags['arch']} {make_targets}")
    else:
        _make("pc", make_targets)

    _sync_pc_binaries(flags["arch"], cfg.QUAKE2_DIR)


def cmd_launcher(args: list[str]):
    if args and args[0] in ("--help", "-h"):
        print("Usage: ./mkdc launcher")
        print("  Compile the Dreamcast boot loader (required by cdi).")
        return
    _make("dreamcast", "launcher")
    _sync_dc_binaries(cfg.QUAKE2_DIR)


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
        print("Usage: ./mkdc build [--release] [--skip-assets]")
        print("  Full Dreamcast build: both renderers + launcher + assets + CDI.")
        print()
        print("Examples:")
        print("  ./mkdc build")
        print("  ./mkdc build --release")
        print("  ./mkdc build --skip-assets")
        return
    flags = _parse_common(args, _BUILD_CMD, ("gl", "gldc", "pvr"))
    release = flags["type"] == "release"
    skip_assets = "--skip-assets" in args

    # Full DC build: ambos renderers (gldc fallback + pvr nativo) + launcher.
    # El CDI lleva ambos bins y el launcher deja elegir.
    if release:
        _make("dreamcast", "gl")
        _make("dreamcast", "pvr")
    else:
        _make("dreamcast", "debug.gl")
        _make("dreamcast", "debug.pvr")
    enter_container("make PLATFORM=dreamcast launcher")

    _sync_dc_binaries(cfg.QUAKE2_DIR)

    if skip_assets:
        return

    from cook.tex import cmd_cook_tex
    from sync.engine import cmd_sync
    from sync.cdi import cmd_cdi, DC_DISC_SYNC_FLAGS, DC_DISC_COOK_TEX_FLAGS

    cmd_cook_tex(dict(DC_DISC_COOK_TEX_FLAGS))

    cmd_sync(dict(DC_DISC_SYNC_FLAGS))
    cmd_cdi({})
