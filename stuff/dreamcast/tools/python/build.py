"""Build commands: dc, pc, launcher, clean, build."""

import shutil
import sys
from pathlib import Path

from config import (
    PROJECT_ROOT, BUILD_DIR, RELEASE_DIR, GAMEDATA_DIR,
    Q2DEBUG_DIR, Q2RELEASE_DIR, PC32_BIN_BASE, PC64_BIN_BASE,
    ELF_DC_SOFT_DEBUG, ELF_DC_GL_DEBUG, CDI_DC_DEBUG, CDI_DC_RELEASE,
    enter_container, pc_bin_base
)


# ── argument helpers ──

def _parse_build_flags(args: list[str]) -> dict:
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
            if flags["rend"] not in ("gl", "soft"):
                print(f"Error: --rend must be gl or soft, got '{flags['rend']}'")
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
    """Run make inside the container."""
    enter_container(f"make PLATFORM={platform} {target} -j$(nproc)")


def _sync_dc_binaries(out_dir: Path, release: bool = False):
    """Copy DC binaries to mirror (replaces builder.py --no-assets)."""
    suffix = "_release" if release else "_debug"
    out_dir.mkdir(parents=True, exist_ok=True)
    for rend in ("soft", "gl"):
        src = BUILD_DIR / f"makroncast_dc_{rend}{suffix}.bin"
        dst = out_dir / f"makroncast_dc_{rend}.bin"
        if src.exists():
            shutil.copy2(src, dst)
            print(f"  [BIN] {src.name} -> {dst.name}")
        else:
            print(f"  [WARN] {src} not found")

    # Launcher
    src_elf = BUILD_DIR / "launcher.elf"
    if src_elf.exists():
        # .elf is used for CDI packaging, .bin for direct boot
        pass  # launcher is already in build/


def _sync_pc_binaries(arch: int, type_: str, out_dir: Path):
    """Copy PC binaries to mirror."""
    base = pc_bin_base(arch)
    suffix = "_debug" if type_ == "debug" else "_release"
    out_dir.mkdir(parents=True, exist_ok=True)
    for rend in ("gl", "soft"):
        src = BUILD_DIR / f"{base}_{rend}{suffix}"
        dst = out_dir / f"{base}_{rend}"
        if src.exists():
            shutil.copy2(src, dst)
            print(f"  [BIN] {src.name} -> {dst.name}")
        else:
            print(f"  [WARN] {src} not found")


# ── commands ──

def cmd_dc(args: list[str]):
    flags = _parse_build_flags(args)
    make_target = {
        ("debug", None): "debug.binaries",
        ("release", None): "binaries",
        ("debug", "gl"): "debug.gl",
        ("debug", "soft"): "debug.soft",
        ("release", "gl"): "gl",
        ("release", "soft"): "soft",
    }.get((flags["type"], flags["rend"]))
    if make_target is None:
        print("Error: invalid combination of flags")
        sys.exit(1)
    _make("dreamcast", make_target)
    out = Q2RELEASE_DIR if flags["type"] == "release" else Q2DEBUG_DIR
    _sync_dc_binaries(out, release=flags["type"] == "release")


def cmd_pc(args: list[str]):
    flags = _parse_build_flags(args)
    make_targets = {
        ("debug", None): "pc.debug.gl pc.debug.soft",
        ("release", None): "pc.gl pc.soft",
        ("debug", "gl"): "pc.debug.gl",
        ("debug", "soft"): "pc.debug.soft",
        ("release", "gl"): "pc.gl",
        ("release", "soft"): "pc.soft",
    }.get((flags["type"], flags["rend"]))
    if make_targets is None:
        print("Error: invalid combination of flags")
        sys.exit(1)

    arch_flag = f" PC_ARCH={flags['arch']}" if flags["arch"] else ""
    if flags["arch"]:
        _make("pc", f"PC_ARCH={flags['arch']} {make_targets}")
    else:
        _make("pc", make_targets)

    out = Q2RELEASE_DIR if flags["type"] == "release" else Q2DEBUG_DIR
    _sync_pc_binaries(flags["arch"], flags["type"], out)


def cmd_launcher(args: list[str]):
    _make("dreamcast", "launcher")
    _sync_dc_binaries(Q2DEBUG_DIR)
    _sync_dc_binaries(Q2RELEASE_DIR, release=True)


def cmd_clean(args: list[str]):
    if not args or args[0] in ("--help", "-h"):
        print("Usage: ./mkdc clean [flags]")
        print("  --debug          Objects + binaries (debug)")
        print("  --release        Objects + binaries (release)")
        print("  --compiled       All binaries, keep assets")
        print("  --assets         Asset staging + mirrors, keep binaries")
        print("  --debug --compiled     Debug binaries only")
        print("  --release --compiled   Release binaries only")
        print("  --debug --assets       Debug objects + assets")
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
        else:
            print(f"Error: unknown flag '{a}'")
            sys.exit(1)

    if not any((clean_debug, clean_release, clean_compiled, clean_assets)):
        # default: clean all
        clean_debug = True
        clean_release = True

    if clean_assets:
        _clean_assets(clean_debug, clean_release)

    if clean_compiled or (clean_debug and clean_release and not clean_assets):
        enter_container("make cleanall")
        _rmtree(BUILD_DIR)
        release_clean = clean_release or not (clean_debug or clean_release)
        _clean_mirror_bins(release_clean)
    elif clean_debug and clean_release and not clean_compiled:
        _clean_objects("debug")
        _clean_objects("release")
        _clean_mirror_bins(False)
    elif clean_debug and not clean_release:
        _clean_objects("debug")
    elif clean_release and not clean_debug:
        _clean_objects("release")


def _clean_objects(type_: str):
    for arch_dir in ["pc32", "pc64"]:
        d = BUILD_DIR / arch_dir / type_
        if d.exists():
            shutil.rmtree(d)
            print(f"  [CLEAN] {d}")
    d = BUILD_DIR / "dc" / type_
    if d.exists():
        shutil.rmtree(d)
        print(f"  [CLEAN] {d}")


def _clean_mirror_bins(release_only: bool):
    """Remove binary files from mirrors."""
    if not release_only and Q2DEBUG_DIR.exists():
        for f in Q2DEBUG_DIR.iterdir():
            if f.suffix in (".bin", ".elf", "") and not f.is_dir():
                f.unlink()
    if Q2RELEASE_DIR.exists():
        for f in Q2RELEASE_DIR.iterdir():
            if f.suffix in (".bin", ".elf", "") and not f.is_dir():
                f.unlink()


def _clean_assets(clean_debug: bool, clean_release: bool):
    """Remove asset staging and mirrors."""
    assets_dir = GAMEDATA_DIR / "assets"
    if assets_dir.exists():
        shutil.rmtree(assets_dir)
        print(f"  [CLEAN] {assets_dir}")
    if clean_debug and Q2DEBUG_DIR.exists():
        shutil.rmtree(Q2DEBUG_DIR)
        print(f"  [CLEAN] {Q2DEBUG_DIR}")
    if clean_release and Q2RELEASE_DIR.exists():
        shutil.rmtree(Q2RELEASE_DIR)
        print(f"  [CLEAN] {Q2RELEASE_DIR}")


def _rmtree(p: Path):
    if p.exists():
        shutil.rmtree(p)
        print(f"  [CLEAN] {p}")


def cmd_build(args: list[str]):
    flags = _parse_build_flags(args)
    release = flags["type"] == "release"
    skip_assets = "--skip-assets" in args

    # 1. Compile
    make_target = "debug.binaries" if not release else "binaries"
    _make("dreamcast", make_target)
    enter_container("make PLATFORM=dreamcast launcher")

    # 2. Sync binaries to mirror
    out = Q2RELEASE_DIR if release else Q2DEBUG_DIR
    _sync_dc_binaries(out, release=release)

    # 3. Assets + CDI via sync and cdi (unless --skip-assets)
    if skip_assets:
        return

    # Import here to avoid circular imports at module level
    from assets_tex import cmd_cook_tex
    from assets_md2 import cmd_cook_md2lite
    from assets_sync import cmd_sync
    from assets_cdi import cmd_cdi

    # 3. Cook Dreamcast textures (PNG → PVR)
    cmd_cook_tex({"png_conv": True, "pvr": True, "dxt": False, "jobs": None})

    # 3b. Cook MD2 Lite
    cmd_cook_md2lite([])

    # 4. Sync all assets to mirror
    cmd_sync({"type": flags["type"],
              "lowercase": True, "q2": True,
              "wal": False, "pcx": False, "tga": False, "bsp": True, "md2": True, "md2lite": True,
              "wav": True, "ogg": True, "cin": True,
              "png": False, "dxt": False, "pvr": True, "dt": False,
              "adpcm": True, "roq": True,
              "core": True, "cfg": True, "bench": False})
    cmd_cdi({"type": flags["type"]})
