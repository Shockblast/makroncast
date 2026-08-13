import os
import sys
import shutil
import fnmatch
from pathlib import Path

from lib import report
import config
from config import lowercase_tree
from sync.cfg import cmd_sync_cfg
from model.formats import (
    FLAG_TO_FORMAT, SKIP_EXTS, PROTECTED_PATTERNS, ATLAS_FORMAT_PRIORITY,
    MIRROR_AUDIO_SUBDIRS, MIRROR_VIDEO_SUBDIRS, MIRROR_MAP_SUBDIRS,
    TEX_FORMAT_GROUPS, SND_FORMAT_GROUPS, VID_FORMAT_GROUPS,
)


CORE_FILES = [
    "default.cfg",
    "maps.lst",
    "pics/colormap.pcx",
    "pics/conchars.pcx",
]


def _ext_set_for_flags(flags: dict) -> set:
    exts = set()
    for flag_key, group in FLAG_TO_FORMAT.items():
        if flags.get(flag_key):
            exts |= group.extensions
    return exts


def _copy_file(src: str, dst: str):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def _core_files(out_dir: Path, action: str = "copy"):
    staging_dir = str(config.cfg.ASSETS_DIR)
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


def _is_protected(rel_path: str) -> bool:
    rel_path = rel_path.replace("\\", "/")
    for pat in PROTECTED_PATTERNS:
        if fnmatch.fnmatch(rel_path, pat):
            return True
    return False


def _remove_from_mirror(out_dir: Path, exts: set, subdirs: list = None):
    baseq2_dir = out_dir / "baseq2"
    if not baseq2_dir.exists():
        return {"count": 0, "bytes": 0, "skipped": 0}

    if subdirs:
        dirs = [baseq2_dir / s for s in subdirs]
    else:
        dirs = [baseq2_dir]

    count = 0
    total_bytes = 0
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
                    skipped += 1
                    continue
                total_bytes += os.path.getsize(full)
                os.remove(full)
                count += 1

    return {"count": count, "bytes": total_bytes, "skipped": skipped}


def _walk_and_copy(staging_dir: str, out_dir: Path, exts: set, subdirs: list = None):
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


def _sync_blob(out_dir: Path):
    from model.paths import get_resolver

    src = get_resolver().blob_shadow_src()
    dst = get_resolver().blob_shadow_dst()

    if not src.exists():
        print(f"  [BLOB] blob shadow assets not found at {src}")
        return

    count = 0
    for f in src.iterdir():
        if not f.is_file():
            continue
        if f.suffix.lower() in SKIP_EXTS:
            continue
        dst_dir = dst / f.name
        os.makedirs(dst, exist_ok=True)
        shutil.copy2(str(f), str(dst_dir))
        count += 1

    print(f"  [BLOB] Copied {count} files -> {dst}")


ALL_FORMATS = tuple(FLAG_TO_FORMAT.keys())


def cmd_sync(flags: dict):
    staging_dir = str(config.cfg.ASSETS_DIR)
    is_remove = flags.get("remove", False)

    has_flags = any(flags.get(k) for k in ALL_FORMATS + ("cfg", "bench", "core", "atlas", "blob", "flare"))
    if not has_flags:
        print("Error: sync requires a format flag (e.g. --wal, --adpcm, --core)")
        sys.exit(1)

    if is_remove:
        _cmd_sync_remove(flags)
    else:
        _cmd_sync_copy(flags)

    if flags.get("lowercase"):
        if config.cfg.QUAKE2_DIR.exists():
            lowercase_tree(str(config.cfg.QUAKE2_DIR))
            print("[SYNC] Lowercase applied.")

    if not is_remove:
        _audit_bsplite(config.cfg.QUAKE2_DIR)

    print("[SYNC] Done.")


def _cmd_sync_remove(flags: dict):
    out_dir = config.cfg.QUAKE2_DIR
    r = _remove_one_mirror(flags, out_dir)
    if r and r["count"]:
        line = f"  Removed {r['count']} files"
        if r["bytes"]:
            line += f" ({report.human_size(r['bytes'])})"
        if r["skipped"]:
            line += f", {r['skipped']} skipped (protected)"
        print(line)


def _remove_one_mirror(flags: dict, out_dir: Path) -> dict | None:
    if not out_dir.exists():
        return None

    total = {"count": 0, "bytes": 0, "skipped": 0}

    def _accum(r):
        if r:
            total["count"] += r["count"]
            total["bytes"] += r["bytes"]
            total["skipped"] += r["skipped"]

    tex_keys = [g.name for g in TEX_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in tex_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _accum(_remove_from_mirror(out_dir, exts))

    snd_keys = [g.name for g in SND_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in snd_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _accum(_remove_from_mirror(out_dir, exts, list(MIRROR_AUDIO_SUBDIRS)))

    vid_keys = [g.name for g in VID_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in vid_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _accum(_remove_from_mirror(out_dir, exts, list(MIRROR_VIDEO_SUBDIRS)))

    if flags.get("ent"):
        _accum(_remove_from_mirror(out_dir, {".ent"}, list(MIRROR_MAP_SUBDIRS)))
    if flags.get("bsplite"):
        _accum(_remove_from_mirror(out_dir, {".bsplite", ".light"}, list(MIRROR_MAP_SUBDIRS)))

    if flags.get("core"):
        _core_files(out_dir, "remove")

    if total["count"]:
        print(f"  {out_dir.name}: removed {total['count']} files ({report.human_size(total['bytes'])}{', '+str(total['skipped'])+' skipped' if total['skipped'] else ''})")

    return total


def _cmd_sync_copy(flags: dict):
    out_dir = config.cfg.QUAKE2_DIR
    staging_dir = str(config.cfg.ASSETS_DIR)

    tex_keys = [g.name for g in TEX_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in tex_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts)

    snd_keys = [g.name for g in SND_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in snd_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, list(MIRROR_AUDIO_SUBDIRS))

    vid_keys = [g.name for g in VID_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in vid_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, list(MIRROR_VIDEO_SUBDIRS))

    if flags.get("ent"):
        _walk_and_copy(staging_dir, out_dir, {".ent"}, list(MIRROR_MAP_SUBDIRS))
    if flags.get("flare"):
        _walk_and_copy(staging_dir, out_dir, {".flare"}, list(MIRROR_MAP_SUBDIRS))
    if flags.get("bsplite"):
        _walk_and_copy(staging_dir, out_dir, {".bsplite", ".light"}, list(MIRROR_MAP_SUBDIRS))

    if flags.get("atlas"):
        _sync_atlas(out_dir, staging_dir)

    if flags.get("blob"):
        _sync_blob(out_dir)

    if flags.get("cfg"):
        cmd_sync_cfg()

    if flags.get("bench"):
        _sync_benchmarks(out_dir)

    if flags.get("core") or (not flags.get("cfg") and not flags.get("bench")):
        _core_files(out_dir, "copy")


def _sync_atlas(out_dir: Path, staging_dir: str):
    pics_src = os.path.join(staging_dir, "pics")
    pics_dst = os.path.join(str(out_dir), "baseq2", "pics")
    os.makedirs(pics_dst, exist_ok=True)

    def_file = os.path.join(pics_src, "ui_atlas.def")
    if not os.path.isfile(def_file):
        print("  [ATLAS] No ui_atlas.def found - run cook --atlas first")
        return

    shutil.copy2(def_file, pics_dst)
    print(f"  [ATLAS] Copied ui_atlas.def")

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

    copied = 0
    for name in atlas_names:
        best_src = None
        best_ext = None
        for ext in ATLAS_FORMAT_PRIORITY:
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
            print(f"  [ATLAS] No file found for '{name}' (tried {ATLAS_FORMAT_PRIORITY})")

    print(f"  [ATLAS] Synced {copied} atlas textures")


def _audit_bsplite(out_dir: Path):
    """Warn when the mirror has a .bsplite map whose external .light is missing.

    The .bsp -> .bsplite fallback loads a bsplite with an empty LUMP_LIGHTING,
    so without the sibling .light the map has no lightmap data and the engine
    must fall back to fullbright. Surfacing this avoids silent lightloss /
    startup crashes due to a desynced mirror.
    """
    maps_dir = out_dir / "baseq2/maps"
    if not maps_dir.is_dir():
        return

    orphans = []
    for f in maps_dir.iterdir():
        if f.suffix.lower() != ".bsplite":
            continue
        light = maps_dir / (f.stem + ".light")
        if not light.exists():
            orphans.append(f.name)

    if orphans:
        print(f"  [BSPLITE] {len(orphans)} .bsplite map(s) WITHOUT a matching .light "
              f"(will render fullbright): {', '.join(sorted(orphans))}")
        print("           Run `./mkdc sync --bsplite` (and `./mkdc cook --bsplite`) to pair them.")


def _sync_benchmarks(out_dir: Path):
    src_dir = config.cfg.BENCHMAPS_DIR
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
    parser.add_argument("--lowercase", action="store_true")
    parser.add_argument("--remove", action="store_true", help="Delete matching files from mirror instead of copying")
    parser.add_argument("--q2", action="store_true", help=argparse.SUPPRESS)
    for name in ALL_FORMATS:
        if name == "q2":
            continue
        parser.add_argument(f"--{name}", action="store_true", help=f"Sync .{name} files")
    parser.add_argument("--core", action="store_true", help="Engine-critical files")
    parser.add_argument("--atlas", action="store_true", help="Sync UI atlas")
    parser.add_argument("--cfg", action="store_true", help="Inject configs")
    parser.add_argument("--bench", action="store_true", help="Copy benchmark maps")
    parser.add_argument("--blob-shadows", action="store_true", help="Copy blob shadow assets directly from q2stuff")
    args = parser.parse_args()
    cmd_sync(vars(args))


if __name__ == "__main__":
    main()
