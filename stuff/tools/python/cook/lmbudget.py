#!/usr/bin/env python3
"""
lmbudget.py -- offline lightmap-alternative budget per map (Dreamcast 16MB).

Sibling of mapbudget.py: reads .mcbsp containers (MCB1, see cook/mcbsp.py)
and estimates what each way of getting light onto the world would cost.
NO engine changes, NO emulator run: every number comes from the container.

Why this exists: the PVR has no multitexture, so today the world pays two
passes (opaque base + TR DST_COLOR multiply against a 128x128 RGB565
lightmap atlas). The two known ways out are:

  A) bake tex * lightmap into one texture (Q1/Q2 software-renderer surface
     cache) -> one pass, but the baked texture must be materialized.
     A1 = bake at luxel density (16 world units/texel): VRAM ~= the lightmap
          we already pay, but texture detail is destroyed.
     A2 = bake at texture density (texture-space bbox): detail survives,
          VRAM explodes with UV repetition and per-surface copies.
  B) subdivide the surface in the baker and use the existing per-vertex
     light path (PVR_LightVertex samples lightdata at runtime, so animated
     styles and r_dynamic 1 keep working): one pass, VRAM unchanged,
     pays in vertices instead.

Estimates (all RGB565 = 2 B/texel unless noted):

  lm_atlas   : today's lightmap cost. luxels = (ext>>4 + 1) per axis,
               packed into 128x128 blocks by the shared skyline allocator;
               reported as luxel bytes and as packed VRAM with 25% packing
               waste (measured atlases pack better, so this is an upper
               bound).
  A1         : sum(luxels) * 2 B. Same texel count as the lightmap.
  A2         : sum((ext_s+1) * (ext_t+1)) * 2 B -- texture-space bbox per
               surface, i.e. one copy per surface, repetition included.
               Also reports the repetition factor distribution (A2/A1) and
               what VQ would give (4 bpp, 1/4 of RGB565) as a lower bound.
  B          : current polygon verts (sum of face numedges) vs a 16-unit
               subdivision grid (world extent from ext * |vecs|). Reports
               the vertex multiplier and the extra verts/frame at the
               measured 216-lit-surfaces viewpoint (IA/dumps-20261212).

Usage:
  python3 lmbudget.py                     # default maps dir
  python3 lmbudget.py --maps DIR [--base DIR] [map ...]
  python3 lmbudget.py --verbose base1     # per-surface histogram

Stdlib only. Read-only.
"""

import argparse
import math
import os
import struct
import sys

SEC_RVERTEX = 13
SEC_REDGE = 14
SEC_RSURFEDGE = 15
SEC_RTEXINFO = 17
SEC_RTEXNAME = 18
SEC_RFACE = 19
SEC_LIGHTDATA = 25

FACE_STRIDE = 32
TEXINFO_STRIDE = 44
VERTEX_STRIDE = 12
EDGE_STRIDE = 8
SURFEDGE_STRIDE = 4

LUXEL_SHIFT = 4          # 16 world units per luxel (PVR_LUXEL_SHIFT)
LM_BLOCK = 128           # atlas block (PVR_LM_BLOCK)
RGB565_BYTES = 2
PACK_WASTE = 1.25        # skyline packing overhead, upper bound
VRAM_TOTAL = 8 * 1024 * 1024
# Measured viewpoint (IA/investigacion-metricas.md section 8, base1):
LIT_SURFS_FRAME = 216
VERTS_PER_SURF = 5.82
# Measured SH-4 cost per vertex (base1 viewpoint, same dumps):
#   R_WorldLightmap 3.805 ms / 1258 verts = 3.02 us  (gather+transform+emit)
#   vertex mode - LM mode base = 3.856 ms / 1258 verts = 3.07 us (lighting)
US_EMIT_PER_VERT = 3.02
US_LIGHT_PER_VERT = 3.07
# Lower bound for the emit: a compact sequential buffer (alias-like,
# R_AliasEmit 4.586 ms / ~4000 verts = 1.15 us) instead of the scattered
# world polys. A subdivided bake would emit from one contiguous array.
US_EMIT_COMPACT = 1.15
SUBDIV_STEPS = (16, 32, 64)
# Bake density multipliers over the luxel grid (1 = 16u/texel).
# texels = luxels * N^2; N trades VRAM for texture sharpness.
BAKE_DENSITY = (1, 2, 4)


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


def parse_faces(blob):
    """Yield (firstedge, numedges, texinfo_idx, texmins, extents, lightofs)."""
    n = len(blob) // FACE_STRIDE
    for i in range(n):
        off = i * FACE_STRIDE
        firstedge, numedges, flags, plane_idx, texinfo_idx = \
            struct.unpack_from("<iHHIi", blob, off)
        texmin_s, texmin_t, ext_s, ext_t = \
            struct.unpack_from("<hhhh", blob, off + 16)
        lightofs, = struct.unpack_from("<i", blob, off + 28)
        yield (firstedge, numedges, flags, texinfo_idx,
               texmin_s, texmin_t, ext_s, ext_t, lightofs)


def parse_texinfo(blob):
    """vecs[0] (s) and vecs[1] (t) per texinfo; used only for the world
    scale of the B variant (|vecs| = world units per texel)."""
    out = []
    for i in range(len(blob) // TEXINFO_STRIDE):
        off = i * TEXINFO_STRIDE
        v = struct.unpack_from("<8f", blob, off)
        s_len = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
        t_len = math.sqrt(v[4] * v[4] + v[5] * v[5] + v[6] * v[6])
        out.append((s_len, t_len))
    return out


def parse_texnames(blob):
    names = []
    for i in range(0, len(blob), 32):
        name = blob[i:i + 32].split(b"\x00")[0].decode("latin-1", "replace")
        names.append(name)
    return names


def png_dims(path):
    """Width/height from a PNG IHDR (staging PNG keeps the original dims;
    the mirror .pvr is POT-boxed, so it is not used for the repetition)."""
    try:
        with open(path, "rb") as f:
            head = f.read(33)
    except OSError:
        return None
    if head[:8] == b"\x89PNG\r\n\x1a\n" and head[12:16] == b"IHDR":
        return struct.unpack_from(">II", head, 16)
    return None


def find_texture(dirs, name):
    """Resolve a Q2 texture name (folder/name) to a staging PNG."""
    for base in dirs:
        p = os.path.join(base, "textures", name + ".png")
        if os.path.exists(p):
            return p
    return None


def analyze(map_path, tex_dirs, verbose=False):
    data, secs = read_mcbsp(map_path)
    faces = list(parse_faces(section_blob(data, secs, SEC_RFACE)))
    texinfo = parse_texinfo(section_blob(data, secs, SEC_RTEXINFO))
    names = parse_texnames(section_blob(data, secs, SEC_RTEXNAME))
    lightdata = len(section_blob(data, secs, SEC_LIGHTDATA))

    n_lit = 0
    luxels = 0
    a1_texels = 0
    a2_texels = 0
    verts_now = 0
    verts_b = {n: 0 for n in SUBDIV_STEPS}
    reps = []
    missing_tex = set()

    for (firstedge, numedges, flags, ti, tms, tmt, es, et, lightofs) in faces:
        if lightofs < 0 or es <= 0 or et <= 0:
            continue          # unlit (sky/trigger/vertex-lit) surface
        n_lit += 1

        lx = (es >> LUXEL_SHIFT) + 1
        ly = (et >> LUXEL_SHIFT) + 1
        n = lx * ly
        luxels += n
        a1_texels += n

        # texture-space bbox (ext is already in texels; +1 = inclusive edge)
        tb = (es + 1) * (et + 1)
        a2_texels += tb

        verts_now += numedges

        # B: world extent from texinfo scale, then a 16-unit grid
        if 0 <= ti < len(texinfo):
            sl, tl = texinfo[ti]
        else:
            sl, tl = 1.0, 1.0
        ws = es * sl
        wt = et * tl
        for step in SUBDIV_STEPS:
            gx = int(ws // step) + 2
            gy = int(wt // step) + 2
            verts_b[step] += gx * gy

        # repetition factor of the texture over this surface
        tn = names[ti] if 0 <= ti < len(names) else ""
        tp = find_texture(tex_dirs, tn) if tn else None
        dims = png_dims(tp) if tp else None
        if dims:
            reps.append(tb / float(dims[0] * dims[1]))
        elif tn:
            missing_tex.add(tn)

    return {
        "faces": len(faces),
        "lit": n_lit,
        "luxels": luxels,
        "a1_texels": a1_texels,
        "a2_texels": a2_texels,
        "verts_now": verts_now,
        "verts_b": verts_b,
        "reps": reps,
        "missing": missing_tex,
        "lightdata": lightdata,
        "name": os.path.basename(map_path),
    }


def vmult(now, then):
    return then / float(now) if now else 0.0


def mb(nbytes):
    return nbytes / (1024.0 * 1024.0)


def pct(x, total):
    return 100.0 * x / total if total else 0.0


def report(r, verbose=False):
    if not r["lit"]:
        print(f"{r['name']:20s} no lit surfaces")
        return
    lm_packed = r["luxels"] * RGB565_BYTES * PACK_WASTE
    a1 = r["a1_texels"] * RGB565_BYTES
    a1_vq = r["a1_texels"] * 0.5          # 4 bpp
    a2 = r["a2_texels"] * RGB565_BYTES
    a2_vq = r["a2_texels"] * 0.5
    reps = r["reps"]
    med = sorted(reps)[len(reps) // 2] if reps else 0.0
    mx = max(reps) if reps else 0.0

    # per-frame numbers: the measured viewpoint sees 216 lit surfaces out of
    # the map's lit set. VRAM only has to hold what is resident/visible.
    share = min(1.0, LIT_SURFS_FRAME / float(r["lit"]))
    avg_a2 = a2 / float(r["lit"])
    avg_a1 = a1 / float(r["lit"])
    a2_frame = avg_a2 * LIT_SURFS_FRAME
    a1_frame = avg_a1 * LIT_SURFS_FRAME
    today_ms = (LIT_SURFS_FRAME * VERTS_PER_SURF) * \
        (US_EMIT_PER_VERT * 2) / 1000.0

    print(f"== {r['name']}")
    print(f"   faces {r['faces']}, lit {r['lit']} "
          f"({pct(r['lit'], r['faces']):.0f}%), "
          f"lightdata {r['lightdata'] / 1024.0:.0f} KB, "
          f"luxels {r['luxels']}")
    print(f"   today  lightmap atlases : {mb(lm_packed):6.2f} MB packed "
          f"({pct(lm_packed, VRAM_TOTAL):.0f}% of 8 MB), "
          f"~{a1_frame / 1024.0:.0f} KB visible")
    print(f"   A1     bake @ luxel     : {mb(a1):6.2f} MB RGB565 "
          f"({pct(a1, VRAM_TOTAL):.0f}%), VQ {mb(a1_vq):.2f} MB; "
          f"~{a1_frame / 1024.0:.0f} KB visible -- replaces the lightmap, "
          f"but texture detail drops to 16u/texel")
    print(f"   A2     bake @ texel     : {mb(a2):6.2f} MB RGB565 "
          f"({pct(a2, VRAM_TOTAL):.0f}%), VQ {mb(a2_vq):.2f} MB; "
          f"~{a2_frame / 1024.0 / 1024.0:.2f} MB visible "
          f"(repetition median {med:.2f}x max {mx:.1f}x)")
    print(f"   A1b    bake @ Nx luxel   : sharpness vs VRAM "
          f"(N=1 is 16u/texel):")
    for n in BAKE_DENSITY:
        t = r["luxels"] * n * n
        b = t * RGB565_BYTES
        vis = b / float(r["lit"]) * LIT_SURFS_FRAME
        print(f"        N={n} ({(1 << LUXEL_SHIFT) // n}u/texel)"
              f": {mb(b):6.2f} MB ({pct(b, VRAM_TOTAL):5.0f}%), "
              f"VQ {mb(b / 4.0):5.2f} MB, visible ~{vis / 1024.0 / 1024.0:.2f} MB")
    print(f"   B      subdivide        : map {r['verts_now']} -> "
          f"{r['verts_b'][SUBDIV_STEPS[0]]} verts "
          f"({vmult(r['verts_now'], r['verts_b'][SUBDIV_STEPS[0]]):.1f}x at "
          f"{SUBDIV_STEPS[0]}u); per-frame vs "
          f"{LIT_SURFS_FRAME * VERTS_PER_SURF:.0f} today "
          f"(1 pass, CPU range = compact/scattered emit):")
    for step in SUBDIV_STEPS:
        vf = r["verts_b"][step] * share
        lo = vf * (US_LIGHT_PER_VERT + US_EMIT_COMPACT) / 1000.0
        hi = vf * (US_LIGHT_PER_VERT + US_EMIT_PER_VERT) / 1000.0
        print(f"        {step:2d}u grid: {vf:6.0f} verts/frame, "
              f"world CPU ~{lo:.1f}-{hi:.1f} ms "
              f"(today ~{today_ms:.1f} ms, 2 passes)")
    if r["missing"]:
        print(f"   textures unresolved: {len(r['missing'])} of "
              f"{len(reps) + len(r['missing'])} "
              f"(e.g. {sorted(r['missing'])[:3]})")
    if verbose and reps:
        buckets = {}
        for v in reps:
            k = int(min(v, 8))
            buckets[k] = buckets.get(k, 0) + 1
        print("   repetition histogram (1=one tile):",
              ", ".join(f"{k}x:{n}" for k, n in sorted(buckets.items())))


def main(argv):
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    repo = os.path.abspath(os.path.join(here, "..", "..", ".."))
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--maps", default=os.path.join(
        repo, "gamedata", "minimal", "baseq2", "maps"))
    ap.add_argument("--base", default=os.path.join(
        repo, "gamedata", "minimal", "baseq2"))
    ap.add_argument("--tex", default=os.path.join(
        repo, "gamedata", "assets"),
        help="staging tree with original-dim PNGs (repetition factor)")
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("names", nargs="*", help="map names (default: all)")
    args = ap.parse_args(argv[1:])

    if args.names:
        paths = [os.path.join(args.maps, m) if not m.endswith(".mcbsp")
                 else m for m in args.names]
    else:
        try:
            files = sorted(f for f in os.listdir(args.maps)
                           if f.endswith(".mcbsp"))
        except OSError as e:
            print(f"{args.maps}: {e}")
            return 1
        paths = [os.path.join(args.maps, f) for f in files]

    rc = 0
    for p in paths:
        if not p.endswith(".mcbsp"):
            p += ".mcbsp"
        if not os.path.exists(p):
            print(f"{p}: not found")
            rc = 1
            continue
        try:
            report(analyze(p, [args.tex, args.base], args.verbose), args.verbose)
        except ValueError as e:
            print(f"{p}: {e}")
            rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
