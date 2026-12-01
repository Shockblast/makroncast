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


CORE_FILES_DEFAULT = [
    "default.cfg",
    "maps.lst",
    "pics/colormap.pcx",
    "pics/conchars.pcx",
    "textures/glow.list",
]
# Kept as alias: former hardcoded name. New code should call _load_core_files().
CORE_FILES = CORE_FILES_DEFAULT


def _load_core_files() -> list:
    """Read core.txt manifest, falling back to the built-in list.

    M0.4: externalizes CORE_FILES without changing behavior when the
    manifest is missing (doctor M1.5 will warn in that case).
    """
    try:
        from model.paths import get_resolver
        manifest = get_resolver().core_manifest()
    except Exception:
        return list(CORE_FILES_DEFAULT)
    if not manifest.exists():
        return list(CORE_FILES_DEFAULT)
    try:
        from lib.manifest import parse_manifest
        files = [pat for pat, is_exclude in parse_manifest(str(manifest)) if not is_exclude]
        return files or list(CORE_FILES_DEFAULT)
    except Exception:
        return list(CORE_FILES_DEFAULT)


def _ext_set_for_flags(flags: dict) -> set:
    exts = set()
    for flag_key, group in FLAG_TO_FORMAT.items():
        if flags.get(flag_key):
            exts |= group.extensions
    return exts


def _copy_file(src: str, dst: str):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def _core_files(out_dir: Path, action: str = "copy", dry: bool = False):
    staging_dir = str(config.cfg.ASSETS_DIR)
    baseq2_dir = out_dir / "baseq2"
    if not dry:
        baseq2_dir.mkdir(parents=True, exist_ok=True)

    core_files = _load_core_files()
    tag = "CORE" if action == "copy" else "CORE-REMOVE"
    for rel in core_files:
        src = os.path.join(staging_dir, rel)
        dst = os.path.join(str(baseq2_dir), rel)
        if action == "copy":
            if not os.path.exists(src):
                # E.g. runtime-state names listed in core.txt (config.cfg)
                # or entries covered by sync --cfg: visible, not silent.
                print(f"  [{tag}] not in staging (skipped): {rel}")
                continue
            if not dry:
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)
        elif action == "remove":
            if os.path.exists(dst) and not dry:
                os.remove(dst)
    verb = "Would copy" if dry else ("Copied" if action == "copy" else "Removed")
    print(f"  [{tag}] {verb} {len(core_files)} engine files")


def _is_protected(rel_path: str) -> bool:
    rel_path = rel_path.replace("\\", "/")
    for pat in PROTECTED_PATTERNS:
        if fnmatch.fnmatch(rel_path, pat):
            return True
    return False


def _matches_any_ext(fname: str, exts: set) -> bool:
    """Suffix match supporting multi-dot extensions (e.g. .fusemap.json).
    Equivalent to splitext matching for single-dot extensions."""
    name = fname.lower()
    for e in exts:
        if e and name.endswith(e):
            return True
    return False


def _remove_from_mirror(out_dir: Path, exts: set, subdirs: list = None,
                        dry: bool = False):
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
                if not _matches_any_ext(f, exts):
                    continue
                full = os.path.join(root, f)
                rel = os.path.relpath(full, str(baseq2_dir))
                if _is_protected(rel):
                    skipped += 1
                    continue
                total_bytes += os.path.getsize(full)
                if not dry:
                    os.remove(full)
                count += 1

    return {"count": count, "bytes": total_bytes, "skipped": skipped}


def _walk_and_copy(staging_dir: str, out_dir: Path, exts: set, subdirs: list = None,
                   dry: bool = False):
    baseq2_dir = out_dir / "baseq2"
    if not dry:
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
                if not _matches_any_ext(f, exts):
                    continue
                count += 1
                if dry:
                    continue
                rel = os.path.relpath(os.path.join(root, f), staging_dir)
                src = os.path.join(root, f)
                dst = os.path.join(str(baseq2_dir), rel)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(src, dst)

    print(f"  {'Would copy' if dry else 'Copied'} {count} files matching {exts}")
    return count


def _is_flare_json(fname: str) -> bool:
    """Staged flare curation JSON (maps/<map>.json), not fusemap sidecars."""
    n = fname.lower()
    return n.endswith(".json") and not n.endswith(".fusemap.json")


def _walk_and_copy_flares(staging_dir: str, out_dir: Path, dry: bool = False):
    """Copy flare binaries + curated JSONs (engine + PC editor).

    Narrower than a blanket .json walk: *.fusemap.json sidecars belong
    to --mcbsp and are never dragged in by --flare.
    """
    maps_dir = os.path.join(staging_dir, "maps")
    baseq2_dir = out_dir / "baseq2"
    if not dry:
        baseq2_dir.mkdir(parents=True, exist_ok=True)
    if not os.path.isdir(maps_dir):
        print(f"  {'Would copy' if dry else 'Copied'} 0 flare files")
        return 0
    count = 0
    for root, _, files in os.walk(maps_dir):
        for f in files:
            if not (f.lower().endswith(".flare") or _is_flare_json(f)):
                continue
            count += 1
            if dry:
                continue
            rel = os.path.relpath(os.path.join(root, f), staging_dir)
            dst = os.path.join(str(baseq2_dir), rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(os.path.join(root, f), dst)
    print(f"  {'Would copy' if dry else 'Copied'} {count} flare files (.flare + curated .json)")
    return count


def _remove_flares(out_dir: Path, dry: bool = False) -> dict | None:
    baseq2_dir = out_dir / "baseq2"
    if not baseq2_dir.exists():
        return None
    maps_dir = baseq2_dir / "maps"
    if not maps_dir.exists():
        return {"count": 0, "bytes": 0, "skipped": 0}
    count = total_bytes = skipped = 0
    for root, _, files in os.walk(str(maps_dir)):
        for f in files:
            if not (f.lower().endswith(".flare") or _is_flare_json(f)):
                continue
            full = os.path.join(root, f)
            rel = os.path.relpath(full, str(baseq2_dir))
            if _is_protected(rel):
                skipped += 1
                continue
            total_bytes += os.path.getsize(full)
            if not dry:
                os.remove(full)
            count += 1
    return {"count": count, "bytes": total_bytes, "skipped": skipped}


def _drop_shadowed_bsp(out_dir: Path, dry: bool = False) -> int:
    """Delete mirror raw .bsp files shadowed by a .mcbsp sibling.

    The renderer prefers .bsp while collision prefers .mcbsp, so both
    would run against different data generations (see _audit_mcbsp).
    Runs only when --mcbsp syncs, so bench/dev raw maps without a
    .mcbsp sibling are never touched.
    """
    maps_dir = out_dir / "baseq2/maps"
    if not maps_dir.is_dir():
        return 0
    dropped = 0
    for f in maps_dir.iterdir():
        if f.suffix.lower() != ".bsp":
            continue
        if not (maps_dir / (f.stem + ".mcbsp")).exists():
            continue
        if _is_protected(f.name):
            continue
        if not dry:
            f.unlink()
        dropped += 1
    if dropped:
        print(f"  [MCBSP] {'Would drop' if dry else 'Dropped'} {dropped} "
              f"shadowed raw .bsp file(s) (a .mcbsp sibling wins)")
    return dropped


def _sync_blob(out_dir: Path, dry: bool = False):
    from model.paths import get_resolver

    src = get_resolver().blob_shadow_src()
    # B1: honor out_dir (used to ignore it and always write to the mirror).
    dst = out_dir / "baseq2" / "models" / "objects" / "blob_shadow"

    if not src.exists():
        print(f"  [BLOB] blob shadow assets not found at {src}")
        return

    count = 0
    for f in src.iterdir():
        if not f.is_file():
            continue
        if f.suffix.lower() in SKIP_EXTS:
            continue
        if dry:
            count += 1
            continue
        dst_dir = dst / f.name
        os.makedirs(dst, exist_ok=True)
        shutil.copy2(str(f), str(dst_dir))
        count += 1

    print(f"  [BLOB] {'Would copy' if dry else 'Copied'} {count} files -> {dst}")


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
        if flags.get("dry_run", False):
            print("[SYNC] Would lowercase mirror (skipped in --dry-run).")
        elif config.cfg.QUAKE2_DIR.exists():
            lowercase_tree(str(config.cfg.QUAKE2_DIR))
            print("[SYNC] Lowercase applied.")

    if not is_remove:
        _audit_mcbsp(config.cfg.QUAKE2_DIR)
        _audit_mcmd2(config.cfg.QUAKE2_DIR)

    print("[SYNC] Done.")


def _cmd_sync_remove(flags: dict):
    out_dir = config.cfg.QUAKE2_DIR
    dry = flags.get("dry_run", False)
    r = _remove_one_mirror(flags, out_dir, dry)
    if r and r["count"]:
        line = f"  {'Would remove' if dry else 'Removed'} {r['count']} files"
        if r["bytes"]:
            line += f" ({report.human_size(r['bytes'])})"
        if r["skipped"]:
            line += f", {r['skipped']} skipped (protected)"
        print(line)


def _remove_one_mirror(flags: dict, out_dir: Path, dry: bool = False) -> dict | None:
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
            _accum(_remove_from_mirror(out_dir, exts, dry=dry))

    snd_keys = [g.name for g in SND_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in snd_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _accum(_remove_from_mirror(out_dir, exts, list(MIRROR_AUDIO_SUBDIRS), dry=dry))

    vid_keys = [g.name for g in VID_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in vid_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _accum(_remove_from_mirror(out_dir, exts, list(MIRROR_VIDEO_SUBDIRS), dry=dry))

    if flags.get("ent"):
        _accum(_remove_from_mirror(out_dir, {".ent"}, list(MIRROR_MAP_SUBDIRS), dry=dry))
    if flags.get("flare") or flags.get("flares"):
        _accum(_remove_flares(out_dir, dry=dry))
    if flags.get("mcbsp"):
        _accum(_remove_from_mirror(out_dir, {".mcbsp", ".fusemap.json"},
                                   list(MIRROR_MAP_SUBDIRS), dry=dry))

    if flags.get("core"):
        _core_files(out_dir, "remove", dry=dry)

    if total["count"]:
        print(f"  {out_dir.name}: removed {total['count']} files ({report.human_size(total['bytes'])}{', '+str(total['skipped'])+' skipped' if total['skipped'] else ''})")

    return total


def _cmd_sync_copy(flags: dict, out_dir: Path | None = None):
    # B1: out_dir override for from-sources stage builds (sync/cdi.py).
    # None preserves the legacy behavior (mirror).
    if out_dir is None:
        out_dir = config.cfg.QUAKE2_DIR
    staging_dir = str(config.cfg.ASSETS_DIR)
    dry = flags.get("dry_run", False)

    tex_keys = [g.name for g in TEX_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in tex_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, dry=dry)

    snd_keys = [g.name for g in SND_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in snd_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, list(MIRROR_AUDIO_SUBDIRS), dry=dry)

    vid_keys = [g.name for g in VID_FORMAT_GROUPS if g.name != "q2"]
    if any(flags.get(k) for k in vid_keys):
        exts = _ext_set_for_flags(flags)
        if exts:
            _walk_and_copy(staging_dir, out_dir, exts, list(MIRROR_VIDEO_SUBDIRS), dry=dry)

    if flags.get("ent"):
        # No-op by design: entity fixes bake offline into the .mcbsp
        # (cook --mcbsp resolves mapfixes/<map>@<crc>.ent), so raw
        # .ent files no longer ship. The --remove path above still
        # cleans stale mirror copies.
        pass
    if flags.get("flare") or flags.get("flares"):
        # Binary for the engine + curated JSON for the PC editor.
        _walk_and_copy_flares(staging_dir, out_dir, dry=dry)
    if flags.get("mcbsp"):
        # Fusemap sidecars share the review loop (editor marks -> bake).
        _walk_and_copy(staging_dir, out_dir, {".mcbsp", ".fusemap.json"},
                       list(MIRROR_MAP_SUBDIRS), dry=dry)
        _drop_shadowed_bsp(out_dir, dry=dry)

    if flags.get("atlas"):
        _sync_atlas(out_dir, staging_dir, dry=dry)

    if flags.get("blob"):
        _sync_blob(out_dir, dry=dry)

    if flags.get("cfg"):
        cmd_sync_cfg(out_dir=out_dir, dry=dry)

    if flags.get("bench"):
        _sync_benchmarks(out_dir, dry=dry)

    if flags.get("core") or (not flags.get("cfg") and not flags.get("bench")):
        _core_files(out_dir, "copy", dry=dry)


def _sync_atlas(out_dir: Path, staging_dir: str, dry: bool = False):
    pics_src = os.path.join(staging_dir, "pics")
    pics_dst = os.path.join(str(out_dir), "baseq2", "pics")
    if not dry:
        os.makedirs(pics_dst, exist_ok=True)

    def_file = os.path.join(pics_src, "ui_atlas.def")
    if not os.path.isfile(def_file):
        print("  [ATLAS] No ui_atlas.def found - run cook --atlas first")
        return

    if not dry:
        shutil.copy2(def_file, pics_dst)
    print(f"  [ATLAS] {'Would copy' if dry else 'Copied'} ui_atlas.def")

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
            if not dry:
                shutil.copy2(best_src, dst)
            copied += 1
            print(f"  [ATLAS] {name}{best_ext}")
        else:
            print(f"  [ATLAS] No file found for '{name}' (tried {ATLAS_FORMAT_PRIORITY})")

    print(f"  [ATLAS] {'Would sync' if dry else 'Synced'} {copied} atlas textures")


def _audit_mcbsp(out_dir: Path):
    """Warn when a raw .bsp coexists with a .mcbsp for the same map.

    The renderer prefers the .bsp (primary hit) while collision prefers
    the .mcbsp, so both would run against different data generations.
    Regular maps should ship ONLY as .mcbsp; keep raw .bsp files out of
    the mirror unless they are bench/dev maps without a .mcbsp sibling.
    """
    maps_dir = out_dir / "baseq2/maps"
    if not maps_dir.is_dir():
        return

    shadows = []
    for f in maps_dir.iterdir():
        if f.suffix.lower() != ".bsp":
            continue
        if (maps_dir / (f.stem + ".mcbsp")).exists():
            shadows.append(f.name)

    if shadows:
        print(f"  [MCBSP] {len(shadows)} raw .bsp map(s) SHADOWING a .mcbsp "
              f"(renderer/collision would disagree): {', '.join(sorted(shadows))}")
        print("          Remove the stale .bsp files from the mirror.")


def _audit_mcmd2(out_dir: Path):
    """Warn when a mirror .mcmd2 is older than its .md2 sibling.

    The engine prefers .mcmd2 over .md2, so a stale cook silently wins
    over fresh sources. Re-bake with `./mkdc cook --mcmd2 --force
    --name <stem>`. (Both files coexisting is normal; only staleness
    is reported.)
    """
    baseq2_dir = out_dir / "baseq2"
    if not baseq2_dir.is_dir():
        return

    stale = []
    for root, _dirs, files in os.walk(str(baseq2_dir)):
        for f in files:
            if not f.lower().endswith(".mcmd2"):
                continue
            md2 = os.path.join(root, f[:-len(".mcmd2")] + ".md2")
            mcmd2 = os.path.join(root, f)
            if os.path.exists(md2) and os.path.getmtime(mcmd2) < os.path.getmtime(md2):
                stale.append(os.path.relpath(mcmd2, str(baseq2_dir)))

    if stale:
        print(f"  [MCMD2] {len(stale)} stale .mcmd2 file(s) older than "
              f"their .md2 (engine prefers .mcmd2): {', '.join(sorted(stale))}")
        print("          Re-bake with ./mkdc cook --mcmd2 --force.")


def _sync_benchmarks(out_dir: Path, dry: bool = False):
    src_dir = config.cfg.BENCHMAPS_DIR
    dst_dir = out_dir / "baseq2/maps"
    staging_maps = Path(config.cfg.ASSETS_DIR) / "maps"
    if not src_dir.exists():
        print("  [BENCH] No benchmark maps found")
        return
    if not dry:
        dst_dir.mkdir(parents=True, exist_ok=True)
        staging_maps.mkdir(parents=True, exist_ok=True)
    count = 0
    for f in sorted(src_dir.iterdir()):
        if f.suffix == ".dm2":
            # Demos have no bake step; ship raw into demos/ (the engine's
            # `demo` command reads baseq2/demos/<name>.dm2, not maps/).
            demos_dir = out_dir / "baseq2" / "demos"
            if not dry:
                demos_dir.mkdir(parents=True, exist_ok=True)
                shutil.copy2(str(f), str(demos_dir / f.name))
            count += 1
            continue
        if f.suffix != ".bsp":
            continue
        # Stage a cookable copy first: cook --mcbsp bakes from staging
        # and rewrites texinfo names (e.g. dedup textures/common/), which
        # a raw mirror copy would miss (stale per-folder names turn into
        # missing textures after dedup).
        if not dry:
            staged = staging_maps / f.name
            if not staged.exists() or f.stat().st_mtime > staged.stat().st_mtime:
                shutil.copy2(str(f), str(staged))
        baked = staging_maps / (f.stem + ".mcbsp")
        use_baked = baked.exists() and baked.stat().st_mtime >= f.stat().st_mtime
        if use_baked:
            # Ship ONLY the bake: a raw .bsp alongside would shadow it
            # (renderer prefers .bsp, collision prefers .mcbsp -- see
            # _audit_mcbsp). Fall back to raw while unbaked.
            if not dry:
                stale = dst_dir / f.name
                if stale.exists():
                    stale.unlink()
                shutil.copy2(str(baked), str(dst_dir / baked.name))
            count += 1
        else:
            if not dry:
                shutil.copy2(str(f), str(dst_dir / f.name))
            else:
                print(f"  [BENCH] {f.name}: no bake yet (cook --mcbsp --name {f.stem})")
            count += 1
    print(f"  [BENCH] {'Would copy' if dry else 'Copied'} {count} benchmark files")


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
    parser.add_argument("--bench", action="store_true", help="Copy benchmark maps + demos (demos/ -> baseq2/demos/)")
    parser.add_argument("--blob-shadows", action="store_true", help="Copy blob shadow assets directly from q2stuff")
    args = parser.parse_args()
    cmd_sync(vars(args))


if __name__ == "__main__":
    main()
