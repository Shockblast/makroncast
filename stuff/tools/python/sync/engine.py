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
    SKIP_EXTS, PROTECTED_PATTERNS, STANDALONE_PICS,
    VMU_ICON_PICS, VMU_ICON_EXT,
    VMU_LCD_ALL, VMU_LCD_EXT,
    MIRROR_AUDIO_SUBDIRS, MIRROR_VIDEO_SUBDIRS,
)
from model.music import is_music_skipped
from sync.views import (
    DEFAULT_VIEW, SYNC_GROUP_ORDER, PICS_METADATA, ATLAS_DEF,
    FUSEMAP_JSON_SUFFIX, get_view, other_view, parse_only,
)


CORE_FILES_DEFAULT = [
    "default.cfg",
    "maps.lst",
    "pics/colormap.pcx",
    "pics/conchars.pcx",
    "textures/glow.list",
]


def _load_core_files() -> list:
    """Read core.txt manifest, falling back to the built-in list."""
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


# ── Incremental copy plumbing ──────────────────────────────────────

def _view_same_file(src: str, dst: str) -> bool:
    """True when dst already holds src (size + mtime match, like make)."""
    try:
        ss = os.stat(src)
        ds = os.stat(dst)
    except OSError:
        return False
    return ss.st_size == ds.st_size and ss.st_mtime_ns == ds.st_mtime_ns


def _view_copy_pairs(pairs, tag: str, dry: bool = False) -> dict:
    """Incremental copy of (src, dst) pairs; prints one summary line."""
    copied = unchanged = 0
    copied_bytes = 0
    for src, dst in pairs:
        if not os.path.isfile(src):
            continue
        if _view_same_file(src, dst):
            unchanged += 1
            continue
        copied += 1
        try:
            copied_bytes += os.path.getsize(src)
        except OSError:
            pass
        if dry:
            continue
        parent = os.path.dirname(dst)
        if parent:
            os.makedirs(parent, exist_ok=True)
        shutil.copy2(src, dst)

    if dry:
        line = f"  [{tag}] Would copy {copied} file(s)"
    else:
        line = f"  [{tag}] Copied {copied} file(s)"
    if unchanged:
        line += f" ({unchanged} unchanged)"
    if copied:
        line += f" | {report.human_size(copied_bytes)}"
    print(line)
    return {"copied": copied, "unchanged": unchanged, "bytes": copied_bytes}


def _view_iter_files(staging_dir: str, subdirs=None):
    """Yield (abs_src, staging-relative-posix-path) under staging."""
    roots = ([os.path.join(staging_dir, s) for s in subdirs]
             if subdirs else [staging_dir])
    for base in roots:
        if not os.path.isdir(base):
            continue
        for root, _dirs, files in os.walk(base):
            for f in files:
                full = os.path.join(root, f)
                rel = os.path.relpath(full, staging_dir).replace("\\", "/")
                yield full, rel


def _view_dst(out_dir: Path, rel: str) -> str:
    return os.path.join(str(out_dir), "baseq2", rel.replace("\\", "/"))


def _view_prune(out_dir: Path, tag: str, keep_rels, exts, dry: bool = False,
                subdirs=None, allow=None) -> int:
    """Remove files under out_dir/baseq2 owned by a group but not kept.

    Only files whose extension is in `exts` are candidates, so shared
    mirror products of the other platform/view are never touched. Files
    matching PROTECTED_PATTERNS are skipped unless `allow(rel)` says the
    caller explicitly owns that path.
    """
    baseq2 = out_dir / "baseq2"
    if not baseq2.is_dir():
        return 0
    keep = set(keep_rels)
    exts = {e.lower() for e in exts}
    roots = ([baseq2 / s for s in subdirs] if subdirs else [baseq2])
    pruned = 0
    for root in roots:
        if not root.is_dir():
            continue
        for dirpath, _dirs, files in os.walk(str(root)):
            for f in files:
                full = os.path.join(dirpath, f)
                rel = os.path.relpath(full, str(baseq2)).replace("\\", "/")
                if rel in keep:
                    continue
                if os.path.splitext(f)[1].lower() not in exts:
                    continue
                if allow is not None:
                    if not allow(rel):
                        continue
                elif _is_protected(rel):
                    continue
                if not dry:
                    try:
                        os.remove(full)
                    except OSError:
                        continue
                pruned += 1
    if pruned:
        print(f"  [{tag}] {'Would prune' if dry else 'Pruned'} {pruned} stale file(s)")
    return pruned


# ── Product resolvers (one product per logical asset) ──────────────

def _view_atlas_names(def_path: str) -> list:
    names = []
    try:
        with open(def_path) as fh:
            for line in fh:
                parts = line.strip().split()
                if len(parts) >= 2 and parts[0] == "atlas":
                    names.append(parts[1])
    except OSError:
        return []
    return names


def _view_resolve_textures(view, out_dir: Path, staging_dir: str, dry: bool,
                           prune: bool = False, prune_other: bool = False):
    """All cooked textures in view.texture_ext except pics/ (own resolver)."""
    pairs = []
    keep = set()
    for src, rel in _view_iter_files(staging_dir):
        if rel.startswith("pics/"):
            continue
        ext = os.path.splitext(rel)[1].lower()
        if ext in SKIP_EXTS or ext != view.texture_ext:
            continue
        pairs.append((src, _view_dst(out_dir, rel)))
        keep.add(rel)
    _view_copy_pairs(pairs, "TEX", dry)
    if prune:
        exts = {view.texture_ext}
        if prune_other:
            exts.add(other_view(view).texture_ext)
        _view_prune(out_dir, "TEX", keep, exts, dry=dry,
                    allow=lambda rel: not rel.startswith("pics/"))


def _view_resolve_pics(view, out_dir: Path, staging_dir: str, dry: bool,
                       prune: bool = False, prune_other: bool = False):
    """UI atlas textures + standalone pics + metadata only (no loose duplicates)."""
    pics_src = os.path.join(staging_dir, "pics")
    ext = view.texture_ext
    pairs = []
    keep = set()

    def add(rel: str, required: bool = False):
        src = os.path.join(staging_dir, rel)
        if os.path.isfile(src):
            pairs.append((src, _view_dst(out_dir, rel)))
        elif required:
            print(f"  [PICS] WARN missing {rel} (run cook with {ext[1:]})")

    def_path = os.path.join(pics_src, ATLAS_DEF)
    atlas_names = _view_atlas_names(def_path) if os.path.isfile(def_path) else []
    if not atlas_names:
        print(f"  [PICS] WARN {ATLAS_DEF} not found/empty in staging "
              f"(run cook --atlas); copying standalone pics only")
    for name in atlas_names:
        rel = f"pics/{name}{ext}"
        keep.add(rel)
        add(rel, required=True)
    for name in sorted(STANDALONE_PICS):
        rel = f"pics/{name}{ext}"
        keep.add(rel)
        add(rel, required=True)
    for meta in PICS_METADATA:
        rel = f"pics/{meta}"
        keep.add(rel)
        add(rel)
    if view.name == "dc":
        # Raw VMU save icon frames (fs_vmu.c loads them when writing a save)
        # and VMU LCD screen icons (loaded on demand by the engine).
        for name in VMU_ICON_PICS:
            rel = f"pics/{name}{VMU_ICON_EXT}"
            keep.add(rel)
            add(rel, required=True)
        for _src, name in VMU_LCD_ALL:
            rel = f"pics/{name}{VMU_LCD_EXT}"
            keep.add(rel)
            add(rel, required=True)
    _view_copy_pairs(pairs, "PICS", dry)
    if prune and atlas_names:
        exts = {ext}
        if view.name == "dc":
            exts.add(VMU_ICON_EXT)
            exts.add(VMU_LCD_EXT)
        if prune_other:
            exts.add(other_view(view).texture_ext)
        _view_prune(out_dir, "PICS", keep, exts, dry=dry, subdirs=["pics"])


def _view_resolve_models(view, out_dir: Path, staging_dir: str, dry: bool,
                         prune: bool = False, mcmd2: bool = False):
    """One product per model: MD2 by default; with mcmd2, mcmd2 > md2.
    Plus glowmask/sp2 sidecars."""
    all_model_exts = (".mcmd2", ".md2")
    model_order = ((".mcmd2", ".md2") if mcmd2 else view.model_order)
    by_base = {}
    sidecars = {}
    sprites = []
    ignored_mcmd = 0
    for src, rel in _view_iter_files(staging_dir):
        ext = os.path.splitext(rel)[1].lower()
        if ext in SKIP_EXTS:
            continue
        if ext == ".mcmd2" and not mcmd2:
            ignored_mcmd += 1
            continue
        if ext in model_order:
            base = rel[:-len(ext)]
            by_base.setdefault(base, {})[ext] = (src, rel)
        elif ext == ".sp2":
            sprites.append((src, _view_dst(out_dir, rel)))
        elif ext == ".glowmask":
            base = rel[:-len(".glowmask")]
            sidecars[base] = (src, rel)

    if ignored_mcmd:
        print(f"  [MODELS] Ignoring {ignored_mcmd} .mcmd2 file(s) "
              f"(MD2-only default; use ./mkdc sync --mcmd2)")

    pairs = []
    keep = set()
    selected = {}
    stale = []
    for base, by_ext in by_base.items():
        for ext in model_order:
            if ext in by_ext:
                src, rel = by_ext[ext]
                pairs.append((src, _view_dst(out_dir, rel)))
                keep.add(rel)
                selected[base] = ext
                if ext == ".mcmd2" and ".md2" in by_ext:
                    md2_src = by_ext[".md2"][0]
                    if os.path.getmtime(src) < os.path.getmtime(md2_src):
                        stale.append(rel)
                break
    for base in selected:
        if base in sidecars:
            src, rel = sidecars[base]
            pairs.append((src, _view_dst(out_dir, rel)))
            keep.add(rel)
    for src, dst in sprites:
        pairs.append((src, dst))
        keep.add(os.path.relpath(dst, os.path.join(str(out_dir), "baseq2")).replace("\\", "/"))
    _view_copy_pairs(pairs, "MODELS", dry)

    # Keep the one-product-per-model invariant in the output too: a stale
    # sibling (e.g. an old .mcmd2 shadowing a newly selected .md2) would be
    # preferred by the engine.
    dropped = 0
    for base, chosen in selected.items():
        for other in all_model_exts:
            if other == chosen:
                continue
            if other == ".mcmd2" and not mcmd2:
                continue    # default MD2-only sweep below removes all
            stale_dst = out_dir / "baseq2" / (base + other)
            if stale_dst.exists():
                if not dry:
                    stale_dst.unlink()
                dropped += 1
    if not mcmd2:
        baseq2 = out_dir / "baseq2"
        if baseq2.is_dir():
            for dirpath, _dirs, files in os.walk(str(baseq2)):
                for f in files:
                    if not f.lower().endswith(".mcmd2"):
                        continue
                    stale_dst = os.path.join(dirpath, f)
                    if dry:
                        dropped += 1
                    else:
                        try:
                            os.remove(stale_dst)
                            dropped += 1
                        except OSError:
                            pass
    if dropped:
        print(f"  [MODELS] {'Would drop' if dry else 'Dropped'} {dropped} "
              f"stale sibling model file(s)")
    if prune:
        _view_prune(out_dir, "MODELS", keep,
                    set(all_model_exts) | {".glowmask", ".sp2"}, dry=dry)
    if mcmd2:
        for rel in sorted(stale):
            print(f"  [MODELS] WARN stale .mcmd2 older than its .md2: {rel} "
                  f"(re-bake with ./mkdc cook --mcmd2 --force)")


def _drop_shadowed_bsp(out_dir: Path, dry: bool = False) -> int:
    """Delete output raw .bsp files shadowed by a .mcbsp sibling."""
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


def _view_resolve_maps(view, out_dir: Path, staging_dir: str, dry: bool,
                       include_fusemap: bool = False, prune: bool = False):
    """One product per map (mcbsp > bsp) + compiled flares (+ PC editor JSON)."""
    by_base = {}
    flares = []
    curated = []
    fusemap = []
    keep = set()
    for src, rel in _view_iter_files(staging_dir, ["maps"]):
        low = rel.lower()
        if low.endswith(FUSEMAP_JSON_SUFFIX):
            if include_fusemap:
                fusemap.append((src, _view_dst(out_dir, rel)))
                keep.add(rel)
            continue
        ext = os.path.splitext(rel)[1].lower()
        if ext == ".json":
            if view.flare_json:
                curated.append((src, _view_dst(out_dir, rel)))
                keep.add(rel)
        elif ext in view.map_order:
            base = rel[:-len(ext)]
            by_base.setdefault(base, {})[ext] = (src, rel)
        elif ext == ".flare":
            flares.append((src, _view_dst(out_dir, rel)))
            keep.add(rel)

    pairs = []
    selected = {}
    for base, by_ext in by_base.items():
        for ext in view.map_order:
            if ext in by_ext:
                src, rel = by_ext[ext]
                pairs.append((src, _view_dst(out_dir, rel)))
                keep.add(rel)
                selected[base] = ext
                break
    _view_copy_pairs(pairs, "MAPS", dry)
    # Original Quake II demos (staging/demos/*.dm2) are stock game content,
    # not bench/stress material: ship them with the maps group. Mirror-only
    # recordings in baseq2/demos/ are never pruned here.
    demo_pairs = []
    staging_demos = Path(staging_dir) / "demos"
    if staging_demos.is_dir():
        for f in sorted(staging_demos.iterdir()):
            if f.is_file() and f.suffix.lower() == ".dm2":
                demo_pairs.append(
                    (str(f), str(out_dir / "baseq2" / "demos" / f.name)))
    _view_copy_pairs(demo_pairs, "DEMOS", dry)
    _view_copy_pairs(flares, "FLARE", dry)
    if view.flare_json:
        _view_copy_pairs(curated, "FLARE-JSON", dry)
    if include_fusemap:
        _view_copy_pairs(fusemap, "FUSEMAP-JSON", dry)
    if prune:
        _view_prune(out_dir, "MAPS", keep,
                    set(view.map_order) | {".flare", ".json", ".ent"},
                    dry=dry, subdirs=["maps"])

    # One product per map in the output too: drop the losing sibling so the
    # renderer and collision always load the same map generation.
    dropped = 0
    for base, chosen in selected.items():
        for other in view.map_order:
            if other == chosen:
                continue
            stale_dst = out_dir / "baseq2" / (base + other)
            if stale_dst.exists():
                if not dry:
                    stale_dst.unlink()
                dropped += 1
    if dropped:
        print(f"  [MAPS] {'Would drop' if dry else 'Dropped'} {dropped} "
              f"stale sibling map file(s)")
    _drop_shadowed_bsp(out_dir, dry=dry)


def _view_resolve_audio(view, out_dir: Path, staging_dir: str, dry: bool,
                        prune: bool = False, prune_other: bool = False):
    exts = {e.lower() for e in view.audio_exts}
    pairs = []
    keep = set()
    for src, rel in _view_iter_files(staging_dir, list(MIRROR_AUDIO_SUBDIRS)):
        ext = os.path.splitext(rel)[1].lower()
        if ext in SKIP_EXTS:
            continue
        if rel.replace("\\", "/").lower().startswith("music/") \
                and is_music_skipped(rel):
            continue
        allowed = ext in exts
        # Both renderers/backends play music from .adpcm only (PC decodes
        # ADPCM to PCM16 for OpenAL; Vorbis was retired). The PC view keeps
        # wav+ogg sources, but must also ship music/.adpcm or fresh PC
        # mirrors have no playable soundtrack.
        if not allowed and view.name == "pc" and ext == ".adpcm" \
                and rel.replace("\\", "/").lower().startswith("music/"):
            allowed = True
        if not allowed:
            continue
        pairs.append((src, _view_dst(out_dir, rel)))
        keep.add(rel)
    _view_copy_pairs(pairs, "AUDIO", dry)
    if prune:
        prune_exts = set(exts)
        if prune_other:
            prune_exts |= {e.lower() for e in other_view(view).audio_exts}
        _view_prune(out_dir, "AUDIO", keep, prune_exts, dry=dry,
                    subdirs=list(MIRROR_AUDIO_SUBDIRS))


def _view_resolve_video(view, out_dir: Path, staging_dir: str, dry: bool,
                        prune: bool = False, prune_other: bool = False):
    exts = {e.lower() for e in view.video_exts}
    pairs = []
    keep = set()
    for src, rel in _view_iter_files(staging_dir, list(MIRROR_VIDEO_SUBDIRS)):
        ext = os.path.splitext(rel)[1].lower()
        if ext in SKIP_EXTS or ext not in exts:
            continue
        pairs.append((src, _view_dst(out_dir, rel)))
        keep.add(rel)
    _view_copy_pairs(pairs, "VIDEO", dry)
    if prune:
        prune_exts = set(exts)
        if prune_other:
            prune_exts |= {e.lower() for e in other_view(view).video_exts}
        _view_prune(out_dir, "VIDEO", keep, prune_exts, dry=dry,
                    subdirs=list(MIRROR_VIDEO_SUBDIRS))


def _view_sync_benchmarks(view, out_dir: Path, dry: bool):
    """Stage bench sources, ship bench-local demos, resolve bench maps."""
    src_dir = config.cfg.BENCHMAPS_DIR
    dst_maps = out_dir / "baseq2" / "maps"
    dst_demos = out_dir / "baseq2" / "demos"
    staging_maps = Path(config.cfg.ASSETS_DIR) / "maps"
    if not src_dir.exists():
        print("  [BENCH] No benchmark maps found")
        return
    if not dry:
        dst_maps.mkdir(parents=True, exist_ok=True)
        staging_maps.mkdir(parents=True, exist_ok=True)

    demos = []
    bench_bsps = []
    for f in sorted(src_dir.iterdir()):
        if f.suffix.lower() == ".dm2":
            demos.append((str(f), str(dst_demos / f.name)))
        elif f.suffix.lower() == ".bsp":
            bench_bsps.append(f)
    _view_copy_pairs(demos, "BENCH-DEMO", dry)

    map_pairs = []
    for f in bench_bsps:
        staged_bsp = staging_maps / f.name
        if not dry and (not staged_bsp.exists()
                        or f.stat().st_mtime > staged_bsp.stat().st_mtime):
            shutil.copy2(str(f), str(staged_bsp))
        baked = staging_maps / (f.stem + ".mcbsp")
        use_baked = baked.exists() and baked.stat().st_mtime >= f.stat().st_mtime
        if use_baked:
            map_pairs.append((str(baked), str(dst_maps / baked.name)))
            if not dry:
                stale = dst_maps / f.name
                if stale.exists():
                    stale.unlink()
        else:
            map_pairs.append((str(f), str(dst_maps / f.name)))
            if not dry:
                stale = dst_maps / baked.name
                if stale.exists():
                    stale.unlink()
    _view_copy_pairs(map_pairs, "BENCH", dry)


# ── View sync entry point ───────────────────────────────────────────

def sync_view(view_name: str = DEFAULT_VIEW, out_dir=None, groups=None,
              dry_run: bool = False, include_fusemap: bool = False,
              lowercase=None, prune: bool = False, prune_other: bool = False,
              mcmd2: bool = False):
    """Sync one canonical asset view (dc/pc) to the mirror or an out_dir.

    MD2 is the default model product; mcmd2=True opts into .mcmd2 when
    present (falling back to .md2)."""
    view = get_view(view_name)
    if groups is None:
        selected = set(SYNC_GROUP_ORDER)
    elif isinstance(groups, str):
        selected = set(parse_only(groups))
    else:
        selected = {str(g).strip().lower() for g in groups}
        unknown = selected - set(SYNC_GROUP_ORDER)
        if unknown:
            raise ValueError("unknown sync group(s): " + ", ".join(sorted(unknown)))
    order = tuple(g for g in SYNC_GROUP_ORDER if g in selected)

    if out_dir is None:
        out_dir = config.cfg.QUAKE2_DIR
    out_dir = Path(out_dir)
    staging_dir = str(config.cfg.ASSETS_DIR)
    is_mirror = out_dir.resolve() == config.cfg.QUAKE2_DIR.resolve()

    print(f"[SYNC] view={view.name} groups={','.join(order) or '-'} "
          f"-> {out_dir}{' (dry-run)' if dry_run else ''}")

    if prune_other:
        prune = True
    for group in order:
        if group == "textures":
            _view_resolve_textures(view, out_dir, staging_dir, dry_run,
                                   prune=prune, prune_other=prune_other)
        elif group == "pics":
            _view_resolve_pics(view, out_dir, staging_dir, dry_run,
                               prune=prune, prune_other=prune_other)
        elif group == "models":
            _view_resolve_models(view, out_dir, staging_dir, dry_run,
                                 prune=prune, mcmd2=mcmd2)
        elif group == "maps":
            _view_resolve_maps(view, out_dir, staging_dir, dry_run, include_fusemap,
                               prune=prune)
        elif group == "audio":
            _view_resolve_audio(view, out_dir, staging_dir, dry_run,
                                prune=prune, prune_other=prune_other)
        elif group == "video":
            _view_resolve_video(view, out_dir, staging_dir, dry_run,
                                prune=prune, prune_other=prune_other)
        elif group == "core":
            _core_files(out_dir, "copy", dry=dry_run)
        elif group == "cfg":
            cmd_sync_cfg(out_dir=out_dir, dry=dry_run)
        elif group == "bench":
            _view_sync_benchmarks(view, out_dir, dry_run)

    if lowercase is None:
        lowercase = view.lowercase and is_mirror
    if lowercase:
        if dry_run:
            print("[SYNC] Would lowercase output tree (skipped in --dry-run).")
        elif out_dir.exists():
            lowercase_tree(str(out_dir))
            print("[SYNC] Lowercase applied.")

    if is_mirror and not dry_run:
        _audit_mcbsp(out_dir)
        if mcmd2:
            _audit_mcmd2(out_dir)

    print("[SYNC] Done.")


def cmd_sync(flags: dict):
    """Flags-dict wrapper for pipeline callers.

    {"view": "dc"|"pc", "only": "models,pics"|None, "dry_run": bool,
     "out_dir": Path|None, "fusemap_json": bool, "lowercase": bool|None,
     "mcmd2": bool}
    """
    try:
        sync_view(flags.get("view", DEFAULT_VIEW),
                  out_dir=flags.get("out_dir"),
                  groups=flags.get("only"),
                  dry_run=bool(flags.get("dry_run", False)),
                  include_fusemap=bool(flags.get("fusemap_json", False)),
                  lowercase=flags.get("lowercase"),
                  prune=bool(flags.get("prune", False)),
                  prune_other=bool(flags.get("prune_other", False)),
                  mcmd2=bool(flags.get("mcmd2", False)))
    except ValueError as exc:
        print(f"Error: {exc}")
        sys.exit(1)


# ── Post-sync audits (mirror invariants) ───────────────────────────

def _audit_mcbsp(out_dir: Path):
    """Warn when a raw .bsp coexists with a .mcbsp for the same map."""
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
    """Warn when a mirror .mcmd2 is older than its .md2 sibling."""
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
