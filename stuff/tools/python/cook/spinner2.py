"""Spinner2 key staging: same-model variant with its own skins.

Materializes the staged reprogrammed-spinner assets from the tracked
sources in stuff/q2stuff/spinner2/ (skin.png, skin_glow.png,
k_dataspin2.png) plus a tris.md2 cloned from the plain spinner with
its embedded skin path rewritten to the spinner2/ dir. The MD2 format
bakes the full skin path per skin, so a plain copy would keep showing
the old skins; the rewrite is an in-place same-field byte swap (both
spellings fit the 64-byte skin slot, no offset surgery).

Everything downstream is generic: cook --png/--pvr/--dxt converts the
PNGs, cook --glowmask bakes the mask off the glow twin, cook --atlas
picks the icon up from pics/, sync copies by extension.

Usage:
    ./mkdc cook --spinner2 [--force] [--dry-run] [--remove]
"""

import os
import shutil
import struct
import sys

import config

_Q2STUFF_SUBDIR = os.path.join("stuff", "q2stuff", "spinner2")
_SRC_SKINS = ("skin.png", "skin_glow.png")
_SRC_PIC = "k_dataspin2.png"
_MODEL_SUBDIR = os.path.join("models", "items", "keys")
_SRC_MODEL = "spinner"
_DST_MODEL = "spinner2"
_SKIN_PREFIX = b"models/items/keys/spinner/"
_SKIN_REPLACE = b"models/items/keys/spinner2/"
_MDL_MAGIC = 0x32504449  # 'IDP2'


def _project_root():
    d = os.path.abspath(__file__)
    for _ in range(5):
        d = os.path.dirname(d)
    return d


def _q2stuff_dir():
    return os.path.join(_project_root(), _Q2STUFF_SUBDIR)


def _patch_skins(data: bytes) -> bytes:
    """Return a copy of MD2 bytes with spinner/ skin paths rewritten."""
    if len(data) < 68:
        raise ValueError("file too small for MD2 header")
    hdr = list(struct.unpack("<17i", data[:68]))
    if hdr[0] != _MDL_MAGIC:
        raise ValueError("not an IDP2 model")
    nskins, ofs = hdr[5], hdr[11]
    if ofs + nskins * 64 > len(data):
        raise ValueError("skin table runs past end of file")
    out = bytearray(data)
    rewrote = 0
    for i in range(nskins):
        base = ofs + i * 64
        raw = bytes(out[base:base + 64]).split(b"\0")[0]
        if raw.startswith(_SKIN_PREFIX):
            new = _SKIN_REPLACE + raw[len(_SKIN_PREFIX):]
            if len(new) + 1 > 64:
                raise ValueError("rewritten skin path overflows slot: %r" % raw)
            out[base:base + 64] = new + b"\0" * (64 - len(new))
            rewrote += 1
    if not rewrote:
        raise ValueError("no spinner skin paths found to rewrite")
    return bytes(out)


def _copy_if_needed(src, dst, force, dry_run, tag):
    if os.path.isfile(dst) and not force:
        try:
            if os.path.getmtime(dst) >= os.path.getmtime(src):
                print("  [SKIP] %s up to date" % tag)
                return False
        except OSError:
            pass
    print("  [%s] %s -> %s" % ("PLAN" if dry_run else "COPY", tag, dst))
    if not dry_run:
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)
    return True


def _stage_model(staging, src_model_path, force, dry_run):
    with open(src_model_path, "rb") as f:
        patched = _patch_skins(f.read())
    dst_dir = os.path.join(staging, _MODEL_SUBDIR, _DST_MODEL)
    dst = os.path.join(dst_dir, "tris.md2")
    if os.path.isfile(dst) and not force:
        print("  [SKIP] %s/tris.md2 up to date" % _DST_MODEL)
        return False
    print("  [%s] %s/tris.md2 (skin path rewritten)" %
          ("PLAN" if dry_run else "BAKE", _DST_MODEL))
    if not dry_run:
        os.makedirs(dst_dir, exist_ok=True)
        with open(dst, "wb") as f:
            f.write(patched)
    return True


def cmd_cook_spinner2(flags: dict):
    dry_run = flags.get("dry_run", False)
    force = flags.get("force", False)
    remove = flags.get("remove", False)
    name_filter = flags.get("name")
    if name_filter and "spinner2" not in name_filter.lower():
        print("[SPINNER2] Name filter does not match, nothing to do.")
        return

    staging = flags.get("dir") or str(config.cfg.ASSETS_DIR)
    if not os.path.isdir(staging):
        print("Error: staging dir not found: %s" % staging)
        sys.exit(1)

    src_dir = _q2stuff_dir()
    if not os.path.isdir(src_dir):
        print("Error: spinner2 sources not found: %s" % src_dir)
        sys.exit(1)

    dst_model_dir = os.path.join(staging, _MODEL_SUBDIR, _DST_MODEL)
    dst_pic = os.path.join(staging, "pics", _SRC_PIC)

    if remove:
        n = 0
        for path in (dst_model_dir, dst_pic):
            if not os.path.exists(path):
                continue
            what = "PLAN" if dry_run else "REMOVE"
            print("  [%s] %s" % (what, path))
            if dry_run:
                continue
            if os.path.isdir(path):
                shutil.rmtree(path)
            else:
                os.remove(path)
            n += 1
        print("[SPINNER2] Removed %d path(s) from staging." % n)
        return

    src_model = os.path.join(staging, _MODEL_SUBDIR, _SRC_MODEL, "tris.md2")
    if not os.path.isfile(src_model):
        print("Error: plain spinner model missing: %s (run unpack first)" % src_model)
        sys.exit(1)

    for name in _SRC_SKINS:
        src = os.path.join(src_dir, name)
        if not os.path.isfile(src):
            print("Error: spinner2 source missing: %s" % src)
            sys.exit(1)

    src_pic = os.path.join(src_dir, _SRC_PIC)
    if not os.path.isfile(src_pic):
        print("Error: spinner2 icon missing: %s" % src_pic)
        sys.exit(1)

    _stage_model(staging, src_model, force, dry_run)
    for name in _SRC_SKINS:
        _copy_if_needed(os.path.join(src_dir, name),
                        os.path.join(dst_model_dir, name),
                        force, dry_run, "%s/%s" % (_DST_MODEL, name))
    _copy_if_needed(src_pic, dst_pic, force, dry_run, "pics/%s" % _SRC_PIC)
    print("[SPINNER2] Staged.")
