import os
import sys
import shutil
import subprocess
from pathlib import Path

import config
from model.paths import get_resolver
from lib.manifest import parse_manifest, matches
from lib import naming, container_tools
from lib.mkconfig import default_snd
from model.music import is_music_skipped


# Cook flag set for the DC disc textures (asset selection lives in
# sync/views.py; this is only the cook invocation).
DC_DISC_COOK_TEX_FLAGS = {"png": True, "pvr": True, "dxt": False, "jobs": None}

_MKDCDISC_CONTAINER_CANDIDATES = ("/opt/kosaio/data/bin/mkdcdisc",)


def _find_mkdcdisc() -> tuple[str | None, str | None]:
    """Return (container_path, host_path), preferring the KOSAIO container."""
    container_path = container_tools.container_which(
        "mkdcdisc", _MKDCDISC_CONTAINER_CANDIDATES)
    host_path = container_tools.find_host_tool([
        config.cfg.DC_TOOLS_DIR / "mkdcdisc",
        config.cfg.BIN_DIR / "mkdcdisc",
        "mkdcdisc",
    ])
    if not container_path and not host_path:
        print("Error: mkdcdisc not found")
        print("  Tried: KOSAIO container, stuff/dreamcast/tools, "
              "stuff/tools/bin and PATH")
        sys.exit(1)
    return container_path, host_path


def _mkdcdisc_help(path: str, in_container: bool) -> str:
    """Return mkdcdisc --help text; old builds exit 1 on --help."""
    try:
        if in_container:
            res = container_tools.container_run(
                [path, "--help"], capture_output=True, text=True, timeout=30)
        else:
            res = subprocess.run(
                [path, "--help"], capture_output=True, text=True, timeout=15)
    except Exception:
        return ""
    return (res.stdout or "") + (res.stderr or "")


def _mkdcdisc_supports(path: str, in_container: bool, flags) -> bool:
    """True when mkdcdisc advertises every CLI flag we are about to pass.

    KOSAIO ships older mkdcdisc builds without --main-elf/--disc-layout;
    probing --help avoids a doomed container run plus noisy fallback.
    """
    text = _mkdcdisc_help(path, in_container)
    if not text:
        return False
    return all(flag in text for flag in flags)


def _whitelisted(patterns, rel: str) -> bool:
    """Mirror of the minimum.txt whitelist semantics used everywhere."""
    included = False
    for pat, is_exclude in patterns:
        if matches(pat, rel):
            if is_exclude:
                return False
            included = True
    return included


def _build_minimal_tree(force: bool = False, mcmd2: bool = False) -> Path:
    """Build the persistent minimal tree from a from-sources full stage (B3).

    mkdcdisc cannot exclude files from a directory, so a minimal CDI is
    packaged from a separate tree holding just the files listed in
    minimum.txt. Since B3 the source is a fresh from-sources full stage
    (not the mirror), and dc-exclude.txt applies on top of the whitelist
    (this drops the ~20M of .dds the old tree carried). The tree is kept
    (not deleted) so it is built once and reused across builds. It lives
    at gamedata/minimal (a sibling of the quake2 mirror) so strip/sync
    and the full CDI packaging never touch it.
    """
    manifest = get_resolver().minimum_manifest()
    if not manifest.exists():
        print(f"Error: minimal manifest not found: {manifest}")
        sys.exit(1)

    patterns = parse_manifest(str(manifest))
    full = build_dc_stage_from_sources(mcmd2=mcmd2)
    try:
        stage = config.cfg.QUAKE2_DIR.parent / "minimal"

        if stage.exists():
            shutil.rmtree(stage)
        stage.mkdir(parents=True, exist_ok=True)

        copied = skipped_excluded = 0
        for root, _dirs, files in os.walk(str(full)):
            for f in files:
                src = os.path.join(root, f)
                rel = os.path.relpath(src, str(full))
                if not _whitelisted(patterns, rel):
                    continue
                # dc-exclude wins over the whitelist (PC leftovers inside
                # whitelisted whole-directory patterns like textures/).
                if _is_dc_excluded(rel):
                    skipped_excluded += 1
                    continue
                dst = os.path.join(str(stage), rel)
                parent = os.path.dirname(dst)
                if parent:
                    os.makedirs(parent, exist_ok=True)
                shutil.copy2(src, dst)
                copied += 1

        # Wholesale directory patterns (e.g. "baseq2/pics/") matched the
        # dirs themselves via the trailing slash; copy the empty dir too.
        for pat, is_exclude in patterns:
            if pat.endswith("/") and not is_exclude:
                rel_dir = pat.rstrip("/")
                src_dir_path = os.path.join(str(full), rel_dir)
                if os.path.isdir(src_dir_path) and not os.path.exists(os.path.join(str(stage), rel_dir)):
                    os.makedirs(os.path.join(str(stage), rel_dir), exist_ok=True)

        total = sum(len(_f) for _r, _d, _f in os.walk(str(stage)))
        print(f"[MINIMAL] Copied {copied} files ({total} total, "
              f"{skipped_excluded} dc-excluded) from sources -> {stage.name}")
        return stage
    finally:
        shutil.rmtree(str(full), ignore_errors=True)


# Boot files refreshed from sources on every --update-bin (B3). (source,
# stage-relative target). This kills the stale-menu footgun: menu/config
# edits in q2stuff/ and staging reach the minimal tree without a --force
# rebuild. config.cfg is deliberately absent: it is engine runtime state,
# refreshed only by a full rebuild (carve-out) or the game itself.
#
# Boot selection (--rend pvr|gldc, --snd aica|aldc|off): every CDI is a
# direct-boot disc — the game ELF itself becomes mkdcdisc's --main-elf
# (1ST_READ.BIN). This works because Sys_GetWorkDir (sys_dc.c) already
# resolves /cd on its own, so the game finds baseq2/ with no handoff.
# Debug is the default; --release picks the release ELF. Output names
# carry renderer+sound (and _release) so variants never collide.
_BOOT_RENDS = ("pvr", "gldc")
_BOOT_SNDS = ("aica", "aldc", "off")


def _normalize_boot_rend(rend) -> str:
    """Validate --rend for CDI boot. Default (None) is the PVR renderer."""
    if not rend:
        return "pvr"
    r = str(rend).lower()
    if r not in _BOOT_RENDS:
        print(f"Error: --rend must be {'|'.join(_BOOT_RENDS)}, got '{rend}' (gl is PC-only)")
        sys.exit(2)
    return r


def _normalize_boot_snd(snd) -> str:
    """Validate --snd for CDI boot. Default (None) is config.mk SND_BACKEND (aica)."""
    if not snd:
        return default_snd(config.cfg.PROJECT_ROOT)
    s = str(snd).lower()
    if s not in _BOOT_SNDS:
        print(f"Error: --snd must be {'|'.join(_BOOT_SNDS)}, got '{snd}'")
        sys.exit(2)
    return s


def _direct_elf(rend: str, type_: str, snd: str) -> Path:
    """Game ELF used as --main-elf for a direct-boot CDI."""
    name = naming.dc_elf(rend, snd, type_)
    elf = config.cfg.BUILD_DIR / name
    if not elf.exists():
        print(f"Error: direct-boot ELF not found: {elf}")
        print(f"  Build it first with ./mkdc dc {'--release ' if type_ == 'release' else ''}--rend {rend} --snd {snd}")
        sys.exit(1)
    return elf


def direct_cdi_path(minimal: bool, rend: str, type_: str, snd: str = "aica") -> Path:
    """Output path for a direct-boot CDI (rend+snd+mode in the name)."""
    name = naming.direct_cdi_name(minimal, rend, snd, type_)
    if minimal:
        return config.cfg.CDI_DC.parent / name
    return config.cfg.RELEASE_DIR / name


def _minimal_boot_refresh_candidates() -> list:
    from model.formats import (
        VMU_ICON_PICS, VMU_ICON_EXT, VMU_LCD_ALL, VMU_LCD_EXT,
    )
    cfg = config.cfg
    items = [
        (cfg.ASSETS_DIR / "default.cfg", "baseq2/default.cfg"),
        (cfg.ASSETS_DIR / "maps.lst", "baseq2/maps.lst"),
        (cfg.CFG_MKDC_DEV, "baseq2/mkdc_dev.menu"),
        (cfg.CFG_MKDC_PROD, "baseq2/mkdc.menu"),
        (cfg.CFG_MKQ2, "baseq2/mkq2.cfg"),
        (cfg.ASSETS_DIR / "textures/glow.list", "baseq2/textures/glow.list"),
    ]
    # Tiny cooked VMU assets: refresh alongside boot files so --update-bin
    # never ships a binary expecting .vmi/.lcd with a stale tree.
    for name in VMU_ICON_PICS:
        items.append((
            cfg.ASSETS_DIR / f"pics/{name}{VMU_ICON_EXT}",
            f"baseq2/pics/{name}{VMU_ICON_EXT}",
        ))
    for _src, name in VMU_LCD_ALL:
        items.append((
            cfg.ASSETS_DIR / f"pics/{name}{VMU_LCD_EXT}",
            f"baseq2/pics/{name}{VMU_LCD_EXT}",
        ))
    return items


def _refresh_minimal_boot_files(stage: Path, patterns) -> int:
    refreshed = 0
    for src, rel in _minimal_boot_refresh_candidates():
        if not _whitelisted(patterns, rel) or _is_dc_excluded(rel):
            continue
        if not src.is_file():
            continue
        dst = stage / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        data = src.read_bytes()
        # Same LF rule as sync --only cfg so sources stay byte-stable.
        data = data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")
        if dst.is_file() and dst.read_bytes() == data:
            continue
        dst.write_bytes(data)
        print(f"[MINIMAL] Updated boot file: {rel}")
        refreshed += 1
    return refreshed


def _tree_has_mcmd2(stage: Path) -> bool:
    if not stage.is_dir():
        return False
    for _root, _dirs, files in os.walk(str(stage)):
        if any(f.lower().endswith(".mcmd2") for f in files):
            return True
    return False


def _staging_has_mcmd2() -> bool:
    staging = Path(config.cfg.ASSETS_DIR)
    return _tree_has_mcmd2(staging)


def _update_minimal_tree(force: bool = False, mcmd2=None) -> Path:
    """Refresh binaries + boot files inside the persistent minimal tree.

    After recompiling, a full tree rebuild just to refresh one .bin file
    is wasteful. This re-copies the whitelisted binaries from build/ and
    the boot menus/configs from sources into the existing tree (building
    it from scratch first if missing) so the quick-test disc can be
    repackaged cheaply. Bulk assets only change on re-cook: pair re-cooks
    with --force.

    mcmd2=None preserves the existing tree's model format (used by the
    run command); True/False enforce the requested MCMD2/MD2 selection and
    rebuild from sources when it no longer matches the tree.
    """
    manifest = get_resolver().minimum_manifest()
    if not manifest.exists():
        print(f"Error: minimal manifest not found: {manifest}")
        sys.exit(1)

    stage = config.cfg.QUAKE2_DIR.parent / "minimal"
    if not stage.exists() or force:
        print("[MINIMAL] Tree missing or --force: building fresh instead of updating.")
        return _build_minimal_tree(force, bool(mcmd2))

    if mcmd2 is not None:
        want_mcmd = bool(mcmd2 and _staging_has_mcmd2())
        if _tree_has_mcmd2(stage) != want_mcmd:
            print("[MINIMAL] MCMD2 selection changed: rebuilding tree from sources.")
            return _build_minimal_tree(True, bool(mcmd2))

    patterns = parse_manifest(str(manifest))
    build_dir = config.cfg.BUILD_DIR

    # Stale-bin audit BEFORE copying: a whitelisted .bin in the tree but
    # missing from build/ would silently survive (only present bins are
    # refreshed below). That boots a months-old binary with zero warning.
    for name in sorted(os.listdir(str(stage))):
        if not name.endswith(".bin"):
            continue
        if not _whitelisted(patterns, name):
            continue
        if not (build_dir / name).exists():
            print(f"[MINIMAL] WARN: {name} in tree but missing from build/ "
                  f"(stale binary kept). Run ./mkdc dc to rebuild it.")

    updated = 0
    for name in sorted(os.listdir(str(build_dir))):
        if not name.endswith(".bin"):
            continue
        src = os.path.join(str(build_dir), name)
        if not os.path.isfile(src):
            continue
        if not _whitelisted(patterns, name):
            continue
        shutil.copy2(src, os.path.join(str(stage), name))
        print(f"[MINIMAL] Updated binary: {name}")
        updated += 1

    if updated == 0:
        print("[MINIMAL] No whitelisted binaries found in build/ to update.")

    _refresh_minimal_boot_files(stage, patterns)

    # Demos are mirror-side recordings (sync --only bench / in-game `record`):
    # the persistent tree would otherwise keep testing a stale set (or
    # none) across --update-bin repackages. Cheap copy, no stage build.
    _refresh_minimal_demos(stage)

    # Asset-freshness probe: --update-bin refreshes bins + boot files only.
    # After a re-cook the tree keeps testing OLD maps/textures unless the
    # user passes --force. Comparing two sentinel maps is cheap and catches
    # the common footgun (verified case: tree base1.mcbsp from Aug vs
    # staging from Oct).
    _warn_tree_asset_staleness(stage)
    return stage


def _refresh_minimal_demos(stage: Path) -> None:
    """Copy mirror demos/ into the persistent minimal tree.

    Runs on both full rebuilds (via the stage carry) and --update-bin
    (directly, since no stage is built there).
    """
    mirror_demos = config.cfg.QUAKE2_DIR / "baseq2" / "demos"
    if not mirror_demos.is_dir():
        return
    dst_dir = stage / "baseq2" / "demos"
    count = 0
    for f in sorted(mirror_demos.iterdir()):
        if not f.is_file() or not f.name.lower().endswith(".dm2"):
            continue
        dst_dir.mkdir(parents=True, exist_ok=True)
        dst = dst_dir / f.name
        if dst.exists() and dst.stat().st_mtime >= f.stat().st_mtime:
            continue
        shutil.copy2(str(f), str(dst))
        count += 1
    if count:
        print(f"[MINIMAL] Updated {count} demo(s) from mirror")


def _warn_tree_asset_staleness(stage: Path) -> None:
    """Warn when staging maps are newer than the minimal tree copies.

    --update-bin never touches bulk assets, so after `cook --mcbsp` the
    quick-test disc silently keeps testing the pre-cook data. Probing the
    two whitelisted maps is O(1) and points at --force when stale.
    """
    staging_maps = config.cfg.ASSETS_DIR / "maps"
    stale = [n for n in ("base1.mcbsp", "power2.mcbsp")
             if (staging_maps / n).is_file()
             and (stage / "baseq2" / "maps" / n).is_file()
             and (staging_maps / n).stat().st_mtime
             > (stage / "baseq2" / "maps" / n).stat().st_mtime]
    if stale:
        print(f"[MINIMAL] WARN: staging newer than tree for: "
              f"{', '.join(sorted(stale))} (re-cooked after tree build). "
              f"Use --force to rebuild, or the quick-test disc keeps "
              f"testing OLD data.")


# Files/dirs that must never go on the DC disc. The full mirror
# (gamedata/quake2) holds PC + DC artifacts together; the CDI stage
# filters them out without touching the mirror or the baseq2 backup.
# Built-ins below are the fallback when dc-exclude.txt is missing.
# Canonical source is stuff/dreamcast/dc-exclude.txt.
_DC_EXCLUDE_DIRNAMES = {"save", "scrnshot"}
_DC_EXCLUDE_SUFFIXES = (".dds", ".log", ".elf")
_DC_EXCLUDE_PREFIXES = ("makroncast_pc",)

_dc_exclude_cache: list | None = None


def _load_dc_exclude_patterns() -> list | None:
    """Read dc-exclude.txt manifest, or None when missing/unreadable.

    Returns the ordered (pattern, is_exclude) list from lib/manifest so
    _is_dc_excluded() can match mirror-relative paths. None signals the
    caller to use the hardcoded _DC_EXCLUDE_* fallback. pc-exclude.txt is
    intentionally NOT loaded here: it is a draft for the future PC view.
    """
    global _dc_exclude_cache
    if _dc_exclude_cache is not None:
        return _dc_exclude_cache
    try:
        manifest = get_resolver().dc_exclude_manifest()
    except Exception:
        return None
    if not manifest.exists():
        return None
    try:
        from lib.manifest import parse_manifest
        _dc_exclude_cache = parse_manifest(str(manifest))
        return _dc_exclude_cache
    except Exception:
        return None


def _is_dc_excluded(rel: str) -> bool:
    """True when a mirror-relative path must be skipped for the DC stage."""
    patterns = _load_dc_exclude_patterns()
    if patterns is not None:
        rel_norm = rel.replace("\\", "/")
        included = False
        for pat, is_exclude in patterns:
            if matches(pat, rel_norm):
                if is_exclude:
                    return False
                included = True
        return included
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
        # Manifest mode: test each dir's mirror-relative path (with trailing
        # slash so `save/`-style patterns match); fallback: bare names.
        patterns = _load_dc_exclude_patterns()
        if patterns is not None:
            kept = []
            for d in dirs:
                rel_dir = os.path.relpath(os.path.join(root, d), str(src_dir)).replace("\\", "/")
                excluded = any(matches(pat, rel_dir) or matches(pat, rel_dir + "/")
                               for pat, is_excl in patterns if not is_excl)
                if not excluded:
                    kept.append(d)
            dirs[:] = kept
        else:
            dirs[:] = [d for d in dirs if d not in _DC_EXCLUDE_DIRNAMES]
        for f in files:
            src = os.path.join(root, f)
            rel = os.path.relpath(src, str(src_dir))
            if _is_dc_excluded(rel) or (
                    rel.replace("\\", "/").lower().startswith("baseq2/music/")
                    and is_music_skipped(rel)):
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


def build_dc_stage_from_sources(mcmd2: bool = False) -> Path:
    """Assemble a DC-view stage directly from sources (B2), not the mirror.

    Layout mirrors the mirror (baseq2/ + root bins) so whitelist manifests
    (minimum.txt) and dc-exclude.txt apply unchanged.

    Sources per class:
      staging/ : canonical DC view (sync/views.py): pvr (pics: atlas +
                 standalone only), adpcm, roq, mcbsp fallback to bsp,
                 model product md2 by default (mcmd2 with --mcmd2) + glowmask,
                 compiled flare, core.
      q2stuff/ : menus/cfgs (via cmd_sync_cfg), bench maps; cook inputs
                 (blob/crosshair/flares/glow/spinner2) are already staged.
      build/   : dc bins (same names as _sync_dc_binaries).
      mirror   : runtime-only carry (see _MIRROR_CARRY/_MIRROR_CARRY_DIRS).

    Staging is already lowercase (cook --lower-case), so the temp stage
    inherits it without an extra pass. Caller must rmtree after packaging.
    """
    import tempfile
    from sync.engine import sync_view
    from build.engine import _sync_dc_binaries

    stage = Path(tempfile.mkdtemp(prefix="mkdc_src_stage_"))

    # 1. Canonical DC view (single source of truth in sync/views.py):
    # one model product (MD2 by default; mcmd2 > md2 with --mcmd2), one map
    # product (mcbsp > bsp), atlas+standalone pics only, compiled flares
    # only, audio/video/core/cfg/bench. Lowercase is skipped: cook already
    # lowercases staging.
    sync_view("dc", out_dir=stage, dry_run=False, lowercase=False,
              mcmd2=mcmd2)

    # 2. Fresh binaries straight out of build/.
    _sync_dc_binaries(stage)

    # 3. Mirror survival set (documented, WARNed; see _MIRROR_CARRY).
    _carry_mirror_survival_set(stage)

    # 4. dc-exclude sweep (defense in depth): drops anything the manifest
    # forbids on disc (survival set / legacy fallback must not leak PC
    # sources). The DC view resolvers already select only DC products.
    _prune_dc_excluded(stage)

    total = sum(len(files) for _r, _d, files in os.walk(str(stage)))
    print(f"[STAGE] from-sources DC stage ready: {total} files -> {stage}")
    return stage


def _prune_dc_excluded(stage: Path) -> None:
    """Delete stage files matching dc-exclude.txt (mirror-relative paths).

    Keeps `!` exceptions (colormap/conchars.pcx) via _is_dc_excluded.
    """
    removed = 0
    for root, _dirs, files in os.walk(str(stage)):
        for f in files:
            rel = os.path.relpath(os.path.join(root, f), str(stage))
            if _is_dc_excluded(rel):
                try:
                    os.remove(os.path.join(root, f))
                    removed += 1
                except OSError:
                    pass
    if removed:
        print(f"  [STAGE] pruned {removed} dc-excluded file(s)")


# Files that live ONLY in the mirror (no source anywhere else) and the old
# disc shipped: carried over file-by-file so cutover never loses them.
# config.cfg is engine runtime state (written on quit); pop.lmp is an engine
# file predating the staging pipeline. paths are mirror-relative.
_MIRROR_CARRY = (
    "baseq2/config.cfg",
    "baseq2/pics/pop.lmp",
)

# Mirror-only directories carried wholesale into the stage (recordings and
# runtime state live only in the mirror: `sync --only bench` drops .dm2
# here and in-game `record` writes here too; neither exists in
# staging/q2stuff as a source of truth). Without this, every from-sources
# CDI rebuild wipes the demos. Only *.dm2 files are carried.
_MIRROR_CARRY_DIRS = (
    "baseq2/demos/",
)

# Mirror-only runtime state carried verbatim into the stage (no staging
# source exists for these): config.cfg, pop.lmp, recorded demos.
def _carry_mirror_survival_set(stage: Path) -> None:
    mirror = config.cfg.QUAKE2_DIR
    if not mirror.is_dir():
        print("  [STAGE] no mirror dir: survival set skipped")
        return

    for rel in _MIRROR_CARRY:
        src = mirror / rel
        if not src.is_file():
            print(f"  [STAGE] WARN: survival file missing in mirror: {rel}")
            continue
        dst = stage / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(str(src), str(dst))
        print(f"  [STAGE] carried from mirror: {rel}")

    for rel_dir in _MIRROR_CARRY_DIRS:
        src_dir = mirror / rel_dir
        if not src_dir.is_dir():
            continue
        carried = 0
        for root, _d, files in os.walk(str(src_dir)):
            for f in files:
                if not f.lower().endswith(".dm2"):
                    continue
                src = os.path.join(root, f)
                rel = os.path.relpath(src, str(mirror)).replace("\\", "/")
                dst = stage / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, str(dst))
                carried += 1
        if carried:
            print(f"  [STAGE] carried from mirror: {rel_dir} ({carried} demo(s))")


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


def _cmd_cdi_dry_run(flags: dict, main_elf: Path, cdi_path: Path) -> None:
    """Dry-run only. Full: assembles the temp stage (to measure it),
    prints the mkdcdisc argv, discards the stage, packs nothing. Minimal:
    reports tree/cdi state, touches nothing."""
    minimal = flags.get("minimal", False) or flags.get("update_bin", False)
    if not minimal:
        stage = build_dc_stage_from_sources(mcmd2=bool(flags.get("mcmd2", False)))
        try:
            total = sum(len(files) for _r, _d, files in os.walk(str(stage)))
            meta_args, layout = _cdi_metadata_args()
            print(f"[DRY-RUN] full stage: {total} files (temp, discarded)")
            print("[DRY-RUN] would run: mkdcdisc --main-elf "
                  f"{os.path.relpath(str(main_elf), os.getcwd())} "
                  f"--directory-contents <stage> --output "
                  f"{os.path.relpath(str(cdi_path), os.getcwd())} "
                  "--allow-overwrite " + " ".join(meta_args) +
                  (f" --sort-file {flags['sort_file']}" if flags.get("sort_file") else ""))
        finally:
            shutil.rmtree(str(stage), ignore_errors=True)
        return

    stage = config.cfg.QUAKE2_DIR.parent / "minimal"
    if stage.is_dir():
        total = sum(len(files) for _r, _d, files in os.walk(str(stage)))
        print(f"[DRY-RUN] minimal tree: {total} files (untouched)")
    else:
        print("[DRY-RUN] minimal tree: missing (would build from sources)")
    if cdi_path.exists():
        print(f"[DRY-RUN] minimal CDI present: {cdi_path.name} (would repack)")
    else:
        print(f"[DRY-RUN] minimal CDI missing: {cdi_path.name} (would create)")
    if flags.get("update_bin", False):
        print("[DRY-RUN] would refresh: whitelisted bins from build/ + "
              "boot menus/cfgs from sources, then repack")
    else:
        print("[DRY-RUN] would rebuild the minimal tree from sources, "
              "then repack")


def cmd_cdi(flags: dict = {}):
    rend = _normalize_boot_rend(flags.get("rend"))
    snd = _normalize_boot_snd(flags.get("snd"))
    type_ = "release" if flags.get("release", False) else "debug"
    mcmd2_opt = flags.get("mcmd2")  # None: internal caller, preserve minimal tree mode
    mcmd2 = bool(mcmd2_opt)

    out_dir = config.cfg.QUAKE2_DIR
    main_elf = _direct_elf(rend, type_, snd)

    # --update-bin is a shortcut for the persistent minimal tree only.
    # Full discs always repack from sources (plain ./mkdc cdi): mkdcdisc
    # has no in-place patch mode, so there is no cheap full update.
    if flags.get("update_bin", False) and not flags.get("minimal", False):
        print("[CDI] Note: --update-bin refreshes the minimal tree only; "
              "use plain ./mkdc cdi for the full disc.")
    minimal = flags.get("minimal", False) or flags.get("update_bin", False)
    cdi_path = direct_cdi_path(minimal, rend, type_, snd)

    sort_file = flags.get("sort_file")
    if sort_file and not Path(str(sort_file)).is_file():
        print(f"Error: sort file not found: {sort_file}")
        sys.exit(2)

    if flags.get("dry_run", False):
        _cmd_cdi_dry_run(flags, main_elf, cdi_path)
        return

    os.makedirs(config.cfg.RELEASE_DIR, exist_ok=True)

    dc_stage = None
    if minimal:
        if flags.get("update_bin", False):
            out_dir = _update_minimal_tree(flags.get("force", False),
                                           mcmd2_opt)
        else:
            out_dir = _build_minimal_tree(flags.get("force", False),
                                          mcmd2)
    else:
        # Full disc: assemble from sources (B5). The legacy mirror-copy
        # path stays behind MKDC_CDI_LEGACY_STAGE=1 for one cycle.
        if os.environ.get("MKDC_CDI_LEGACY_STAGE"):
            dc_stage = _build_dc_stage()
        else:
            dc_stage = build_dc_stage_from_sources(mcmd2=mcmd2)
        out_dir = dc_stage

    cdi_name = str(cdi_path)

    meta_args, layout = _cdi_metadata_args()
    padding = "disabled (quick-test)" if minimal else "enabled (HW real, borde exterior)"
    boot = f"direct {rend}+{snd} ({type_})"
    print(f"[CDI] Packaging {cdi_name}... (layout={layout}, padding {padding}, boot: {boot})")

    required_flags = [
        "--main-elf", "--directory-contents", "--output",
        "--allow-overwrite",
    ] + [a for a in meta_args if a.startswith("--")]
    if sort_file:
        required_flags.append("--sort-file")
    if minimal:
        required_flags.append("--disable-data-track-padding")

    container_mkdcdisc, host_mkdcdisc = _find_mkdcdisc()
    if container_mkdcdisc and not _mkdcdisc_supports(
            container_mkdcdisc, True, required_flags):
        print(f"[CDI] KOSAIO container mkdcdisc is outdated "
              f"(missing modern CLI flags); skipping "
              f"{container_mkdcdisc}")
        container_mkdcdisc = None
    if host_mkdcdisc and not _mkdcdisc_supports(
            host_mkdcdisc, False, required_flags):
        print(f"[CDI] Host mkdcdisc is outdated "
              f"(missing modern CLI flags); skipping {host_mkdcdisc}")
        host_mkdcdisc = None
    if not container_mkdcdisc and not host_mkdcdisc:
        print("Error: no mkdcdisc supports the required CLI flags: "
              + " ".join(required_flags))
        print("  Update KOSAIO (mkdcdisc >= 0.0.5) or keep "
              "stuff/dreamcast/tools/mkdcdisc")
        sys.exit(1)

    def _mkdcdisc_args(exe: str, in_container: bool) -> list:
        if in_container:
            def conv(path):
                return container_tools.to_container_path(
                    os.path.abspath(str(path)))
        else:
            def conv(path):
                return os.path.relpath(str(path), os.getcwd())
        argv = [
            exe,
            "--main-elf", conv(main_elf),
            "--directory-contents", conv(out_dir),
            "--output", conv(cdi_path),
            "--allow-overwrite",
        ] + meta_args
        if sort_file:
            argv += ["--sort-file", conv(sort_file)]
        if minimal:
            # Imagen chica para iterar rápido; el full deja padding ON.
            argv.append("--disable-data-track-padding")
        return argv

    if sort_file:
        # Load-order placement (see loadreport.py --sort). Unmatched
        # paths only warn; default weight 0 keeps the rest in place.
        print(f"[CDI] sort file: {sort_file}")

    try:
        if container_mkdcdisc:
            print(f"[CDI] Using KOSAIO container mkdcdisc: {container_mkdcdisc}")
            result = container_tools.container_run(
                _mkdcdisc_args(container_mkdcdisc, True),
                capture_output=False, text=True)
            if result.returncode == 0:
                print(f"Done: {cdi_name}")
            elif host_mkdcdisc:
                print(f"[CDI] Container mkdcdisc failed "
                      f"(rc={result.returncode}); falling back to {host_mkdcdisc}")
                subprocess.run(_mkdcdisc_args(host_mkdcdisc, False), check=True)
                print(f"Done: {cdi_name}")
            else:
                print(f"Error packaging CDI: container mkdcdisc failed "
                      f"(rc={result.returncode})")
                sys.exit(1)
        else:
            print(f"[CDI] Using host mkdcdisc: {host_mkdcdisc}")
            subprocess.run(_mkdcdisc_args(host_mkdcdisc, False), check=True)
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
