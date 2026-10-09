import shutil
import sys
from pathlib import Path

from config import cfg, enter_container


def _parse_build_flags(args: list[str], allowed_rend=None) -> dict:
    flags = {"type": "debug", "rend": None, "arch": 64}
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("--release",):
            flags["type"] = "release"
        elif a in ("--debug",):
            flags["type"] = "debug"
        elif a in ("--rend",) and i + 1 < len(args):
            i += 1
            flags["rend"] = args[i]
            if allowed_rend is None:
                allowed_rend = ("gl", "gldc", "pvr")
            if flags["rend"] not in allowed_rend:
                print(f"Error: --rend must be {'/'.join(allowed_rend)}, got '{flags['rend']}'")
                sys.exit(1)
        elif a in ("--arch",) and i + 1 < len(args):
            i += 1
            flags["arch"] = int(args[i])
            if flags["arch"] not in (32, 64):
                print("Error: --arch must be 32 or 64")
                sys.exit(1)
        else:
            print(f"Error: unknown flag '{a}'")
            sys.exit(1)
        i += 1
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
    flags = _parse_build_flags(args, allowed_rend=("gl", "gldc", "pvr"))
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
    flags = _parse_build_flags(args, allowed_rend=("gl",))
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
        return

    clean_debug = False
    clean_release = False
    clean_compiled = False
    clean_assets = False

    for a in args:
        if a == "--debug": clean_debug = True
        elif a == "--release": clean_release = True
        elif a == "--compiled": clean_compiled = True
        elif a == "--assets": clean_assets = True
        elif a == "--all": clean_debug = clean_release = True
        else:
            print(f"Error: unknown flag '{a}'")
            sys.exit(1)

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
    d = cfg.BUILD_DIR / "dc" / type_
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
    flags = _parse_build_flags(args, allowed_rend=("gl", "gldc", "pvr"))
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
    from sync.cdi import cmd_cdi

    cmd_cook_tex({"png": True, "pvr": True, "dxt": False, "jobs": None})

    cmd_sync({"lowercase": True, "q2": True,
              "wal": False, "pcx": False, "tga": False, "bsp": True, "md2": True,
              "wav": True, "ogg": True, "cin": True,
              "png": False, "dxt": False, "pvr": True, "dt": False,
              "adpcm": True, "roq": True,
              "core": True, "cfg": True, "bench": False, "blob": True})
    cmd_cdi({})
