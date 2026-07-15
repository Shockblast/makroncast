#!/usr/bin/env python3
"""Mirror sync: copy assets from staging to output mirrors with format filtering."""

import os
import sys
import shutil
import fnmatch
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config
from config import lowercase_tree
from assets_cfg import cmd_sync_cfg


# ── Extension maps ──

EXTS_Q2   = {".wal", ".pcx", ".tga", ".bsp", ".md2", ".wav", ".ogg", ".cin"}
EXTS_WAL  = {".wal"}
EXTS_TGA  = {".tga"}
EXTS_BSP  = {".bsp"}
EXTS_SFX  = {".wav"}
EXTS_PCX  = {".pcx"}
EXTS_OGG  = {".ogg"}
EXTS_CIN  = {".cin"}
EXTS_PNG  = {".png"}
EXTS_DDS  = {".dds"}
EXTS_PVR  = {".pvr"}
EXTS_DT   = {".dt"}
EXTS_MD2  = {".md2"}
EXTS_MD2LITE = {".md2lite"}
EXTS_ADPCM = {".adpcm"}
EXTS_ROQ  = {".roq"}
EXTS_CFG  = {".cfg", ".menu", ".lst"}
SKIP_EXTS = {".py", ".sh", ".psd", ".xcf"}


# ── Helpers ──

def _ext_set_for_flags(flags: dict) -> set:
    """Build the set of extensions to copy based on flags."""
    exts = set()
    if flags.get("q2"):
        exts |= EXTS_Q2
    if flags.get("wal"):
        exts |= EXTS_WAL
    if flags.get("pcx"):
        exts |= EXTS_PCX
    if flags.get("tga"):
        exts |= EXTS_TGA
    if flags.get("wav"):
        exts |= EXTS_SFX
    if flags.get("ogg"):
        exts |= EXTS_OGG
    if flags.get("cin"):
        exts |= EXTS_CIN
    if flags.get("png"):
        exts |= EXTS_PNG
    if flags.get("dxt"):
        exts |= EXTS_DDS
    if flags.get("pvr"):
        exts |= EXTS_PVR
    if flags.get("dt"):
        exts |= EXTS_DT
    if flags.get("adpcm"):
        exts |= EXTS_ADPCM
    if flags.get("roq"):
        exts |= EXTS_ROQ
    if flags.get("md2"):
        exts |= EXTS_MD2
    if flags.get("md2lite"):
        exts |= EXTS_MD2LITE
    if flags.get("bsp"):
        exts |= EXTS_BSP
    return exts


def _copy_file(src: str, dst: str):
    """Copy a single file, creating parent dirs."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


# ── Core files ──

CORE_FILES = [
    "default.cfg",
    "maps.lst",
    "pics/colormap.pcx",
    "pics/conchars.pcx",
]

def _core_files(out_dir: Path, action: str = "copy"):
    """Copy or remove engine-critical files from staging to mirror."""
    staging_dir = str(config.ASSETS_DIR)
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    for rel in CORE_FILES:
        src = os.path.join(staging_dir, rel)
        dst = os.path.join(str(baseq2_dir), rel)
        if action == "copy":
            if os.path.exists(src):
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)
        elif action == "remove":
            if os.path.exists(dst):
                os.remove(dst)
    tag = "CORE" if action == "copy" else "CORE-REMOVE"
    print(f"  [{tag}] {'Copied' if action == 'copy' else 'Removed'} {len(CORE_FILES)} engine files")


# ── Remove mode ──

# Files never removed by --remove (relative to baseq2/)
PROTECTED_PATTERNS = [
    "pics/colormap.pcx",
    "pics/conchars.pcx",
    "pics/pop.lmp",
    "default.cfg",
    "maps.lst",
    "*8to16*",
]

def _is_protected(rel_path: str) -> bool:
    """Check if a file path matches a protected pattern."""
    rel_path = rel_path.replace("\\", "/")
    for pat in PROTECTED_PATTERNS:
        if fnmatch.fnmatch(rel_path, pat):
            return True
    return False


def _remove_from_mirror(out_dir: Path, exts: set, subdirs: list = None):
    """Delete files matching exts from mirror (baseq2/), skipping protected."""
    baseq2_dir = out_dir / "baseq2"
    if not baseq2_dir.exists():
        print(f"  [REMOVE] {baseq2_dir} not found, nothing to remove")
        return

    if subdirs:
        dirs = [baseq2_dir / s for s in subdirs]
    else:
        dirs = [baseq2_dir]

    count = 0
    skipped = 0
    for d in dirs:
        if not d.exists():
            continue
        for root, _, files in os.walk(str(d)):
            for f in files:
                ext = os.path.splitext(f)[1].lower()
                if ext not in exts:
                    continue
                full = os.path.join(root, f)
                rel = os.path.relpath(full, str(baseq2_dir))
                if _is_protected(rel):
                    print(f"  [PROTECTED] {rel}")
                    skipped += 1
                    continue
                os.remove(full)
                count += 1

    if skipped:
        print(f"  Removed {count} files, skipped {skipped} protected")
    else:
        print(f"  Removed {count} files matching {exts}")
    return count


# ── Explicit mode (format flags) ──

def _walk_and_copy(staging_dir: str, out_dir: Path, exts: set, subdirs: list = None):
    """Walk staging_dir and copy files matching exts to mirror."""
    baseq2_dir = out_dir / "baseq2"
    baseq2_dir.mkdir(parents=True, exist_ok=True)

    if subdirs:
        dirs = [os.path.join(staging_dir, s) for s in subdirs]
    else:
        dirs = [staging_dir]

    count = 0
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for root, _, files in os.walk(d):
            for f in files:
                ext = os.path.splitext(f)[1].lower()
                if ext in SKIP_EXTS:
                    continue
                if ext not in exts:
                    continue
                rel = os.path.relpath(os.path.join(root, f), staging_dir)
                src = os.path.join(root, f)
                dst = os.path.join(str(baseq2_dir), rel)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)
                count += 1

    print(f"  Copied {count} files matching {exts}")
    return count


# ── Format flag groups (used by cmd_sync) ──

TEX_FORMATS = ("wal", "pcx", "tga", "bsp", "md2", "md2lite", "png", "dxt", "pvr", "dt", "q2")
SND_FORMATS = ("wav", "ogg", "adpcm", "q2")
VID_FORMATS = ("cin", "roq", "q2")
ALL_FORMATS = TEX_FORMATS + SND_FORMATS + VID_FORMATS


# ── Main ──

def cmd_sync(flags: dict):
    """Dispatch sync based on flags."""
    type_ = flags.get("type", "debug")
    out_dir = config.Q2RELEASE_DIR if type_ == "release" else config.Q2DEBUG_DIR
    staging_dir = str(config.ASSETS_DIR)
    is_remove = flags.get("remove", False)

    has_flags = any(flags.get(k) for k in ALL_FORMATS + ("cfg", "bench", "core", "atlas", "bsplite", "light", "ent"))
    if not has_flags:
        print("Error: sync requires a format flag (e.g. --wal, --adpcm, --core)")
        print("  sync --help          Show full flag reference")
        sys.exit(1)

    # Texture formats
    if any(flags.get(k) for k in TEX_FORMATS):
        exts = _ext_set_for_flags(flags)
        if exts:
            if is_remove:
                _remove_from_mirror(out_dir, exts)
            else:
                _walk_and_copy(staging_dir, out_dir, exts)

    # Audio formats
    if any(flags.get(k) for k in SND_FORMATS):
        exts = _ext_set_for_flags(flags)
        if exts:
            subdirs = ["sound", "music", "players"]
            if is_remove:
                _remove_from_mirror(out_dir, exts, subdirs)
            else:
                _walk_and_copy(staging_dir, out_dir, exts, subdirs)

    # Video formats
    if any(flags.get(k) for k in VID_FORMATS):
        exts = _ext_set_for_flags(flags)
        if exts:
            subdirs = ["video"]
            if is_remove:
                _remove_from_mirror(out_dir, exts, subdirs)
            else:
                _walk_and_copy(staging_dir, out_dir, exts, subdirs)

    # ── Yamagi entity fixes (.ent) ──
    if flags.get("ent"):
        exts = {".ent"}
        subdirs = ["maps"]
        if is_remove:
            _remove_from_mirror(out_dir, exts, subdirs)
        else:
            _walk_and_copy(staging_dir, out_dir, exts, subdirs)

    # ── BSPLite (BSP sin LUMP_LIGHTING) ──
    if flags.get("bsplite"):
        exts = {".bsplite"}
        subdirs = ["maps"]
        if is_remove:
            _remove_from_mirror(out_dir, exts, subdirs)
        else:
            _walk_and_copy(staging_dir, out_dir, exts, subdirs)

    # ── External lightmaps (.light) ──
    if flags.get("light"):
        exts = {".light"}
        subdirs = ["maps"]
        if is_remove:
            _remove_from_mirror(out_dir, exts, subdirs)
        else:
            _walk_and_copy(staging_dir, out_dir, exts, subdirs)

    # ── Atlas UI sync (converts PNG to DDS/PVR automatically) ──
    if flags.get("atlas"):
        _sync_atlas(out_dir, staging_dir, type_)
        has_flags = True

    if flags.get("cfg"):
        cmd_sync_cfg({"type": type_})

    if flags.get("bench"):
        _sync_benchmarks(out_dir)

    # Core files: auto-injected on copy, explicit on remove
    if flags.get("core") or (not is_remove and not flags.get("cfg") and not flags.get("bench")):
        _core_files(out_dir, "remove" if flags.get("core") and is_remove else "copy")

    if flags.get("lowercase"):
        lowercase_tree(str(out_dir))

    print("[SYNC] Done.")


def _sync_atlas(out_dir: Path, staging_dir: str, type_: str):
    """Copy atlas .def + best available format to mirror."""
    pics_src = os.path.join(staging_dir, "pics")
    pics_dst = os.path.join(str(out_dir), "baseq2", "pics")
    os.makedirs(pics_dst, exist_ok=True)

    def_file = os.path.join(pics_src, "ui_atlas.def")
    if not os.path.isfile(def_file):
        print("  [ATLAS] No ui_atlas.def found — run cook --atlas first")
        return

    # Copy .def to mirror
    shutil.copy2(def_file, pics_dst)
    print(f"  [ATLAS] Copied ui_atlas.def")

    # Parse .def to find atlas names
    atlas_names = []
    with open(def_file) as f:
        for line in f:
            if line.startswith("atlas "):
                parts = line.strip().split()
                if len(parts) >= 2:
                    atlas_names.append(parts[1])

    if not atlas_names:
        print("  [ATLAS] No atlas entries found in .def")
        return

    # Priority order for formats (best first)
    formats = [".dds", ".pvr", ".png", ".tga", ".pcx"]

    copied = 0
    for name in atlas_names:
        best_src = None
        best_ext = None
        for ext in formats:
            candidate = os.path.join(pics_src, name + ext)
            if os.path.isfile(candidate):
                best_src = candidate
                best_ext = ext
                break

        if best_src and best_ext:
            dst = os.path.join(pics_dst, name + best_ext)
            shutil.copy2(best_src, dst)
            copied += 1
            print(f"  [ATLAS] {name}{best_ext}")
        else:
            print(f"  [ATLAS] No file found for '{name}' (tried {formats})")

    print(f"  [ATLAS] Synced {copied} atlas textures")


def _sync_benchmarks(out_dir: Path):
    """Copy benchmark maps from stuff/benchmaps/maps/."""
    src_dir = config.STUFF_DIR / "benchmaps/maps"
    dst_dir = out_dir / "baseq2/maps"
    if not src_dir.exists():
        print("  [BENCH] No benchmark maps found")
        return
    dst_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    for f in src_dir.iterdir():
        if f.suffix in (".bsp", ".dm2"):
            shutil.copy2(str(f), str(dst_dir / f.name))
            count += 1
    print(f"  [BENCH] Copied {count} benchmark files")


def main():
    import argparse
    parser = argparse.ArgumentParser(description="Makroncast Mirror Sync")
    # Mode
    parser.add_argument("--lowercase", action="store_true")
    parser.add_argument("--remove", action="store_true",
                        help="Delete matching files from mirror instead of copying")
    parser.add_argument("--type", default="debug", choices=["debug", "release"])
    # Hidden (kept for backward compatibility)
    parser.add_argument("--q2", action="store_true", help=argparse.SUPPRESS)
    # Format flags
    parser.add_argument("--wal", action="store_true", help="Copy/remove .wal textures")
    parser.add_argument("--pcx", action="store_true", help="Copy/remove .pcx images")
    parser.add_argument("--tga", action="store_true", help="Copy/remove .tga skies")
    parser.add_argument("--bsp", action="store_true", help="Copy/remove .bsp maps + .ent fixes")
    parser.add_argument("--md2", action="store_true", help="Copy/remove .md2 models")
    parser.add_argument("--md2lite", action="store_true", help="Copy/remove .md2 models (md2lite)")
    parser.add_argument("--wav", action="store_true", help="Copy/remove .wav SFX")
    parser.add_argument("--ogg", action="store_true", help="Copy/remove .ogg OST")
    parser.add_argument("--cin", action="store_true", help="Copy/remove .cin videos")
    parser.add_argument("--png", action="store_true", help="Copy/remove .png textures")
    parser.add_argument("--dxt", action="store_true", help="Copy/remove .dds DXT")
    parser.add_argument("--pvr", action="store_true", help="Copy/remove .pvr VQ (Dreamcast)")
    parser.add_argument("--dt", action="store_true", help="Copy/remove .dt stride (Dreamcast)")
    parser.add_argument("--adpcm", action="store_true", help="Copy/remove .adpcm audio")
    parser.add_argument("--roq", action="store_true", help="Copy/remove .roq videos")
    parser.add_argument("--core", action="store_true",
                        help="Engine-critical files (colormap, conchars, default.cfg, maps.lst)")
    parser.add_argument("--atlas", action="store_true",
                        help="Sync UI atlas (convert PNG to DDS/PVR + copy .def)")
    # Extra
    parser.add_argument("--cfg", action="store_true", help="Inject configs from stuff/configs/")
    parser.add_argument("--bench", action="store_true", help="Copy benchmark maps")

    args = parser.parse_args()
    cmd_sync(vars(args))


if __name__ == "__main__":
    main()
