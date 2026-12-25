"""Stage cookable content from stuff/q2stuff into the asset staging tree.

q2stuff is curated source, not a runtime mirror. Everything here must be
in gamedata/assets BEFORE the cook converters run so the normal texture
pipeline produces .png/.pvr/.dds for it:

  blob_shadow/      -> models/objects/blob_shadow/
  crosshair/        -> models/crosshair/
  flares/sprites/   -> sprites/                 (f_flare*, f_lens*)
  flares/maps/      -> maps/*.json              (curated flare source)
  glow/glow.zip     -> <zip entries at root>    (glow skins/_glow textures)
  spinner2/         -> models/items/keys/spinner2/ + pics/k_dataspin2.png
                       (via cook.spinner2 materializer)
  quake_sound/      -> sound/world/quake_{start,mid,end}.wav
                       (cooked to .adpcm / synced with the audio group)

Non-cook sources stay in their own phases: configs (sync cfg group),
benchmaps (sync bench group), mapfixes (cook --mcbsp reads them directly).
"""

import os
import shutil
import time
import zipfile
from pathlib import PurePosixPath
from pathlib import Path

import config
from cook.spinner2 import cmd_cook_spinner2


def _q2stuff_root() -> Path:
    return Path(config.cfg.STUFF_ASSETS_DIR)


def _copy_tree_if_newer(src_dir: Path, dst_dir: Path, tag: str,
                        dry_run: bool = False, force: bool = False) -> int:
    if not src_dir.is_dir():
        return 0
    copied = skipped = 0
    for root, _dirs, files in os.walk(str(src_dir)):
        for f in files:
            src = os.path.join(root, f)
            rel = os.path.relpath(src, str(src_dir))
            dst = os.path.join(str(dst_dir), rel)
            try:
                st_src = os.stat(src)
                if not force and os.path.isfile(dst):
                    st_dst = os.stat(dst)
                    if (st_dst.st_size == st_src.st_size
                            and st_dst.st_mtime_ns >= st_src.st_mtime_ns):
                        skipped += 1
                        continue
            except OSError:
                pass
            copied += 1
            if dry_run:
                continue
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(src, dst)
    verb = "would copy" if dry_run else "copied"
    print(f"  [Q2STUFF] {tag}: {verb} {copied} file(s), {skipped} unchanged")
    return copied


def _stage_glow_zip(zip_path: Path, staging: Path, dry_run: bool = False,
                    force: bool = False) -> int:
    if not zip_path.is_file():
        print(f"  [Q2STUFF] glow: {zip_path} not found")
        return 0
    extracted = skipped = 0
    with zipfile.ZipFile(str(zip_path)) as zf:
        for zi in zf.infolist():
            name = zi.filename.replace("\\", "/")
            if not name or name.endswith("/"):
                continue
            parts = PurePosixPath(name).parts
            if name.startswith("/") or ".." in parts:
                continue
            try:
                ztime = time.mktime(tuple(zi.date_time) + (0, 0, -1))
            except (OverflowError, ValueError):
                ztime = 0.0
            dst = staging / name
            try:
                if not force and dst.is_file():
                    st = dst.stat()
                    if st.st_size == zi.file_size and st.st_mtime >= ztime - 2:
                        skipped += 1
                        continue
            except OSError:
                pass
            extracted += 1
            if dry_run:
                continue
            dst.parent.mkdir(parents=True, exist_ok=True)
            with zf.open(zi) as src_fh, open(str(dst), "wb") as dst_fh:
                shutil.copyfileobj(src_fh, dst_fh)
            try:
                os.utime(str(dst), (ztime, ztime))
            except OSError:
                pass
    verb = "would extract" if dry_run else "extracted"
    print(f"  [Q2STUFF] glow.zip: {verb} {extracted} file(s), {skipped} unchanged")
    return extracted


def stage_q2stuff(dry_run: bool = False, force: bool = False) -> dict:
    """Copy/extract all q2stuff cook inputs into staging."""
    staging = Path(config.cfg.ASSETS_DIR)
    q2stuff = _q2stuff_root()
    if not q2stuff.is_dir():
        print(f"  [Q2STUFF] source dir not found: {q2stuff}")
        return {}
    if not dry_run:
        staging.mkdir(parents=True, exist_ok=True)

    counts = {}
    counts["blob_shadow"] = _copy_tree_if_newer(
        q2stuff / "blob_shadow", staging / "models" / "objects" / "blob_shadow",
        "blob_shadow", dry_run, force)
    counts["crosshair"] = _copy_tree_if_newer(
        q2stuff / "crosshair", staging / "models" / "crosshair",
        "crosshair", dry_run, force)
    counts["flares_sprites"] = _copy_tree_if_newer(
        q2stuff / "flares" / "sprites", staging / "sprites",
        "flares/sprites", dry_run, force)
    counts["flares_maps"] = _copy_tree_if_newer(
        q2stuff / "flares" / "maps", staging / "maps",
        "flares/maps", dry_run, force)
    counts["quake_sound"] = _copy_tree_if_newer(
        q2stuff / "quake_sound", staging / "sound" / "world",
        "quake_sound", dry_run, force)
    counts["glow"] = _stage_glow_zip(
        q2stuff / "glow" / "glow.zip", staging, dry_run, force)

    spinner_src = q2stuff / "spinner2"
    if spinner_src.is_dir():
        src_model = staging / "models" / "items" / "keys" / "spinner" / "tris.md2"
        needed = [spinner_src / n for n in ("skin.png", "skin_glow.png", "k_dataspin2.png")]
        if not src_model.is_file():
            print("  [Q2STUFF] spinner2 skipped (plain spinner model missing; run unpack first)")
        elif not all(p.is_file() for p in needed):
            print("  [Q2STUFF] spinner2 skipped (source files missing)")
        else:
            cmd_cook_spinner2({
                "dry_run": dry_run,
                "force": force,
                "remove": False,
                "name": None,
                "dir": str(staging),
            })
            counts["spinner2"] = 1
    return counts
