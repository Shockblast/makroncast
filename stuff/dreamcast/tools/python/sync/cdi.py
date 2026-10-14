import os
import sys
import shutil
import subprocess
from pathlib import Path

import config
from model.paths import get_resolver
from lib.manifest import parse_manifest, matches


def _find_mkdcdisc() -> str:
    path = shutil.which("mkdcdisc")
    if path:
        return path
    project_path = config.cfg.BIN_DIR / "mkdcdisc"
    if project_path.exists():
        return str(project_path)
    print("Error: mkdcdisc not found")
    print("  Tried: PATH and stuff/dreamcast/bin/mkdcdisc")
    print("  If inside container, ensure SOURCE_ENV adds stuff/dreamcast/bin to PATH")
    sys.exit(1)


def _build_minimal_tree(force: bool = False) -> Path:
    """Copy only the whitelisted files from the mirror into a persistent
    staging tree under gamedata/minimal.

    mkdcdisc cannot exclude files from a directory, so a minimal CDI must be
    packaged from a separate staging tree holding just the files listed in
    minimum.txt. The tree is kept (not deleted) so it is built once and reused
    across builds instead of re-copying thousands of textures each time. It
    lives at gamedata/minimal (a sibling of the quake2 mirror) so strip/sync
    and the full CDI packaging never touch it.
    """
    manifest = get_resolver().minimum_manifest()
    if not manifest.exists():
        print(f"Error: minimal manifest not found: {manifest}")
        sys.exit(1)

    patterns = parse_manifest(str(manifest))
    src_dir = config.cfg.QUAKE2_DIR
    stage = config.cfg.QUAKE2_DIR.parent / "minimal"

    # Reuse the existing persistent tree unless --force rebuilds it.
    if stage.exists() and not force:
        total = sum(len(files) for _root, _dirs, files in os.walk(str(stage)))
        print(f"[MINIMAL] Reusing existing tree {stage} ({total} files). Use --force to rebuild.")
        return stage

    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True, exist_ok=True)

    copied = 0
    for root, _dirs, files in os.walk(str(src_dir)):
        for f in files:
            src = os.path.join(root, f)
            rel = os.path.relpath(src, str(src_dir))
            # Whitelist: include when an include pattern matches and no
            # exclude (!) pattern overrides it.
            included = False
            excluded = False
            for pat, is_exclude in patterns:
                if matches(pat, rel):
                    if is_exclude:
                        excluded = True
                        break
                    included = True
            if not included or excluded:
                continue
            dst = os.path.join(str(stage), rel)
            parent = os.path.dirname(dst)
            if parent:
                os.makedirs(parent, exist_ok=True)
            shutil.copy2(src, dst)
            copied += 1

    # Wholesale directory patterns (e.g. "baseq2/pics/") matched the dirs
    # themselves via the trailing slash; copy the empty directory too.
    for pat, is_exclude in patterns:
        if pat.endswith("/") and not is_exclude:
            rel_dir = pat.rstrip("/")
            src_dir_path = os.path.join(str(src_dir), rel_dir)
            if os.path.isdir(src_dir_path) and not os.path.exists(os.path.join(str(stage), rel_dir)):
                os.makedirs(os.path.join(str(stage), rel_dir), exist_ok=True)

    total = 0
    for _root, _dirs, _files in os.walk(str(stage)):
        total += len(_files)
    print(f"[MINIMAL] Copied {copied} files ({total} total) from {src_dir.name} -> {stage.name}")
    return stage


def _update_minimal_tree(force: bool = False) -> Path:
    """Refresh just the binaries inside the persistent minimal tree.

    After recompiling, `cdi --minimal --force` would rebuild the whole tree
    just to refresh one .bin file. This re-copies only the whitelisted
    binaries from the mirror into the existing tree (building it from scratch
    first if missing) so the quick-test disc can be repackaged cheaply.
    """
    manifest = get_resolver().minimum_manifest()
    if not manifest.exists():
        print(f"Error: minimal manifest not found: {manifest}")
        sys.exit(1)

    stage = config.cfg.QUAKE2_DIR.parent / "minimal"
    if not stage.exists() or force:
        print("[MINIMAL] Tree missing or --force: building fresh instead of updating.")
        return _build_minimal_tree(force)

    patterns = parse_manifest(str(manifest))
    src_dir = config.cfg.QUAKE2_DIR

    updated = 0
    for name in sorted(os.listdir(str(src_dir))):
        if not name.endswith(".bin"):
            continue
        src = os.path.join(str(src_dir), name)
        if not os.path.isfile(src):
            continue
        included = False
        excluded = False
        for pat, is_exclude in patterns:
            if matches(pat, name):
                if is_exclude:
                    excluded = True
                    break
                included = True
        if not included or excluded:
            continue
        shutil.copy2(src, os.path.join(str(stage), name))
        print(f"[MINIMAL] Updated binary: {name}")
        updated += 1

    if updated == 0:
        print("[MINIMAL] No whitelisted binaries found in mirror to update.")
    return stage


def min_cdi_path() -> Path:
    """Path of the quick-test CDI packaged from the minimal tree."""
    return config.cfg.CDI_DC.parent / "makroncast_dc_min.cdi"


# Files/dirs that must never go on the DC disc. The full mirror
# (gamedata/quake2) holds PC + DC artifacts together; the CDI stage
# filters them out without touching the mirror or the baseq2 backup.
_DC_EXCLUDE_DIRNAMES = {"save", "scrnshot"}
_DC_EXCLUDE_SUFFIXES = (".dds", ".log", ".elf")
_DC_EXCLUDE_PREFIXES = ("makroncast_pc",)


def _is_dc_excluded(rel: str) -> bool:
    """True when a mirror-relative path must be skipped for the DC stage."""
    parts = Path(rel).parts
    if any(p in _DC_EXCLUDE_DIRNAMES for p in parts):
        return True
    name = Path(rel).name
    if name.startswith(_DC_EXCLUDE_PREFIXES):
        return True
    if name.lower().endswith(_DC_EXCLUDE_SUFFIXES):
        return True
    return False


def _build_dc_stage() -> Path:
    """Copy the full mirror into a temp DC-only staging tree.

    mkdcdisc cannot exclude files from a directory, so the full CDI is
    packaged from a filtered copy. PC binaries (*makroncast_pc**),
    PC textures (*.dds, duplicadas de *.pvr), logs and save/scrnshot
    dirs stay out of the disc. The source mirror is never modified.
    Caller must rmtree the returned dir after packaging.
    """
    import tempfile

    src_dir = config.cfg.QUAKE2_DIR
    stage = Path(tempfile.mkdtemp(prefix="mkdc_dc_stage_"))
    copied = 0
    skipped = 0
    for root, dirs, files in os.walk(str(src_dir)):
        # Prune excluded dirs in-place so os.walk does not descend.
        dirs[:] = [d for d in dirs if d not in _DC_EXCLUDE_DIRNAMES]
        for f in files:
            src = os.path.join(root, f)
            rel = os.path.relpath(src, str(src_dir))
            if _is_dc_excluded(rel):
                skipped += 1
                continue
            dst = os.path.join(str(stage), rel)
            parent = os.path.dirname(dst)
            if parent:
                os.makedirs(parent, exist_ok=True)
            shutil.copy2(src, dst)
            copied += 1
    print(f"[CDI] DC stage: {copied} files copied, {skipped} PC/debug files excluded -> {stage}")
    return stage


def _cdi_metadata_args() -> list:
    """IP.BIN metadata + layout flags from config (Standard Mode only)."""
    cfg = config.cfg
    title = getattr(cfg, "CDI_TITLE", "MAKRONCAST")
    author = getattr(cfg, "CDI_AUTHOR", "Makroncast")
    serial = getattr(cfg, "CDI_SERIAL", "T-00001")
    version = getattr(cfg, "CDI_VERSION", "V1.000")
    volume = getattr(cfg, "CDI_VOLUME_LABEL", "MAKRONCAST")
    layout = getattr(cfg, "CDI_LAYOUT", "audio-data")
    if layout not in ("audio-data", "data-data"):
        print(f"Error: CDI_LAYOUT={layout!r} no soportado. Usa 'audio-data' (VA1, default) o 'data-data' (consolas tardías).")
        print("  'merged-data' requiere 2x -t External ISO + mkisofs -M, incompatible con Standard Mode (-e + -d).")
        sys.exit(2)
    return [
        "--title", title,
        "--author", author,
        "--serial", serial,
        "--product-version", version,
        "--volume-label", volume,
        "--disc-layout", layout,
    ], layout


def cmd_cdi(flags: dict = {}):
    out_dir = config.cfg.QUAKE2_DIR
    cdi_path = config.cfg.CDI_DC
    launcher = get_resolver().launcher_elf()

    if not launcher.exists():
        print(f"Error: launcher not found at {launcher}. Run ./mkdc launcher first.")
        sys.exit(1)

    os.makedirs(config.cfg.RELEASE_DIR, exist_ok=True)

    minimal = flags.get("minimal", False) or flags.get("update_bin", False)
    dc_stage = None
    if minimal:
        if flags.get("update_bin", False):
            out_dir = _update_minimal_tree(flags.get("force", False))
        else:
            out_dir = _build_minimal_tree(flags.get("force", False))
        cdi_path = min_cdi_path()
    else:
        # Full disc: package from a filtered DC-only copy so PC
        # artifacts never reach the ISO. baseq2 backup untouched.
        dc_stage = _build_dc_stage()
        out_dir = dc_stage

    cdi_name = str(cdi_path)

    meta_args, layout = _cdi_metadata_args()
    padding = "disabled (quick-test)" if minimal else "enabled (HW real, borde exterior)"
    print(f"[CDI] Packaging {cdi_name}... (layout={layout}, padding {padding})")

    mkdcdisc = _find_mkdcdisc()

    rel_launcher = os.path.relpath(str(launcher), os.getcwd())
    rel_out_dir = os.path.relpath(str(out_dir), os.getcwd())
    rel_cdi = os.path.relpath(cdi_name, os.getcwd())

    args = [
        mkdcdisc,
        "--main-elf", rel_launcher,
        "--directory-contents", rel_out_dir,
        "--output", rel_cdi,
        "--allow-overwrite",
    ] + meta_args
    if minimal:
        # Imagen chica para iterar rápido; el full deja padding ON.
        args.append("--disable-data-track-padding")

    try:
        subprocess.run(args, check=True)
        print(f"Done: {cdi_name}")
    except subprocess.CalledProcessError as e:
        print(f"Error packaging CDI: {e}")
        sys.exit(1)
    finally:
        if dc_stage is not None:
            shutil.rmtree(str(dc_stage), ignore_errors=True)


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast CDI Packager")
    parser.parse_args()
    cmd_cdi()


if __name__ == "__main__":
    main()
