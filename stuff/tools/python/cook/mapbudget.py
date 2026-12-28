#!/usr/bin/env python3
"""
mapbudget.py -- static per-map RAM budget ranking for Makroncast (Dreamcast 16MB).

Offline counterpart of the PS2 `ps2_testmaps` smoke test: it does NOT replace
an in-engine mapcycle run (only the real allocator sees the old+new overlap
at a transition), but it ranks maps/transitions by static worst case so the
in-engine run knows where to look.

Reads .mcbsp containers (MCB1, see cook/mcbsp.py), resolves entity-referenced
models + sounds and wall textures against a baseq2 tree, and estimates:

  hunk_map   ~= render sections + collision sections (VIS counted once:
                baker v3+ drops the renderer copy, engine shares sec 11)
              + lightdata + MD2/MCMD model files
              + MCMD frame slot pool only for .mcmd2 models
                (12 slots x (40 + nxyz*4))
  stream_set : sounds with > 65534 samples (SFXSTREAM_MAX_SAMPLES,
               src/backends/sound/sfx_stream.c:38) divert to the 256KB /
               12-slot hunk arena. ADPCM 4-bit mono assumed: bytes =
               samples/2 (= .adpcm file bytes).
  static_spu : sounds below the limit, uploaded whole to AICA SRAM (2MB).

Usage:
  mapbudget.py [--maps DIR] [--base DIR] [--order maps.lst] [--mcmd2]

Defaults assume repo layout: maps=gamedata/minimal/baseq2/maps,
base=gamedata/minimal/baseq2, order=gamedata/minimal/baseq2/maps.lst.
Stdlib only.
"""

import argparse
import os
import re
import struct
import sys

# Section ids (cook/mcbsp.py). Collision 1-11, render 13-25.
SEC_VIS = 11
SEC_ENTSTRING = 12
SEC_RTEXNAME = 18
SEC_RVIS = 21  # obsolete: shares sec 11, do not double-count
SEC_LIGHTDATA = 25

RENDER_SECS = set(range(13, 26)) - {SEC_RVIS}
COLLISION_SECS = set(range(1, 12))  # 1..11 incl VIS (counted once here)

MCMD_POOL_SLOTS = 12
MCMD_SLOT_HDR = 40
SFXSTREAM_MAX_SAMPLES = 65534
SFXSTREAM_ARENA_SIZE = 256 * 1024
SFXSTREAM_ARENA_SLOTS = 12
AICA_SRAM = 2 * 1024 * 1024
ADPCM_RATE = 11025  # arena comment: 4-bit 11025Hz mono

PAIR = re.compile(r'"([^"]+)"\s+"([^"]+)"')


def read_mcbsp(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"MCB1":
        raise ValueError("bad magic")
    nsec = struct.unpack("<I", data[20:24])[0]
    secs = {}
    for i in range(nsec):
        sid, ofs, ln = struct.unpack("<III", data[32 + i * 12:44 + i * 12])
        secs[sid] = (ofs, ln)
    return data, secs


def section_blob(data, secs, sid):
    if sid not in secs:
        return b""
    ofs, ln = secs[sid]
    return data[ofs:ofs + ln]


def parse_entities(blob):
    models, noises = set(), set()
    try:
        text = blob.decode("latin-1")
    except Exception:
        return models, noises
    for key, val in PAIR.findall(text):
        if key == "model" and val and not val.startswith("*"):
            models.add(val)
        elif key == "noise" and val:
            noises.add(val)
    return models, noises


def tex_names(blob):
    names = set()
    for i in range(0, len(blob), 32):
        name = blob[i:i + 32].split(b"\x00")[0].decode("latin-1", "replace")
        if name:
            names.add(name)
    return names


# game-code aliases: entity classname suffix -> model dir (id truncations,
# beta names). Verified against models/monsters/ in the tree.
MONSTER_ALIASES = {"chick": "bitch", "gladiator": "gladiatr"}


# monster voice dirs use full names (sound/chick, sound/gladiator), unlike
# the truncated model dirs. Only files over the stream limit matter for
# the arena; short ones only grow static SPU (counted as lump sum).
def monster_sounds(base, classnames):
    longish, static_bytes = [], 0
    for c in classnames:
        if not c.startswith("monster_"):
            continue
        d = os.path.join(base, "sound", c[len("monster_"):])
        try:
            files = os.listdir(d)
        except OSError:
            continue
        for fn in sorted(files):
            if not fn.endswith(".adpcm"):
                continue
            try:
                size = os.path.getsize(os.path.join(d, fn))
            except OSError:
                continue
            samples = size * 2  # 4-bit mono
            if samples > SFXSTREAM_MAX_SAMPLES:
                longish.append((c + "/" + fn, samples))
            else:
                # AICA upload uses samples>>1 bytes for 4-bit ADPCM, which
                # is the .adpcm file size (same accounting as entity noises).
                static_bytes += size
    return longish, static_bytes


# classnames the game precaches by code convention (not via "model" keys)
def classname_models(classnames):
    refs = set()
    other = 0
    for c in classnames:
        if c.startswith("monster_"):
            refs.add("models/monsters/%s/tris" % MONSTER_ALIASES.get(
                c[len("monster_"):], c[len("monster_"):]))
        elif c in ("misc_insane", "misc_deadsoldier"):
            other += 1  # code-mapped dead bodies, no fixed path
        elif c.startswith(("item_", "ammo_", "key_")) or c in (
                "misc_banner", "misc_ctf_banner", "misc_ctf_check"):
            other += 1  # g_items.c paths, resolved in-engine only
    return refs, other


def view_weapons(base):
    """Player view models: always loaded (cl_weaponmodels stock)."""
    d = os.path.join(base, "players", "male")
    try:
        stems = set()
        for fn in os.listdir(d):
            if not fn.startswith("w_"):
                continue
            if fn.endswith(".mcmd2"):
                stems.add(fn[:-6])
            elif fn.endswith(".md2"):
                stems.add(fn[:-4])
        return sorted("players/male/" + stem for stem in stems)
    except OSError:
        return []


def file_size(base, *parts):
    for ext in ("",):
        p = os.path.join(base, *parts) + ext
        try:
            return os.path.getsize(p)
        except OSError:
            pass
    return None


def model_info(base, ref, prefer_mcmd=False):
    """(disk_bytes, n_xyz or None, is_mcmd).
    Engine refs say tris.md2; the tree may carry .md2 or .mcmd2.
    Default prefers .md2 (MD2-only binary); --mcmd2 prefers .mcmd2."""
    stem = ref[:-4] if ref.lower().endswith(".md2") else ref
    order = ((stem + ".mcmd2", stem + ".md2") if prefer_mcmd
             else (stem + ".md2", stem + ".mcmd2"))
    for cand in order:
        p = os.path.join(base, cand)
        try:
            with open(p, "rb") as f:
                hdr = f.read(64)
            size = os.path.getsize(p)
        except OSError:
            continue
        try:
            if hdr[:4] == b"MCMD":
                return size, struct.unpack("<I", hdr[8:12])[0], True
            if hdr[:4] == b"IDP2":
                return size, struct.unpack("<I", hdr[24:28])[0], False
        except struct.error:
            return size, None, False
        return size, None, False
    return None, None, False


def sound_info(base, ref):
    """(disk_bytes, samples or None, guessed_adpcm). Entity refs say .wav;
    the tree may carry .adpcm (4-bit mono) or .wav."""
    stem = ref[:-4] if ref.lower().endswith(".wav") else ref
    for cand in (stem + ".adpcm", stem + ".wav", ref):
        p = os.path.join(base, "sound", cand)
        try:
            size = os.path.getsize(p)
        except OSError:
            continue
        if cand.endswith(".adpcm"):
            return size, size * 2, True  # 4-bit mono
        # wav: parse fmt/data chunks for samples
        try:
            with open(p, "rb") as f:
                riff = f.read(12)
                if riff[:4] != b"RIFF":
                    return size, None, False
                ch = rate = width = None
                data_n = None
                while True:
                    hdr = f.read(8)
                    if len(hdr) < 8:
                        break
                    cid, clen = struct.unpack("<4sI", hdr)
                    body = f.read(clen + (clen & 1))
                    if cid == b"fmt " and len(body) >= 16:
                        _, ch, rate, _, _, width = struct.unpack("<HHIIHH", body[:16])
                    elif cid == b"data":
                        data_n = len(body)
                    if ch is not None and data_n is not None:
                        break
                if ch and rate and width and data_n:
                    return size, data_n // (width * ch), False
        except OSError:
            pass
        return size, None, False
    return None, None, False


def analyze_map(mappath, base, prefer_mcmd=False):
    data, secs = read_mcbsp(mappath)
    render = sum(secs[s][1] for s in RENDER_SECS if s in secs)
    collision = sum(secs[s][1] for s in COLLISION_SECS if s in secs)
    light = secs[SEC_LIGHTDATA][1] if SEC_LIGHTDATA in secs else 0

    models, noises = parse_entities(section_blob(data, secs, SEC_ENTSTRING))
    text = section_blob(data, secs, SEC_ENTSTRING).decode("latin-1")
    classnames = set(re.findall(r'"classname"\s+"([^"]+)"', text))
    cmodels, unmapped = classname_models(classnames)
    models |= cmodels
    texnames = tex_names(section_blob(data, secs, SEC_RTEXNAME))

    model_disk, pool = 0, 0
    missing_models = []
    for m in sorted(models):
        size, nxyz, is_mcmd = model_info(base, m, prefer_mcmd)
        if size is None:
            missing_models.append(m)
            continue
        model_disk += size
        if is_mcmd:
            # MCMD cache slot pool per resolved model (mcmd2.h):
            # MCMD_POOL_SLOTS x (MCMD_SLOT_HDR + num_xyz*4).
            pool += MCMD_POOL_SLOTS * (MCMD_SLOT_HDR + (nxyz or 0) * 4)

    tex_disk = 0
    missing_tex = 0
    for t in texnames:
        s = file_size(base, "textures", t + ".pvr")
        if s is None:
            s = file_size(base, "textures", t + ".wal")
        if s is None:
            missing_tex += 1
        else:
            tex_disk += s

    static_spu, stream_bytes, stream_n = 0, 0, 0
    stream_offenders = []
    missing_snd = []
    for n in sorted(noises):
        size, samples, _adpcm = sound_info(base, n)
        if size is None:
            missing_snd.append(n)
            continue
        if samples is not None and samples > SFXSTREAM_MAX_SAMPLES:
            # arena holds 4-bit 11025 mono: bytes = samples/2
            stream_bytes += samples // 2
            stream_n += 1
            stream_offenders.append((n, samples))
        else:
            static_spu += size  # uploaded whole (wav bytes ~= spu bytes)

    # Boss/long monster voices: code-precached per monster present, not in
    # the entity noise list. Upper bound (whole dir over the limit counts).
    mlong, mstatic = monster_sounds(base, classnames)
    static_spu += mstatic
    for n, samples in mlong:
        stream_bytes += samples // 2
        stream_n += 1
        stream_offenders.append((n, samples))

    hunk = render + collision + light + model_disk + pool
    return {
        "map": os.path.basename(mappath),
        "render": render, "collision": collision, "light": light,
        "models": len(models), "model_disk": model_disk, "pool": pool,
        "unmapped": unmapped,
        "textures": len(texnames), "tex_disk": tex_disk,
        "static_spu": static_spu,
        "stream_n": stream_n, "stream_bytes": stream_bytes,
        "stream_offenders": stream_offenders,
        "missing": (missing_models, missing_tex, missing_snd),
        "hunk": hunk,
    }


def kb(n):
    return n / 1024.0


def main():
    ap = argparse.ArgumentParser(description="static per-map RAM budget ranking")
    ap.add_argument("--maps", default="gamedata/minimal/baseq2/maps")
    ap.add_argument("--base", default="gamedata/minimal/baseq2")
    ap.add_argument("--order", default="gamedata/minimal/baseq2/maps.lst")
    ap.add_argument("--mcmd2", action="store_true",
                    help="prefer .mcmd2 over .md2 (default: MD2 build)")
    args = ap.parse_args()
    prefer_mcmd = args.mcmd2

    order = []
    try:
        with open(args.order) as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#"):
                    order.append(line.split()[0])
    except OSError:
        order = []

    mcbsps = {}
    for fn in os.listdir(args.maps):
        if fn.endswith(".mcbsp"):
            mcbsps[os.path.splitext(fn)[0]] = os.path.join(args.maps, fn)

    if not order:
        order = sorted(mcbsps)
        print("# no order file: directory-sorted (transitions meaningless)", file=sys.stderr)

    results = []
    stock = view_weapons(args.base)
    stock_disk = stock_pool = 0
    for m in stock:
        size, nxyz, is_mcmd = model_info(args.base, m, prefer_mcmd)
        if size is not None:
            stock_disk += size
            if is_mcmd:
                stock_pool += MCMD_POOL_SLOTS * (MCMD_SLOT_HDR + (nxyz or 0) * 4)
    print("# view-weapon stock (always loaded): %d models, %dKB disk+%dKB pool" % (
        len(stock), kb(stock_disk), kb(stock_pool)), file=sys.stderr)

    for name in order:
        if name not in mcbsps:
            print("# skip %s: no .mcbsp" % name, file=sys.stderr)
            continue
        try:
            r = analyze_map(mcbsps[name], args.base, prefer_mcmd)
            r["model_disk"] += stock_disk
            r["pool"] += stock_pool
            r["models"] += len(stock)
            r["hunk"] += stock_disk + stock_pool
            results.append(r)
        except Exception as e:  # noqa: BLE001 - one bad map must not kill the ranking
            print("# skip %s: %s" % (name, e), file=sys.stderr)

    print("%-10s %8s %8s %8s %8s %8s %8s %8s  %s" % (
        "map", "hunk", "render", "collis", "light", "models",
        "tex", "spu", "stream[slots/bytes]"))
    for r in sorted(results, key=lambda r: -r["hunk"]):
        sflag = ""
        if r["stream_n"] > SFXSTREAM_ARENA_SLOTS or \
                r["stream_bytes"] > SFXSTREAM_ARENA_SIZE:
            sflag = "  OVER!"
        print("%-10s %8.0f %8.0f %8.0f %8.0f %5d/%4.0f %8.0f %8.0f  %d/%dKB%s" % (
            r["map"], kb(r["hunk"]), kb(r["render"]), kb(r["collision"]),
            kb(r["light"]), r["models"], kb(r["model_disk"] + r["pool"]),
            kb(r["tex_disk"]), kb(r["static_spu"]),
            r["stream_n"], r["stream_bytes"] // 1024, sflag))
        for n, samples in sorted(r["stream_offenders"], key=lambda t: -t[1])[:4]:
            print("%-10s   stream: %-40s %d samples (%.1fs)" % (
                "", n, samples, samples / ADPCM_RATE))
        mm, mt, ms = r["missing"]
        if mm or r["unmapped"]:
            print("%-10s   models: %d unresolved files, %d code-precached(item/ammo/misc)" % (
                "", len(mm), r["unmapped"]))
        if mt or ms:
            print("%-10s   missing: %d tex, %d snd" % ("", mt, len(ms)))

    print("\n# transitions (consecutive SP order; static sum, real peak needs mapcycle):")
    worst = []
    for a, b in zip(results, results[1:]):
        combo = a["hunk"] + b["hunk"]
        worst.append((combo, a["map"], b["map"]))
    for combo, a, b in sorted(worst, reverse=True)[:10]:
        print("#   %-10s -> %-10s  hunk(a)+hunk(b) = %.0fKB" % (a, b, kb(combo)))

    print("\n# notes: hunk ~= sections + models + 12-slot MCMD pool for .mcmd2.",
          "Textures go to image/VRAM (shown separately).",
          "Stream set must fit 256KB/12 slots or maps fall back to silence.",
          "Item/ammo/misc world models are code-precached: counted as",
          "unmapped here, resolved by the in-engine mapcycle run.")


if __name__ == "__main__":
    main()