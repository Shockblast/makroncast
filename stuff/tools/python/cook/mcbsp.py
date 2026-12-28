"""MCBSP offline baker: IBSP38 -> MCB1 (.mcbsp).

Bakes the runtime parse work of CM_LoadMap (collision) and
Mod_LoadBrushModelImplementation (render geometry) into a pre-parsed
file, so the engine can bulk-copy sections into the hunk island instead
of walking lumps. Pointers are baked as u32 indices; runtime scratch
fields (visframe, chains, floodnum, checkcount...) are omitted - the
loader zero-fills them.

File layout (all little-endian):
    header 32B: magic "MCB1", version, flags, bsp_size, bsp_crc32,
                num_sections, bsp_checksum, bake_input_sig
    dir: num_sections x (u32 id, u32 offset, u32 size)
    sections contiguous, each 4-byte aligned

Usage:
    ./mkdc cook --mcbsp [--jobs N] [--force] [--name SUBSTR] [--remove]
    python3 -m cook.mcbsp [--dir DIR] ...
"""

import argparse
import array
import hashlib
import multiprocessing
import os
import struct
import sys
import time
import zlib
from math import ceil, floor, sqrt

from lib import report
from model.paths import get_resolver
from cook.dedup import DEDUP_TEXDIR

# ── Texture dedup (cmon/) ──────────────────────────────────────────────
#
# Textures whose every occurrence across folders is byte-identical (and whose
# _glow partner is likewise identical) are relocated to textures/cmon/ by
# `mkdc dedup --apply`. At bake time their texinfo name is rewritten from
# `folder/name` to `cmon/name` so the engine resolves the shared copy.
#
# The movable set is loaded from build/textures.db (produced by `mkdc dedup`),
# falling back to a live scan of the staging textures when the DB is missing.

def _rewrite_texname(raw32: bytes, movable: set) -> bytes:
    """Rewrite a texinfo name slot (32 bytes) to textures/{DEDUP_TEXDIR}/
    when its basename is in the movable set; otherwise return it unchanged.

    Matching is case-insensitive and the output is lowercased: the cooked
    texture files on disk are always lowercase, while the BSP texinfo names
    may carry any case (e.g. "e1u1/FLAT1_2")."""
    if not movable:
        return raw32
    name = raw32.split(b"\0", 1)[0]
    if not name:
        return raw32
    s = name.decode("latin1")
    base = s.rsplit("/", 1)[-1] if "/" in s else s
    if base.lower() in movable:
        rewritten = (DEDUP_TEXDIR + "/" + base.lower()).encode("latin1")
        # Fixed-width 32-byte slot; keep a NUL terminator.
        if len(rewritten) > 31:
            raise ValueError(
                f"texinfo name {s!r} too long after {DEDUP_TEXDIR}/ rewrite "
                f"({len(rewritten)} bytes > 31)")
        return rewritten.ljust(32, b"\0")
    return raw32


def _bake_source_digest() -> bytes:
    """Digest of the baker/fuse sources (changes force re-bakes)."""
    h = hashlib.sha256()
    h.update(BAKER_SIG_TAG)
    h.update(struct.pack("<I", VERSION))
    here = os.path.dirname(os.path.abspath(__file__))
    for fn in ("mcbsp.py", "fuse.py"):
        with open(os.path.join(here, fn), "rb") as f:
            h.update(fn.encode("latin1") + b"\0" + f.read() + b"\0")
    return h.digest()


def bake_input_state(movable: set, fuse: bool, apply_path: str = None) -> bytes:
    """Shared per-invocation state for the stored input signature."""
    h = hashlib.sha256()
    h.update(_bake_source_digest())
    h.update(b"fuse\0" + (b"1" if fuse else b"0") + b"\0")
    names = sorted(movable or ())
    h.update(b"movable\0")
    for name in names:
        h.update(name.encode("latin1") + b"\n")
    h.update(b"\0")
    if apply_path:
        with open(apply_path, "rb") as f:
            h.update(b"apply\0" + f.read() + b"\0")
    return h.digest()


def map_input_sig(state: bytes, mapname: str, src_path: str,
                  apply_path: str = None) -> int:
    """32-bit input signature for one map (stored in the header tail)."""
    h = hashlib.sha256()
    h.update(state)
    h.update(b"map\0" + mapname.encode("latin1") + b"\0")
    try:
        h.update(struct.pack("<Q", os.path.getsize(src_path)))
    except OSError:
        pass
    # Entity fixes are resolved by map name + ent-lump CRC; include every
    # candidate file for this map so adding/changing/removing one re-bakes.
    fixdir = _mapfixes_dir()
    if os.path.isdir(fixdir):
        fixes = sorted(e for e in os.listdir(fixdir)
                       if e == mapname + ".ent" or
                       (e.startswith(mapname + "@") and e.endswith(".ent")))
        for entry in fixes:
            try:
                with open(os.path.join(fixdir, entry), "rb") as f:
                    data = f.read()
            except OSError:
                continue
            h.update(b"fix\0" + entry.encode("latin1") + b"\0" + data + b"\0")
    # Review marks in fused space depend on the sidecar written by the
    # previous bake; include it so a changed mapping re-bakes too.
    if apply_path:
        sidecar = os.path.splitext(src_path)[0] + ".fusemap.json"
        try:
            with open(sidecar, "rb") as f:
                h.update(b"fusemap\0" + f.read() + b"\0")
        except OSError:
            pass
    sig = zlib.crc32(h.digest()) & 0xFFFFFFFF
    return sig if sig else 1


def _stored_input_sig(path: str):
    """Header input signature of an existing .mcbsp, or None."""
    try:
        with open(path, "rb") as f:
            hdr = f.read(HEADER_SIZE)
    except OSError:
        return None
    if len(hdr) != HEADER_SIZE:
        return None
    magic, ver, _flags, _size, _crc, _nsec, _checksum, sig = \
        F_HEADER.unpack(hdr)
    if magic != MAGIC or ver != VERSION:
        return None
    return sig


def _load_movable() -> set:
    import config
    from cook import dedup

    db = str(config.cfg.BUILD_DIR / "textures.db")
    if os.path.exists(db):
        movable = dedup.read_movable_from_db(db)
        if movable:
            return movable
    rows = dedup._scan_tree(str(config.cfg.ASSETS_DIR))
    movable = dedup.movable_from_rows(rows)
    if not movable:
        # Post-apply staging without DB (e.g. wiped build dir): relocated
        # names live only in textures/{DEDUP_TEXDIR}/ as single occurrences,
        # so the row analysis above yields an empty set. Anything present in
        # there with no per-folder counterpart left was relocated by
        # definition, so treat it as movable to avoid a silent no-rewrite.
        per_folder = {r["name"] for r in rows
                      if r["folder"] != DEDUP_TEXDIR}
        movable |= {r["name"] for r in rows
                    if r["folder"] == DEDUP_TEXDIR and
                    r["name"] not in per_folder}
    return movable

# ── Format constants ──────────────────────────────────────────────────

MAGIC = b"MCB1"
VERSION = 3
HEADER_SIZE = 32
DIR_ENTRY_SIZE = 12
ALIGN = 4

# Baker input signature stored in the header's last word. It covers the
# baker/fuse sources, dedup movable set, entity fixes and review marks, so
# `cook --mcbsp` can detect stale containers without a manual --force.
BAKER_SIG_TAG = b"mcb1-bake-input-v1\0"

# Section ids (collision first, then render)
SEC_CMODEL      = 1   # {3f mins, 3f maxs, 3f origin, i headnode}          40B
SEC_CMAPSURFACE = 2   # {16s name, i flags, i value, 32s rname}            56B
SEC_CLEAFBRUSH  = 3   # H[]                                                 2B
SEC_CBRUSHSIDE  = 4   # {I plane_idx, i surface_idx}                        8B
SEC_CBRUSH      = 5   # {i contents, I numsides, I firstbrushside}         12B
SEC_CLEAF       = 6   # {i contents, i cluster, i area,
#                       H firstleafbrush, H numleafbrushes}                16B
SEC_CPLANE      = 7   # {3f normal, f dist, B type, B signbits, 2x pad}    20B
SEC_CNODE       = 8   # {I plane_idx, i children[2]}                       12B
SEC_CAREA       = 9   # {i numareaportals, i firstareaportal}               8B
SEC_CAREAPORTAL = 10  # {i portalnum, i otherarea}                          8B
SEC_VIS         = 11  # raw visibility blob
SEC_ENTSTRING   = 12  # raw entity string bytes

SEC_RVERTEX     = 13  # {3f position}                                      12B
SEC_REDGE       = 14  # OBSOLETE (baker v3+): replaced by direct ring verts
SEC_RSURFEDGE   = 15  # H[] ring vertex index per face ring entry (v3+)      2B
SEC_RPLANE      = 16  # same layout as SEC_CPLANE (renderer's own copy)
SEC_RTEXINFO    = 17  # {8f vecs, i flags, i numframes, i next_idx}        44B
SEC_RTEXNAME    = 18  # char[32] slots (texinfo_t.texture)
SEC_RFACE       = 19  # {i firstedge, H numedges, H flags(render), I plane_idx,
#                       i texinfo_idx, h texmin_s, h texmin_t,
#                       h ext_s, h ext_t, 4B styles, i lightofs}           32B
SEC_RMARKSURF   = 20  # I[] surface indices
SEC_RVIS        = 21  # OBSOLETE (baker v3+): renderer shares sec 11
SEC_RLEAF       = 22  # {6f minmaxs, i contents, i cluster, i area,
#                       I firstmark_idx, I nummarks}                       44B
SEC_RNODE       = 23  # {6f minmaxs, i contents(CONTENTS_NODE), I plane_idx,
#                       i child0, i child1, H firstsurface, H numsurf}     44B
SEC_RSUBMODEL   = 24  # {3f mins, 3f maxs, 3f origin, f radius, i firstnode,
#                       i firstmodelsurface, i nummodelsurfaces}           52B
SEC_LIGHTDATA   = 25  # raw lighting blob

SECTION_STRIDE = {
    SEC_CMODEL: 40, SEC_CMAPSURFACE: 56, SEC_CLEAFBRUSH: 2, SEC_CBRUSHSIDE: 8,
    SEC_CBRUSH: 12, SEC_CLEAF: 16, SEC_CPLANE: 20, SEC_CNODE: 12,
    SEC_CAREA: 8, SEC_CAREAPORTAL: 8,
    SEC_RVERTEX: 12, SEC_RSURFEDGE: 2, SEC_RPLANE: 20,
    SEC_RTEXINFO: 44, SEC_RTEXNAME: 32, SEC_RFACE: 32, SEC_RMARKSURF: 4,
    SEC_RLEAF: 44, SEC_RNODE: 44, SEC_RSUBMODEL: 52,
}

# Engine limits (files.h) - warn-only checks
MAX_MAP_EDGES = 128000
MAX_MAP_SURFEDGES = 256000
MAX_MAP_LIGHTING = 0x200000
MAX_MAP_VISIBILITY = 0x100000
MAX_MAP_ENTSTRING = 0x40000

# Lump indices (IBSP38)
L_ENTITIES, L_PLANES, L_VERTEXES, L_VISIBILITY, L_NODES, L_TEXINFO, \
    L_FACES, L_LIGHTING, L_LEAFS, L_LEAFFACES, L_LEAFBRUSHES, L_EDGES, \
    L_SURFEDGES, L_MODELS, L_BRUSHES, L_BRUSHSIDES, L_POP, L_AREAS, \
    L_AREAPORTALS = range(19)

# Disk struct formats ('<' = packed, no native alignment)
F_HEADER = struct.Struct('<4sIIIIIII')     # magic + 7 words = 32B
F_DIR_ENTRY = struct.Struct('<III')
F_LUMP = struct.Struct('<ii')
F_DMODEL = struct.Struct('<6f3fi2i')       # 48
F_DPLANE = struct.Struct('<3ffi')          # 20
F_DNODE = struct.Struct('<i2i3h3hHH')      # 28
F_TEXINFO = struct.Struct('<8fii32si')     # 76
F_DFACE = struct.Struct('<Hhihh4Bi')       # 20
F_DLEAF = struct.Struct('<ihh3h3hHHHH')    # 28
F_DBRUSHSIDE = struct.Struct('<Hh')        # 4
F_DBRUSH = struct.Struct('<3i')            # 12
F_DAREA = struct.Struct('<2i')             # 8
F_DAREAPORTAL = struct.Struct('<2i')       # 8
F_DEDGE = struct.Struct('<2H')             # 4

# Baked section formats
F_CMODEL = struct.Struct('<3f3f3fi')       # 40
F_CMAPSURFACE = struct.Struct('<16sii32s') # 56
F_CBRUSHSIDE = struct.Struct('<Ii')        # 8
F_CBRUSH = struct.Struct('<iII')           # 12
F_CLEAF = struct.Struct('<iiiHH')          # 16
F_CPLANE = struct.Struct('<3ffBB2x')       # 20
F_CNODE = struct.Struct('<Iii')            # 12
F_CAREA = struct.Struct('<ii')             # 8
F_REDGE = struct.Struct('<HHI')            # 8
F_RTEXINFO = struct.Struct('<8fiii')       # 44
F_RFACE = struct.Struct('<iHhIihhhhBBBBi') # 32
F_RLEAF = struct.Struct('<6fiiiII')        # 44
F_RNODE = struct.Struct('<6fiIiiHH')       # 44
F_RSUBMODEL = struct.Struct('<3f3f3ffiii') # 52

# Renderer surface flags (r_shared.h enum; distinct from texinfo flags!)
SURF_PLANEBACK = 0x02
SURF_DRAWTURB = 0x10
# Texinfo flags (shared.h)
TI_SURF_SKY = 0x4
TI_SURF_WARP = 0x8
TI_SURF_NODRAW = 0x80
TI_NONOPAQUE = TI_SURF_SKY | TI_SURF_WARP | TI_SURF_NODRAW

CONTENTS_SOLID = 1
CONTENTS_NODE = -1


def _f32(x: float) -> float:
    """Round to IEEE-754 binary32, matching C float arithmetic."""
    return struct.unpack('<f', struct.pack('<f', x))[0]


def _f32_len(x: float, y: float, z: float) -> float:
    """VectorLength(): sqrt(v0*v0 + v1*v1 + v2*v2), float32 steps."""
    d = _f32(_f32(_f32(x * x) + _f32(y * y)) + _f32(z * z))
    return _f32(sqrt(d))


def _clean_ring_indices(ring):
    """Conservative local render-ring cleanup (mirror of lab_clean_ring).

    Removes exact consecutive duplicates, zero-area spikes A->B->A and
    exactly collinear vertices (dot > 0, cross == 0). Near-collinear
    vertices are kept: dropping them changes the rendered boundary
    (topology/shape drift even when sub-pixel). Index 0 is never
    removed (fan origin of fused/door faces) and each pass stops at 3
    vertices. Returns the list of surviving ring indices in order.

    This is only the *local* pass. The caller must keep a removed vertex
    whenever the same position is structural in another face (T-junction):
    dropping it alone leaves a long edge against split neighbour edges and
    opens single-pixel sky cracks. bake_render arbitrates that globally.
    """
    n = len(ring)
    if n <= 0:
        return []
    alive = [True] * n
    count = n
    if n < 3:
        return list(range(n))
    changed = True
    while changed and count > 3:
        changed = False
        for i in range(1, n):
            if count <= 3:
                break
            if not alive[i]:
                continue
            p = i
            while True:
                p = (p + n - 1) % n
                if alive[p]:
                    break
            r = i
            while True:
                r = (r + 1) % n
                if alive[r]:
                    break
            if p == i or r == i or p == r:
                continue
            vp, vq, vr = ring[p], ring[i], ring[r]
            if vq == vp or vq == vr:          # exact duplicate neighbour
                alive[i] = False
                count -= 1
                changed = True
                continue
            if vp == vr:                       # zero-area spike A->B->A
                alive[i] = False
                count -= 1
                changed = True
                continue
            ax, ay, az = vq[0] - vp[0], vq[1] - vp[1], vq[2] - vp[2]
            bx, by, bz = vr[0] - vq[0], vr[1] - vq[1], vr[2] - vq[2]
            l1 = ax * ax + ay * ay + az * az
            l2 = bx * bx + by * by + bz * bz
            dot = ax * bx + ay * by + az * bz
            cx = ay * bz - az * by
            cy = az * bx - ax * bz
            cz = ax * by - ay * bx
            cr2 = cx * cx + cy * cy + cz * cz
            if (dot > 0.0 and l1 > 1e-12 and l2 > 1e-12 and
                    cr2 == 0.0):
                alive[i] = False
                count -= 1
                changed = True
    return [i for i in range(n) if alive[i]]


def _s32(v: int) -> int:
    """Wrap to signed 32-bit like a C int assignment."""
    v &= 0xFFFFFFFF
    return v - 0x100000000 if v >= 0x80000000 else v


def _validate_tjunctions(rings, face_flags, face_submodels):
    """Find T-junction vertices on opaque face edges.

    For every edge A->B of an opaque face, look for a vertex position owned
    by another opaque face of the same submodel that lies strictly inside
    AB (collinear, not an endpoint, not one of the face's own vertices).
    Uses a coarse 3D spatial grid (cells of 64 units, 3x3x3 neighbourhood
    around samples along the edge) so the check scales to full maps.

    Returns (violations, examples). This is a diagnostic oracle: preexisting
    qbsp cracks may be present before our cleanup; the bake reports raw vs
    final counts so regressions are visible.
    """
    cell = 64.0
    inv_cell = 1.0 / cell
    grids = {}
    own_sets = []
    opaque = []
    for fi, ring in enumerate(rings):
        flags = face_flags[fi]
        is_opaque = (not (flags & TI_NONOPAQUE)) and len(ring) >= 3
        opaque.append(is_opaque)
        own_sets.append(set(ring) if is_opaque else None)
        if not is_opaque:
            continue
        g = grids.setdefault(face_submodels[fi], {})
        for p in ring:
            key = (int(floor(p[0] * inv_cell)),
                   int(floor(p[1] * inv_cell)),
                   int(floor(p[2] * inv_cell)))
            bucket = g.get(key)
            if bucket is None:
                bucket = set()
                g[key] = bucket
            bucket.add(p)

    tol2 = 0.05 * 0.05
    violations = 0
    examples = []
    for fi, ring in enumerate(rings):
        if not opaque[fi]:
            continue
        g = grids[face_submodels[fi]]
        own = own_sets[fi]
        n = len(ring)
        for ei in range(n):
            a = ring[ei]
            b = ring[(ei + 1) % n]
            dx = b[0] - a[0]
            dy = b[1] - a[1]
            dz = b[2] - a[2]
            l2 = dx * dx + dy * dy + dz * dz
            if l2 <= 1e-12:
                continue
            steps = max(1, int(sqrt(l2) * inv_cell * 2.0))
            cand = set()
            for s in range(steps + 1):
                t = s / steps
                px = a[0] + dx * t
                py = a[1] + dy * t
                pz = a[2] + dz * t
                cx = int(floor(px * inv_cell))
                cy = int(floor(py * inv_cell))
                cz = int(floor(pz * inv_cell))
                for ox in (-1, 0, 1):
                    for oy in (-1, 0, 1):
                        for oz in (-1, 0, 1):
                            bucket = g.get((cx + ox, cy + oy, cz + oz))
                            if bucket:
                                cand.update(bucket)
            if not cand:
                continue
            for p in cand:
                if p in own:
                    continue
                vx = p[0] - a[0]
                vy = p[1] - a[1]
                vz = p[2] - a[2]
                dot = vx * dx + vy * dy + vz * dz
                if dot <= 1e-6 * l2 or dot >= (1.0 - 1e-6) * l2:
                    continue
                cx = vy * dz - vz * dy
                cy = vz * dx - vx * dz
                cz = vx * dy - vy * dx
                if cx * cx + cy * cy + cz * cz <= tol2 * l2:
                    violations += 1
                    if len(examples) < 5:
                        examples.append((fi, ei, p))
    return violations, examples


# ── MD4 (Com_BlockChecksum parity with src/common/md4.c) ─────────────

_M32 = 0xFFFFFFFF


def _rol32(x: int, n: int) -> int:
    return ((x << n) | (x >> (32 - n))) & _M32


def _md4(data: bytes) -> bytes:
    """Standard MD4 (RFC 1320), matching PerformMD4 in md4.c."""
    msg_len = len(data)
    padded = data + b'\x80'
    padded += b'\x00' * ((56 - len(padded) % 64) % 64)
    padded += struct.pack('<Q', (msg_len * 8) & 0xFFFFFFFFFFFFFFFF)

    h = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476]

    def f(x, y, z): return (x & y) | (~x & z) & _M32
    def g(x, y, z): return (x & y) | (x & z) | (y & z)
    def hh(x, y, z): return x ^ y ^ z

    r2_k = [0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15]
    r2_s = [3, 5, 9, 13] * 4
    r3_k = [0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15]
    r3_s = [3, 9, 11, 15] * 4

    for off in range(0, len(padded), 64):
        x = struct.unpack('<16I', padded[off:off + 64])
        a, b, c, d = h
        r1_s = [3, 7, 11, 19] * 4
        for i in range(16):
            a = _rol32((a + f(b, c, d) + x[i]) & _M32, r1_s[i])
            a, b, c, d = d, a, b, c
        for k, s in zip(r2_k, r2_s):
            a = _rol32((a + g(b, c, d) + x[k] + 0x5A827999) & _M32, s)
            a, b, c, d = d, a, b, c
        for k, s in zip(r3_k, r3_s):
            a = _rol32((a + hh(b, c, d) + x[k] + 0x6ED9EBA1) & _M32, s)
            a, b, c, d = d, a, b, c
        h = [(v + n) & _M32 for v, n in zip(h, (a, b, c, d))]

    return struct.pack('<4I', *h)


def com_block_checksum(data: bytes) -> int:
    """Com_BlockChecksum(): XOR of the four LE words of the MD4 digest."""
    d = struct.unpack('<4I', _md4(data))
    return (d[0] ^ d[1] ^ d[2] ^ d[3]) & _M32


def resolve_checksum_source(src_path: str) -> tuple:
    """Returns (hash_bytes, tag) for the checksum embedding.

    Always the original .bsp: with the bsplite scheme retired, the only
    IBSP38 source of truth left is the staging .bsp itself. Bench maps
    that ship a raw .bsp in the mirror get exact parity; regular maps
    exist solely as .mcbsp and always hit the CM fast path.
    """
    with open(src_path, 'rb') as f:
        return f.read(), 'bsp'


# ── Quake II CRC-16/CCITT (matches src/common/crc.c CRC_Block) ─────────

def _crc16_table():
    tab = []
    for i in range(256):
        crc = i << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
        tab.append(crc)
    return tab


_CRC16_TAB = _crc16_table()


def crc_block_q2(data: bytes) -> int:
    """CRC_Block(): init 0xFFFF, byte loop from crc.c."""
    crc = 0xFFFF
    for b in data:
        crc = ((crc << 8) ^ _CRC16_TAB[(crc >> 8) ^ b]) & 0xFFFF
    return crc


def _mapfixes_dir():
    # stuff/tools/python/cook/mcbsp.py -> project root ->
    # stuff/q2stuff/mapfixes/baseq2 (tracked Yamagi fixes)
    d = os.path.abspath(__file__)
    for _ in range(5):
        d = os.path.dirname(d)
    return os.path.join(d, 'stuff', 'q2stuff', 'mapfixes', 'baseq2')


def resolve_entity_fix(mapname: str, bsp_ent_bytes: bytes):
    """Fixed entity string for the bake, or None.

    Mirrors the engine lookup (collision.c CMod_TryExternalEnts):
    <map>@<crc>.ent where crc = CRC_Block(entlump[:-1]). A fix pinned
    to a different CRC aborts the bake instead of the engine's silent
    <map>.ent fallback: a stale fix on a new .bsp must never ship.
    Returns (bytes, source_tag).
    """
    if len(bsp_ent_bytes) >= MAX_MAP_ENTSTRING:
        raise ValueError("entity string too large")

    crc = crc_block_q2(bsp_ent_bytes[:-1]) if bsp_ent_bytes else 0
    fixdir = _mapfixes_dir()

    if os.path.isdir(fixdir):
        pinned = os.path.join(fixdir, "%s@%04x.ent" % (mapname, crc))

        if os.path.isfile(pinned):
            with open(pinned, 'rb') as f:
                fixed = f.read()

            if not fixed or len(fixed) >= MAX_MAP_ENTSTRING:
                raise ValueError("entity fix %s rejected by size" %
                                 os.path.basename(pinned))

            return fixed, "mapfix@%04x" % crc

        stale = sorted(e for e in os.listdir(fixdir)
                       if e.startswith(mapname + "@") and
                       e.endswith(".ent"))

        if stale:
            raise ValueError(
                "entity fix CRC mismatch for %s: baked CRC %04x, have %s" %
                (mapname, crc, ",".join(stale)))

    return None, "bsp"


# ── BSP lump access ───────────────────────────────────────────────────

class BspSource:
    """Parsed view over an IBSP38 file."""

    def __init__(self, path: str):
        with open(path, 'rb') as f:
            raw = f.read()
        self._init_from_bytes(raw)

    @classmethod
    def from_bytes(cls, raw: bytes) -> 'BspSource':
        self = cls.__new__(cls)
        self._init_from_bytes(raw)
        return self

    def _init_from_bytes(self, raw: bytes):
        self.raw = raw
        if len(self.raw) < 160:
            raise ValueError("file too small for IBSP header")
        ident, version = F_LUMP.unpack_from(self.raw, 0)
        if ident != 0x50534249 or version != 38:  # 'IBSP', 38
            raise ValueError(f"not IBSP38 (ident={ident:#010x} v={version})")
        self.lumps = [F_LUMP.unpack_from(self.raw, 8 + i * 8)
                      for i in range(19)]

    def lump_bytes(self, idx: int) -> bytes:
        ofs, sz = self.lumps[idx]
        return self.raw[ofs:ofs + sz]

    def count(self, idx: int, stride: int) -> int:
        ofs, sz = self.lumps[idx]
        if sz % stride:
            raise ValueError(f"lump {idx}: funny lump size ({sz} % {stride})")
        return sz // stride


# ── Collision bake (mirrors src/common/collision.c CMod_Load*) ───────

def bake_collision(bsp: BspSource, ctx: dict, ent_fix=None) -> None:
    n_planes = bsp.count(L_PLANES, 20)
    n_nodes = bsp.count(L_NODES, 28)
    n_leafs = bsp.count(L_LEAFS, 28)
    n_tex = bsp.count(L_TEXINFO, 76)

    # cmodels (CMod_LoadSubmodels): spread ±1, clamp headnode like engine
    out = bytearray()
    n_models = bsp.count(L_MODELS, 48)
    for i in range(n_models):
        m = F_DMODEL.unpack_from(bsp.raw, bsp.lumps[L_MODELS][0] + i * 48)
        mins = tuple(_f32(_f32(v) - 1.0) for v in m[0:3])
        maxs = tuple(_f32(_f32(v) + 1.0) for v in m[3:6])
        origin = tuple(_f32(v) for v in m[6:9])
        headnode = m[9]
        if headnode >= n_nodes:
            headnode = n_nodes - 1
        out += F_CMODEL.pack(*(mins + maxs + origin), headnode)
    ctx['sections'][SEC_CMODEL] = bytes(out)

    # mapsurfaces (CMod_LoadSurfaces): csurface_t.name truncates at 16
    out = bytearray()
    ti_base = bsp.lumps[L_TEXINFO][0]
    for i in range(n_tex):
        t = F_TEXINFO.unpack_from(bsp.raw, ti_base + i * 76)
        name = _rewrite_texname(t[10], ctx.get('movable') or set()).split(b'\0', 1)[0]
        out += F_CMAPSURFACE.pack(name[:15], t[8], t[9], name[:31])
    ctx['sections'][SEC_CMAPSURFACE] = bytes(out)

    # leafbrushes: raw u16 array
    lb = bsp.count(L_LEAFBRUSHES, 2)
    ctx['sections'][SEC_CLEAFBRUSH] = bsp.lump_bytes(L_LEAFBRUSHES)

    # brushsides (CMod_LoadBrushSides): surface index or -1 (nullsurface)
    out = bytearray()
    n_bsides = bsp.count(L_BRUSHSIDES, 4)
    for i in range(n_bsides):
        pl, ti = F_DBRUSHSIDE.unpack_from(
            bsp.raw, bsp.lumps[L_BRUSHSIDES][0] + i * 4)
        if pl >= n_planes:
            raise ValueError(f"brushside {i}: plane {pl} >= {n_planes}")
        if ti < -1 or ti >= n_tex:
            raise ValueError(f"brushside {i}: bad texinfo {ti}")
        out += F_CBRUSHSIDE.pack(pl, ti)
    ctx['sections'][SEC_CBRUSHSIDE] = bytes(out)

    # brushes (CMod_LoadBrushes); checkcount stays runtime
    out = bytearray()
    n_brushes = bsp.count(L_BRUSHES, 12)
    for i in range(n_brushes):
        first, nsides, contents = F_DBRUSH.unpack_from(
            bsp.raw, bsp.lumps[L_BRUSHES][0] + i * 12)
        if first + nsides > n_bsides:
            raise ValueError(f"brush {i}: sides [{first}..{first + nsides}) "
                             f"> {n_bsides}")
        out += F_CBRUSH.pack(contents, nsides, first)
    ctx['sections'][SEC_CBRUSH] = bytes(out)

    # cleafs (CMod_LoadLeafs)
    out = bytearray()
    leaf_base = bsp.lumps[L_LEAFS][0]
    for i in range(n_leafs):
        lf = F_DLEAF.unpack_from(bsp.raw, leaf_base + i * 28)
        contents, cluster, area = lf[0], lf[1], lf[2]
        first_fb, num_fb = lf[11], lf[12]
        if i == 0 and contents != CONTENTS_SOLID:
            raise ValueError("leaf 0 is not CONTENTS_SOLID")
        if first_fb + num_fb > lb:
            raise ValueError(f"leaf {i}: leafbrushes "
                             f"[{first_fb}..{first_fb + num_fb}) > {lb}")
        out += F_CLEAF.pack(contents, cluster, area, first_fb, num_fb)
    ctx['sections'][SEC_CLEAF] = bytes(out)

    # planes (CMod_LoadPlanes): precompute signbits; type truncates to byte
    out = bytearray()
    plane_base = bsp.lumps[L_PLANES][0]
    for i in range(n_planes):
        nx, ny, nz, dist, ptype = F_DPLANE.unpack_from(
            bsp.raw, plane_base + i * 20)
        bits = ((nx < 0.0) | ((ny < 0.0) << 1) | ((nz < 0.0) << 2))
        out += F_CPLANE.pack(*(nx, ny, nz), dist, ptype & 0xFF, bits)
    ctx['sections'][SEC_CPLANE] = bytes(out)

    # nodes (CMod_LoadNodes): children stored raw
    out = bytearray()
    node_base = bsp.lumps[L_NODES][0]
    for i in range(n_nodes):
        pn, c0, c1 = F_DNODE.unpack_from(bsp.raw, node_base + i * 28)[:3]
        if pn >= n_planes:
            raise ValueError(f"node {i}: plane {pn} >= {n_planes}")
        out += F_CNODE.pack(pn, c0, c1)
    ctx['sections'][SEC_CNODE] = bytes(out)

    # areas (CMod_LoadAreas): floodnum/floodvalid stay runtime
    n_areas = bsp.count(L_AREAS, 8)
    out = bytearray()
    for i in range(n_areas):
        na, fa = F_DAREA.unpack_from(bsp.raw, bsp.lumps[L_AREAS][0] + i * 8)
        out += F_CAREA.pack(na, fa)
    ctx['sections'][SEC_CAREA] = bytes(out)

    # areaportals (CMod_LoadAreaPortals): raw copy + validation
    n_aportals = bsp.count(L_AREAPORTALS, 8)
    out = bytearray()
    for i in range(n_aportals):
        pn, oa = F_DAREAPORTAL.unpack_from(
            bsp.raw, bsp.lumps[L_AREAPORTALS][0] + i * 8)
        if oa < 0 or oa >= n_areas:
            raise ValueError(f"areaportal {i}: otherarea {oa} >= {n_areas}")
        out += F_DAREAPORTAL.pack(pn, oa)
    ctx['sections'][SEC_CAREAPORTAL] = bytes(out)

    vis = bsp.lump_bytes(L_VISIBILITY)
    if len(vis) > MAX_MAP_VISIBILITY:
        raise ValueError("visibility lump too large")
    ctx['sections'][SEC_VIS] = vis

    ents = ent_fix if ent_fix is not None else bsp.lump_bytes(L_ENTITIES)
    if len(ents) >= MAX_MAP_ENTSTRING:
        raise ValueError("entity string too large")
    ctx['sections'][SEC_ENTSTRING] = ents


# ── Render bake (mirrors models.c / gl_model.c Mod_Load*) ────────────

_RGB565_R5 = [((v * 31 + 127) // 255) << 11 for v in range(256)]
_RGB565_G6 = [((v * 63 + 127) // 255) << 5 for v in range(256)]
_RGB565_B5 = [(v * 31 + 127) // 255 for v in range(256)]


def pack_light_rgb565(data: bytes) -> bytes:
    """RGB888 lightdata (sequential luxel triplets) -> packed RGB565 LE."""
    if len(data) % 3:
        raise ValueError(f"lighting lump not RGB888 triplets: {len(data)} B")
    r5, g6, b5 = _RGB565_R5, _RGB565_G6, _RGB565_B5
    out = bytearray((len(data) // 3) * 2)
    o = 0
    for i in range(0, len(data), 3):
        v = r5[data[i]] | g6[data[i + 1]] | b5[data[i + 2]]
        out[o] = v & 0xFF
        out[o + 1] = v >> 8
        o += 2
    return bytes(out)


def _lightofs_to_565(lightofs: int, light_len: int) -> int:
    if lightofs < 0:
        return lightofs
    if lightofs % 3 or lightofs > light_len:
        raise ValueError(
            f"face lightofs {lightofs} not aligned to {light_len}B lightdata")
    return (lightofs // 3) * 2


def bake_render(bsp: BspSource, ctx: dict) -> None:
    nv = bsp.count(L_VERTEXES, 12)
    ne = bsp.count(L_EDGES, 4)
    if ne > MAX_MAP_EDGES:
        print("    WARN: edges > MAX_MAP_EDGES")
    nse = bsp.count(L_SURFEDGES, 4)
    if nse > MAX_MAP_SURFEDGES:
        print("    WARN: surfedges > MAX_MAP_SURFEDGES")
    n_planes = bsp.count(L_PLANES, 20)
    n_tex = bsp.count(L_TEXINFO, 76)
    nf_faces = bsp.count(L_FACES, 20)
    n_leafs = bsp.count(L_LEAFS, 28)
    n_nodes = bsp.count(L_NODES, 28)
    n_mark = bsp.count(L_LEAFFACES, 2)

    verts = array.array('f')
    verts.frombytes(bsp.lump_bytes(L_VERTEXES))
    edges = array.array('H')
    edges.frombytes(bsp.lump_bytes(L_EDGES))
    surfedges = array.array('i')
    surfedges.frombytes(bsp.lump_bytes(L_SURFEDGES))

    light_raw = bsp.lump_bytes(L_LIGHTING)
    if len(light_raw) > MAX_MAP_LIGHTING:
        raise ValueError("lighting lump too large")
    light_565 = pack_light_rgb565(light_raw) if light_raw else b''

    # vertexes: bulk copy; rings are baked below as direct uint16 vertex
    # indexes (no edges/surfedges at runtime).
    ctx['sections'][SEC_RVERTEX] = bsp.lump_bytes(L_VERTEXES)
    new_ringverts = array.array('H')
    for i, e in enumerate(surfedges):
        if abs(e) >= ne:
            raise ValueError(f"surfedge {i}: edge ref {e} >= {ne}")
    if nv > 0xFFFF:
        raise ValueError(f"{nv} vertexes do not fit in uint16 ring indexes")

    # planes (renderer copy)
    out = bytearray()
    plane_base = bsp.lumps[L_PLANES][0]
    for i in range(n_planes):
        nx, ny, nz, dist, ptype = F_DPLANE.unpack_from(
            bsp.raw, plane_base + i * 20)
        bits = ((nx < 0.0) | ((ny < 0.0) << 1) | ((nz < 0.0) << 2))
        out += F_CPLANE.pack(*(nx, ny, nz), dist, ptype & 0xFF, bits)
    ctx['sections'][SEC_RPLANE] = bytes(out)

    # texinfo: logical mtexinfo_t + fixed-width name slots
    vecs_list, flags_list, next_list, names = [], [], [], []
    ti_base = bsp.lumps[L_TEXINFO][0]
    for i in range(n_tex):
        t = F_TEXINFO.unpack_from(bsp.raw, ti_base + i * 76)
        vecs_list.append(tuple(_f32(v) for v in t[0:8]))
        flags_list.append(t[8])
        nxt = _s32(t[11])
        next_list.append(nxt if nxt > 0 else -1)  # matches Mod_LoadTexinfo
        names.append(_rewrite_texname(t[10], ctx.get('movable') or set()))

    def numframes(i: int) -> int:
        nf, step = 1, next_list[i]
        while step != -1 and step != i:
            nf += 1
            if nf > n_tex:
                raise ValueError(f"texinfo {i}: animation chain cycle")
            step = next_list[step]
        return nf

    out = bytearray()
    for i in range(n_tex):
        out += F_RTEXINFO.pack(*vecs_list[i], flags_list[i],
                               numframes(i), next_list[i])
    ctx['sections'][SEC_RTEXINFO] = bytes(out)
    ctx['sections'][SEC_RTEXNAME] = b''.join(n.ljust(32, b'\0')
                                             for n in names)

    # faces: replicate Mod_LoadFaces incl. Mod_CalcSurfaceExtents with
    # float32 rounding at every arithmetic step.
    faces_raw = bsp.lump_bytes(L_FACES)
    face_base = bsp.lumps[L_FACES][0]
    out = bytearray()
    n_warp = 0
    poly_est = 0
    render_verts_raw = 0
    render_verts_clean = 0
    render_verts_tj_kept = 0
    poly_ram_saved = 0

    # Pass 1: local cleanup candidates, then global T-junction arbitration.
    # A collinear vertex on face A is kept if its position is structural on
    # another face B (B keeps it locally): A's long edge would otherwise meet
    # B's split edges and leave subpixel sky cracks when the camera moves.
    # If every face containing the position removes it, all sides collapse to
    # the same long edge and it is safe to drop.
    # Face -> submodel map (for the T-junction validator: faces of another
    # submodel, e.g. a door, must not count as structural neighbours).
    face_submodels = [-1] * nf_faces
    model_base = bsp.lumps[L_MODELS][0]
    for mi in range(bsp.count(L_MODELS, 48)):
        m = F_DMODEL.unpack_from(bsp.raw, model_base + mi * 48)
        for fi in range(m[10], m[10] + m[11]):
            if 0 <= fi < nf_faces:
                face_submodels[fi] = mi

    local_keeps = []
    removed_candidates = []
    keep_owner = {}
    keep_shared = set()
    raw_rings = []
    raw_ring_vis = []
    raw_entries = []
    face_tiflags = []
    for i in range(nf_faces):
        planenum, side, firstedge, numedges, ti, s0, s1, s2, s3, lightofs = \
            F_DFACE.unpack_from(bsp.raw, face_base + i * 20)
        if planenum >= n_planes:
            raise ValueError(f"face {i}: plane {planenum} >= {n_planes}")
        if ti < 0 or ti >= n_tex:
            raise ValueError(f"face {i}: bad texinfo {ti}")
        if firstedge + numedges > nse:
            raise ValueError(f"face {i}: edges [{firstedge}.."
                             f"{firstedge + numedges}) > {nse}")

        entries = [surfedges[firstedge + k] for k in range(numedges)]
        ring = []
        ring_vi = []
        for se in entries:
            ei = se if se >= 0 else -se
            vi = edges[ei * 2] if se >= 0 else edges[ei * 2 + 1]
            ring.append((verts[vi * 3], verts[vi * 3 + 1],
                         verts[vi * 3 + 2]))
            ring_vi.append(vi)

        raw_rings.append(ring)
        raw_ring_vis.append(ring_vi)
        raw_entries.append(entries)
        face_tiflags.append(flags_list[ti])

        keep = _clean_ring_indices(ring)
        local_keeps.append(keep)
        keep_set = set(keep)
        for k in keep:
            p = ring[k]
            owner = keep_owner.get(p)
            if owner is None:
                keep_owner[p] = i
            elif owner != i:
                keep_shared.add(p)
        removed_candidates.append(
            [(k, ring[k]) for k in range(numedges) if k not in keep_set])

    final_keeps = []
    for i in range(nf_faces):
        keep = local_keeps[i]
        protected = []
        for k, p in removed_candidates[i]:
            owner = keep_owner.get(p)
            if owner is not None and (owner != i or p in keep_shared):
                protected.append(k)
        if protected:
            keep = sorted(keep + protected)
            render_verts_tj_kept += len(protected)
        final_keeps.append(keep)

    final_rings = [[raw_rings[i][k] for k in final_keeps[i]]
                   for i in range(nf_faces)]
    tj_raw, tj_raw_ex = _validate_tjunctions(
        raw_rings, face_tiflags, face_submodels)
    tj_final, tj_final_ex = _validate_tjunctions(
        final_rings, face_tiflags, face_submodels)

    for i in range(nf_faces):
        planenum, side, firstedge, numedges, ti, s0, s1, s2, s3, lightofs = \
            F_DFACE.unpack_from(bsp.raw, face_base + i * 20)
        if planenum >= n_planes:
            raise ValueError(f"face {i}: plane {planenum} >= {n_planes}")
        if ti < 0 or ti >= n_tex:
            raise ValueError(f"face {i}: bad texinfo {ti}")
        if firstedge + numedges > nse:
            raise ValueError(f"face {i}: edges [{firstedge}.."
                             f"{firstedge + numedges}) > {nse}")

        flags = 0
        if side:
            flags |= SURF_PLANEBACK
        warped = bool(flags_list[ti] & TI_SURF_WARP)
        if warped:
            flags |= SURF_DRAWTURB

        entries = raw_entries[i]
        ring = raw_rings[i]

        if warped:
            # Mod_LoadFaces forces these on warp surfaces
            tmins = (-8192, -8192)
            extents = (16384, 16384)
            n_warp += 1
        else:
            # Texture extents must stay computed from the original ring: the
            # baked lightdata grid is tied to them even if cln drops a
            # zero-area spike vertex from the render ring.
            mins = [999999.0, 999999.0]
            maxs = [-99999.0, -99999.0]
            tv0 = vecs_list[ti][0:4]
            tv1 = vecs_list[ti][4:8]
            for px, py, pz in ring:
                for j, tv in enumerate((tv0, tv1)):
                    val = _f32(_f32(_f32(_f32(px * tv[0]) +
                                         _f32(py * tv[1])) +
                                    _f32(pz * tv[2])) + tv[3])
                    # NOTE: two independent ifs, exactly like the C code
                    if val < mins[j]:
                        mins[j] = val
                    if val > maxs[j]:
                        maxs[j] = val
            bmin0, bmin1 = int(floor(mins[0] / 16.0)), int(floor(mins[1] / 16.0))
            bmax0, bmax1 = int(ceil(maxs[0] / 16.0)), int(ceil(maxs[1] / 16.0))
            tmins = (bmin0 * 16, bmin1 * 16)
            extents = ((bmax0 - bmin0) * 16, (bmax1 - bmin1) * 16)

        keep = final_keeps[i]
        clean_firstedge = len(new_ringverts)
        clean_numedges = len(keep)
        for k in keep:
            vi = raw_ring_vis[i][k]
            if vi < 0 or vi >= nv:
                raise ValueError(f"face {i}: bad vertex index {vi}")
            new_ringverts.append(vi)
        render_verts_raw += numedges
        render_verts_clean += clean_numedges
        if not warped:
            raw_poly = (136 + max(0, numedges - 4) * 28 + 31) & ~31
            new_poly = (136 + max(0, clean_numedges - 4) * 28 + 31) & ~31
            poly_ram_saved += raw_poly - new_poly

        out += F_RFACE.pack(clean_firstedge, clean_numedges, flags,
                            planenum, ti,
                            tmins[0], tmins[1], extents[0], extents[1],
                            s0, s1, s2, s3,
                            _lightofs_to_565(lightofs, len(light_raw)))

        # glpoly estimate (calcTexinfoAndFacesSize logic, DC-sized)
        poly_est += (128 + max(0, clean_numedges - 4) * 28 + 31) & ~31
    poly_est += n_warp * (48 * 1024) + 256 * 1024  # reservation slack
    ctx['stats']['polys_est'] = poly_est
    ctx['stats']['render_verts_raw'] = render_verts_raw
    ctx['stats']['render_verts_clean'] = render_verts_clean
    ctx['stats']['render_verts_removed'] = render_verts_raw - render_verts_clean
    ctx['stats']['render_verts_tj_kept'] = render_verts_tj_kept
    ctx['stats']['tj_edges_raw'] = tj_raw
    ctx['stats']['tj_edges_final'] = tj_final
    if tj_raw_ex:
        ctx['stats']['tj_examples_raw'] = tj_raw_ex
    if tj_final_ex:
        ctx['stats']['tj_examples_final'] = tj_final_ex
    ctx['stats']['poly_ram_saved'] = poly_ram_saved
    ctx['counts']['surfedges'] = len(new_ringverts)
    ctx['sections'][SEC_RFACE] = bytes(out)
    ctx['sections'][SEC_RSURFEDGE] = new_ringverts.tobytes()

    # marksurfaces
    marks = array.array('H')
    marks.frombytes(bsp.lump_bytes(L_LEAFFACES))
    for j in marks:
        if j >= nf_faces:
            raise ValueError(f"marksurface {j} >= faces {nf_faces}")
    ctx['sections'][SEC_RMARKSURF] = \
        array.array('I', marks).tobytes()

    # visibility (sec 21): NOT emitted since baker v3. The renderer
    # shares the collision copy (sec 11) via CM_GetVisibility(), so a
    # second copy in the container was ~150-300 KB of dead weight per
    # map. The loader accepts both layouts (old files still carry it).

    # leafs (mleaf_t logical)
    out = bytearray()
    leaf_base = bsp.lumps[L_LEAFS][0]
    for i in range(n_leafs):
        lf = F_DLEAF.unpack_from(bsp.raw, leaf_base + i * 28)
        minmaxs = tuple(float(v) for v in lf[3:9])
        first_ff, num_ff = lf[9] & 0xFFFF, lf[10] & 0xFFFF
        if first_ff + num_ff > n_mark:
            raise ValueError(f"leaf {i}: marksurfaces "
                             f"[{first_ff}..{first_ff + num_ff}) > {n_mark}")
        out += F_RLEAF.pack(*minmaxs, lf[0], lf[1], lf[2], first_ff, num_ff)
    ctx['sections'][SEC_RLEAF] = bytes(out)

    # nodes (mnode_t logical); children keep engine encoding:
    # >= 0 node index, < 0 leaf as -(1 + leaf)
    out = bytearray()
    node_base = bsp.lumps[L_NODES][0]
    for i in range(n_nodes):
        dn = F_DNODE.unpack_from(bsp.raw, node_base + i * 28)
        pn, c0, c1 = dn[0], dn[1], dn[2]
        minmaxs = tuple(float(v) for v in dn[3:9])
        if pn >= n_planes:
            raise ValueError(f"node {i}: plane {pn} >= {n_planes}")
        for cv in (c0, c1):
            if cv >= 0 and cv >= n_nodes:
                raise ValueError(f"node {i}: child node {cv} >= {n_nodes}")
            if cv < 0 and (-1 - cv) >= n_leafs:
                raise ValueError(f"node {i}: child leaf {-1 - cv} "
                                 f">= {n_leafs}")
        out += F_RNODE.pack(*minmaxs, CONTENTS_NODE, pn, c0, c1,
                            dn[9], dn[10])
    ctx['sections'][SEC_RNODE] = bytes(out)

    # submodels (model_t logical fields only)
    out = bytearray()
    n_models = bsp.count(L_MODELS, 48)
    model_base = bsp.lumps[L_MODELS][0]
    for i in range(n_models):
        m = F_DMODEL.unpack_from(bsp.raw, model_base + i * 48)
        mins = tuple(_f32(_f32(v) - 1.0) for v in m[0:3])
        maxs = tuple(_f32(_f32(v) + 1.0) for v in m[3:6])
        corner = tuple(max(abs(a), abs(b)) for a, b in zip(mins, maxs))
        radius = _f32_len(corner[0], corner[1], corner[2])
        firstnode = m[9]
        if firstnode >= n_nodes:
            raise ValueError(f"submodel {i}: firstnode {firstnode} "
                             f">= nodes {n_nodes}")
        origin = tuple(_f32(v) for v in m[6:9])
        out += F_RSUBMODEL.pack(*(mins + maxs + origin), radius, firstnode,
                                m[10], m[11])
    ctx['sections'][SEC_RSUBMODEL] = bytes(out)

    # lighting: embedded (no .light sidecar) and packed RGB565 (2 B/luxel).
    # Faces above already carry lightofs scaled from RGB888 byte offsets.
    if light_565:
        ctx['sections'][SEC_LIGHTDATA] = light_565
        ctx['counts']['lighting'] = len(light_565)


# ── Container assembly ────────────────────────────────────────────────

FLAG_HAS_COLLISION = 1 << 0
FLAG_HAS_RENDER = 1 << 1
FLAG_HAS_LIGHTDATA = 1 << 2
FLAG_LIGHT565 = 1 << 3


# ── On-disc section order (read order, not ID order) ─────────────────
#
# The engine streams each pass once (collision, then render); the old
# sorted-by-ID layout made both passes seek back and forth (~47 seeks
# for 2.2 MB on base1, ~550 KB/s effective). Explicit directory offsets
# keep old files loading; new bakes sweep. Render reads LIGHTDATA(25)
# 4th (bulk, 1 op anywhere) so it sits 4th for a single sweep.
READ_ORDER = [
    # collision pass (CM_TryLoadMCBSP call order)
    SEC_CMAPSURFACE, SEC_CLEAF, SEC_CLEAFBRUSH, SEC_CPLANE,
    SEC_CBRUSH, SEC_CBRUSHSIDE, SEC_CNODE, SEC_CMODEL,
    SEC_CAREA, SEC_CAREAPORTAL, SEC_VIS, SEC_ENTSTRING,
    # render pass (Mod_LoadBrushModelMCBSP call order; 14/21 obsolete)
    SEC_RVERTEX, SEC_RSURFEDGE, SEC_LIGHTDATA,
    SEC_RPLANE, SEC_RTEXINFO, SEC_RTEXNAME, SEC_RFACE,
    SEC_RMARKSURF, SEC_RLEAF, SEC_RNODE, SEC_RSUBMODEL,
]


def assemble(ctx: dict) -> bytes:
    sections = ctx['sections']
    ids = [s for s in READ_ORDER if s in sections]
    ids += sorted(s for s in sections if s not in READ_ORDER)
    flags = 0
    if SEC_CMODEL in sections:
        flags |= FLAG_HAS_COLLISION
    if SEC_RVERTEX in sections:
        flags |= FLAG_HAS_RENDER
    if SEC_LIGHTDATA in sections:
        flags |= FLAG_HAS_LIGHTDATA | FLAG_LIGHT565

    offset = HEADER_SIZE + len(ids) * DIR_ENTRY_SIZE
    body = bytearray()
    entries = []
    for sid in ids:
        data = sections[sid]
        entries.append(F_DIR_ENTRY.pack(sid, offset, len(data)))
        body += data
        pad = (-len(data)) % ALIGN
        body += b'\0' * pad
        offset += len(data) + pad

    header = F_HEADER.pack(MAGIC, VERSION, flags, ctx['bsp_size'],
                           ctx['bsp_crc32'], len(ids),
                           ctx['bsp_checksum'], ctx.get('input_sig', 0))
    return header + b''.join(entries) + bytes(body)


def parse_mcbsp(data: bytes) -> dict:
    """Re-parse a .mcbsp container (structural validation helper)."""
    if len(data) < HEADER_SIZE:
        raise ValueError("truncated header")
    magic, ver, flags, bsp_size, crc, nsec, checksum, input_sig = \
        F_HEADER.unpack_from(data, 0)
    if magic != MAGIC:
        raise ValueError("bad magic")
    if ver != VERSION:
        raise ValueError(f"unsupported version {ver}")
    sections = {}
    off = HEADER_SIZE
    end = off + nsec * DIR_ENTRY_SIZE
    for _ in range(nsec):
        sid, soff, ssize = F_DIR_ENTRY.unpack_from(data, off)
        off += DIR_ENTRY_SIZE
        # Contiguity in directory order (not ID order: since the
        # read-order layout, sections tile the file as listed).
        if soff != end:
            raise ValueError(f"section {sid}: non-contiguous offset "
                             f"(want {end}, got {soff})")
        if sid in SECTION_STRIDE and ssize % SECTION_STRIDE[sid]:
            raise ValueError(f"section {sid}: size not multiple of stride")
        sections[sid] = (soff, ssize)
        end = soff + ssize + ((-ssize) % ALIGN)
    return {'version': ver, 'flags': flags, 'bsp_size': bsp_size,
            'crc': crc, 'checksum': checksum, 'input_sig': input_sig,
            'sections': sections}


# ── Per-map driver ────────────────────────────────────────────────────

def bake_map(src_path: str, dst_path: str, movable: set = None,
             fuse: bool = True, apply: str = None,
             input_sig: int = 0) -> dict:
    """Bake one map. Returns stats dict; raises on validation failure.

    With fuse=True (default) the IBSP38 blob goes through the surface-fusion
    stage (cook.fuse) first: coplanar same-texture faces within one node
    that survive every gate (fan validity, s_blocklights cap, exact light
    blocks) are fused in memory. The header checksum still identifies the
    ORIGINAL source file; bsp_size/crc32 describe the baked (fused) bytes.

    apply: optional path to a review JSON (editor marks). "off" groups
    veto their faces from all fusion; other groups are force-attempted
    after the automatic passes. Checksum mismatch aborts the map.
    A .fusemap.json sidecar (fused idx -> source idxs) is written next
    to every baked .mcbsp; --apply loads the current one to translate
    lab marks (fused space) back to source faces.
    """
    t0 = time.time()
    with open(src_path, 'rb') as f:
        orig = f.read()
    marks = None
    fused_map = None
    if apply:
        import json as _json
        with open(apply) as f:
            marks = _json.load(f)
        if marks.get('space', 'fused') != 'raw':
            fm_path = os.path.join(
                os.path.dirname(src_path),
                os.path.splitext(os.path.basename(src_path))[0] +
                '.fusemap.json')
            if not os.path.exists(fm_path):
                raise ValueError(
                    f"review needs current {fm_path}: bake once without "
                    f"marks first")
            with open(fm_path) as f:
                fused_map = _json.load(f)
    if fuse:
        from cook.fuse import fuse_bsp, FUSE_REV
        raw, fuse_stats = fuse_bsp(orig, os.path.basename(src_path),
                                   marks, fused_map)
        sidecar = {'version': 1,
                   'map': os.path.splitext(os.path.basename(src_path))[0],
                   'bsp_crc32': zlib.crc32(orig) & 0xFFFFFFFF,
                   'fuse_rev': FUSE_REV,
                   'faces': fuse_stats['mapping']}
        import json as _json
        with open(os.path.splitext(dst_path)[0] + '.fusemap.json',
                  'w') as f:
            _json.dump(sidecar, f)
    else:
        if apply:
            raise ValueError("--apply needs the fusion stage (drop --no-fuse)")
        raw = orig
        fuse_stats = {'applied': 0, 'vetoed': 0, 'absorbed': 0}
    bsp = BspSource.from_bytes(raw)

    def _surf_ram(b):
        """(msurface bytes, glpoly bytes) for a parsed BSP (load-time
        resident geometry, warp excluded: subdivided at load, unchanged
        by fusion). Mirrors LM_BuildPolygonFromSurface allocs."""
        nf = b.count(L_FACES, 20)
        nt = b.count(L_TEXINFO, 76)
        msurf = nf * 184
        poly = 0
        if nt and nf:
            import struct as _s
            _ti = _s.Struct('<8fii32si')
            _fb = b.lumps[L_FACES][0]
            _tb = b.lumps[L_TEXINFO][0]
            _fl = [_ti.unpack_from(b.raw, _tb + i * 76)[8] for i in range(nt)]
            _ff = _s.Struct('<Hhihh4Bi')
            for i in range(nf):
                r = _ff.unpack_from(b.raw, _fb + i * 20)
                if _fl[r[4]] & 0x8:
                    continue
                poly += (136 + (r[3] - 4) * 28 + 31) & ~31
        return msurf, poly

    orig_bsp = BspSource.from_bytes(orig)
    orig_msurf, orig_poly = _surf_ram(orig_bsp)
    bak_msurf, bak_poly = _surf_ram(bsp)
    light_src = len(orig_bsp.lump_bytes(L_LIGHTING))

    counts = {
        'models': bsp.count(L_MODELS, 48),
        'planes': bsp.count(L_PLANES, 20),
        'vertexes': bsp.count(L_VERTEXES, 12),
        'nodes': bsp.count(L_NODES, 28),
        'leafs': bsp.count(L_LEAFS, 28),
        'texinfo': bsp.count(L_TEXINFO, 76),
        'faces': bsp.count(L_FACES, 20),
        'leaffaces': bsp.count(L_LEAFFACES, 2),
        'leafbrushes': bsp.count(L_LEAFBRUSHES, 2),
        'edges': bsp.count(L_EDGES, 4),
        'surfedges': bsp.count(L_SURFEDGES, 4),
        'brushes': bsp.count(L_BRUSHES, 12),
        'brushsides': bsp.count(L_BRUSHSIDES, 4),
        'areas': bsp.count(L_AREAS, 8),
        'areaportals': bsp.count(L_AREAPORTALS, 8),
        'vis': bsp.lumps[L_VISIBILITY][1],
        'ent': bsp.lumps[L_ENTITIES][1],
        'lighting': bsp.lumps[L_LIGHTING][1],
    }

    hash_raw, checksum_src = orig, 'bsp'

    ctx = {
        'sections': {},
        'stats': {},
        'bsp_size': len(raw),
        'bsp_crc32': zlib.crc32(raw) & 0xFFFFFFFF,
        'bsp_checksum': com_block_checksum(hash_raw),
        'input_sig': input_sig,
        'counts': counts,
        'movable': movable or set(),
    }

    # Entity fixes bake offline: the runtime .ent override becomes the
    # SEC_ENTSTRING itself (CRC-pinned to the source .bsp; stale pins
    # abort here instead of the engine's silent <map>.ent fallback).
    mapname = os.path.splitext(os.path.basename(src_path))[0]
    ent_fix, ent_src = resolve_entity_fix(
        mapname, BspSource.from_bytes(orig).lump_bytes(L_ENTITIES))
    ctx['stats']['ent_source'] = ent_src
    bake_collision(bsp, ctx, ent_fix)
    bake_render(bsp, ctx)
    bak_poly = max(0, bak_poly - ctx['stats'].get('poly_ram_saved', 0))

    blob = assemble(ctx)
    parsed = parse_mcbsp(blob)  # structural re-parse
    if parsed['crc'] != ctx['bsp_crc32']:
        raise ValueError("re-parse CRC mismatch")

    with open(dst_path, 'wb') as f:
        f.write(blob)

    col_sec = sum(len(ctx['sections'].get(s, b''))
                  for s in range(SEC_CMODEL, SEC_ENTSTRING + 1))
    ren_sec = sum(len(ctx['sections'].get(s, b''))
                  for s in range(SEC_RVERTEX, SEC_LIGHTDATA + 1))

    faces_src = orig_bsp.count(L_FACES, 20)

    return {
        'ok': True,
        'src_name': os.path.basename(src_path),
        'dst_name': os.path.basename(dst_path),
        'checksum_src': checksum_src,
        'bsp_size': len(orig),
        'mcbsp_size': len(blob),
        'col_sec': col_sec,
        'ren_sec': ren_sec,
        'polys_est': ctx['stats'].get('polys_est', 0),
        'secs': round(time.time() - t0, 1),
        'counts': counts,
        'fused': fuse,
        'faces_src': faces_src,
        'faces_baked': counts['faces'],
        'light_src': light_src,
        'light_baked': counts['lighting'],
        'ram_msurf_src': orig_msurf,
        'ram_msurf_bak': bak_msurf,
        'ram_poly_src': orig_poly,
        'ram_poly_bak': bak_poly,
        'applied': fuse_stats.get('applied', 0),
        'vetoed': fuse_stats.get('vetoed', 0),
        'ent_source': ctx['stats'].get('ent_source', 'bsp'),
        'render_verts_raw': ctx['stats'].get('render_verts_raw', 0),
        'render_verts_clean': ctx['stats'].get('render_verts_clean', 0),
        'render_verts_removed': ctx['stats'].get('render_verts_removed', 0),
        'render_verts_tj_kept': ctx['stats'].get('render_verts_tj_kept', 0),
        'tj_edges_raw': ctx['stats'].get('tj_edges_raw', 0),
        'tj_edges_final': ctx['stats'].get('tj_edges_final', 0),
    }


# ── RAM projection (estimates; listen-server single player) ──────────

def projections(r: dict) -> dict:
    c = r['counts']
    col_parsed = (
        max(1, c['models']) * 40 +
        c['texinfo'] * 56 +
        (c['leafbrushes'] + 1) * 2 +
        (c['brushsides'] + 6) * 8 +
        (c['brushes'] + 1) * 16 +
        (c['leafs'] + 1) * 16 +
        (c['planes'] + 12) * 20 +
        (c['nodes'] + 6) * 12 +
        max(1, c['areas']) * 16 +
        max(1, c['areaportals']) * 8 +
        c['vis'] + c['ent'] + 1 + 256
    )
    ren_fixed = (
        c['vertexes'] * 12 +
        c['surfedges'] * 2 +
        c['lighting'] +
        c['planes'] * 20 +
        c['texinfo'] * 56 +
        c['faces'] * 140 +
        c['leaffaces'] * 4 +
        c['vis'] +
        c['nodes'] * 64 +
        c['leafs'] * 64
    )
    polys = r.get('polys_est', 0)
    # Steady-state hunk footprint per loading mode (listen server):
    #  now:  collision loads .bsp (kept) + parsed col structs;
    #        renderer loads .bsp again (raw_buffer kept) + fixed structs + polys
    #  col:  collision uses .mcbsp sections (copied into hunk, file freed);
    #        renderer unchanged (.bsp raw_buffer still resident)
    #  full: renderer also uses .mcbsp sections; .bsp no longer loaded at all
    peak_now = r['bsp_size'] * 2 + col_parsed + ren_fixed + polys
    peak_f2 = r['bsp_size'] + r['col_sec'] + ren_fixed + polys
    peak_f3 = r['col_sec'] + r['ren_sec'] + ren_fixed + polys
    return {
        'col_parsed': col_parsed, 'ren_fixed': ren_fixed, 'polys': polys,
        'peak_now': peak_now, 'peak_f2': peak_f2, 'peak_f3': peak_f3,
    }


# ── Multiprocessing worker ────────────────────────────────────────────

def _bake_worker(task):
    src, dst, movable, fuse, apply, input_sig = task
    try:
        r = bake_map(src, dst, movable, fuse, apply, input_sig)
        r.update(projections(r))
        return r
    except Exception as e:  # noqa: BLE001 - worker boundary
        return {'ok': False, 'src_name': os.path.basename(src),
                'error': f"{type(e).__name__}: {e}"}


def _remove_mcbsp(maps_dir: str):
    count = total = 0
    for root, _, files in os.walk(maps_dir):
        for f in files:
            if f.lower().endswith('.mcbsp'):
                path = os.path.join(root, f)
                total += os.path.getsize(path)
                os.remove(path)
                count += 1
    print(f"[MCBSP] Removed {count} files "
          f"({total / 1048576:.1f} MB) from staging.")


# ── CLI entry points ─────────────────────────────────────────────────

def cmd_cook_mcbsp(flags: dict):
    remove = flags.get('remove', False)
    force = flags.get('force', False)
    jobs = flags.get('jobs')
    name_filter = flags.get('name')
    fuse = flags.get('fuse', True)
    apply = flags.get('apply')
    out_override = flags.get('out')

    if apply and not os.path.isfile(apply):
        print(f"Error: review JSON not found: {apply}")
        sys.exit(1)

    maps_dir = flags.get('dir') or str(get_resolver().staging_maps())
    if not os.path.isdir(maps_dir):
        print(f"Error: staging maps dir not found: {maps_dir}")
        sys.exit(1)

    if remove:
        _remove_mcbsp(maps_dir)
        return

    movable = _load_movable()
    if movable:
        print(f"[MCBSP] Rewriting {len(movable)} dedup textures to textures/{DEDUP_TEXDIR}/")

    sig_state = bake_input_state(movable, fuse, apply)

    sources = []
    if out_override:
        matches = [e for e in sorted(os.listdir(maps_dir))
                   if e.lower().endswith('.bsp') and
                   (not name_filter or name_filter.lower() in e.lower())]
        if len(matches) != 1:
            print(f"Error: --out needs exactly one matching map, "
                  f"got {len(matches)} (use --name)")
            sys.exit(1)
        print(f"[MCBSP] Trial output -> {out_override} (staging untouched)")

    for entry in sorted(os.listdir(maps_dir)):
        if not entry.lower().endswith('.bsp'):
            continue
        if name_filter and name_filter.lower() not in entry.lower():
            continue
        src = os.path.join(maps_dir, entry)
        mapname = os.path.splitext(entry)[0]
        dst = (out_override if out_override else
               os.path.join(maps_dir, mapname + '.mcbsp'))
        input_sig = map_input_sig(sig_state, mapname, src, apply)
        if (not out_override and not force and os.path.exists(dst)
                and os.path.getmtime(dst) >= os.path.getmtime(src)
                and _stored_input_sig(dst) == input_sig):
            print(report.conv_skip(entry, 'BSP', 'mcbsp up to date'))
            continue
        sources.append((src, dst, movable, fuse, apply, input_sig))

    if not sources:
        print("[MCBSP] Nothing to do.")
        return

    workers = jobs or multiprocessing.cpu_count()
    workers = max(1, min(workers, len(sources)))
    print(f"[MCBSP] Baking {len(sources)} map(s) with {workers} worker(s)"
          f"{'' if fuse else ' (fusion OFF)'}"
          f"{f' (review {apply})' if apply else ''}...")

    if workers == 1:
        results = [_bake_worker(t) for t in sources]
    else:
        with multiprocessing.Pool(processes=workers) as pool:
            results = pool.map(_bake_worker, sources)

    ok = fail = 0
    tot_bsp = tot_mcbsp = tot_peak_now = tot_peak_f3 = 0
    tot_faces_src = tot_faces_bak = 0
    tot_light_src = tot_light_bak = 0
    tot_ram_save = 0
    for r in results:
        if r['ok']:
            ok += 1
            tot_bsp += r['bsp_size']
            tot_mcbsp += r['mcbsp_size']
            tot_peak_now += r['peak_now']
            tot_peak_f3 += r['peak_f3']
            print(report.conv_line(r['src_name'], 'BSP', r['bsp_size'],
                                   'MCBSP', r['mcbsp_size']))
            if r.get('ent_source', 'bsp') != 'bsp':
                print(f"    entities: baked fix {r['ent_source']}")
            raw_v = r.get('render_verts_raw', 0)
            rem_v = r.get('render_verts_removed', 0)
            if raw_v and rem_v:
                pct = rem_v * 100.0 / raw_v
                print(f"    clean {raw_v}->{raw_v - rem_v} render verts "
                      f"(-{rem_v}, -{pct:.1f}%)")
            tj_v = r.get('render_verts_tj_kept', 0)
            if tj_v:
                print(f"    topology: kept {tj_v} T-junction verts")
            tj_raw = r.get('tj_edges_raw', 0)
            tj_fin = r.get('tj_edges_final', 0)
            if tj_raw or tj_fin:
                print(f"    T-junction edges: raw={tj_raw} final={tj_fin}")
            if r.get('fused'):
                ram_save = (r['ram_msurf_src'] - r['ram_msurf_bak'] +
                            r['ram_poly_src'] - r['ram_poly_bak'] +
                            r['light_src'] - r['light_baked'])
                tot_faces_src += r['faces_src']
                tot_faces_bak += r['faces_baked']
                tot_light_src += r['light_src']
                tot_light_bak += r['light_baked']
                tot_ram_save += ram_save
                applied = f" | applied {r['applied']}" if r.get('applied') else ""
                vetoed = f" | vetoed {r['vetoed']}" if r.get('vetoed') else ""
                print(f"    fused {r['faces_src']}->{r['faces_baked']} faces | "
                      f"light {r['light_src'] // 1024}->"
                      f"{r['light_baked'] // 1024}KB | "
                      f"RAMest ~{ram_save // 1024}KB{applied}{vetoed}")
            saved_f2 = r['peak_now'] - r['peak_f2']
            saved_f3 = r['peak_now'] - r['peak_f3']
            print(f"    col {report.human_size(r['col_sec'])} | "
                  f"ren {report.human_size(r['ren_sec'])} | "
                  f"polys~{report.human_size(r['polys'])} | "
                  f"{r['secs']}s")
            print(f"    peak RAM est: now {report.human_size(r['peak_now'])}"
                  f" → col-mcbsp {report.human_size(r['peak_f2'])} "
                  f"(-{report.human_size(saved_f2)})"
                  f" → full-mcbsp {report.human_size(r['peak_f3'])} "
                  f"(-{report.human_size(saved_f3)})")
        else:
            fail += 1
            print(report.conv_error(r['src_name'], 'BSP', r['error']))

    print(f"    {report.conv_summary('BSP', 'MCBSP', tot_bsp, tot_mcbsp, ok)}")
    if tot_faces_src:
        print(f"    Fused total: {tot_faces_src}->{tot_faces_bak} faces | "
              f"light {tot_light_src // 1024}->{tot_light_bak // 1024}KB | "
              f"RAMest ~{tot_ram_save // 1024}KB "
              f"(per-map resident, not cumulative)")
    if tot_peak_now:
        pct = (tot_peak_now - tot_peak_f3) * 100 // max(1, tot_peak_now)
        print(f"    Peak RAM est: {report.human_size(tot_peak_now)} → "
              f"{report.human_size(tot_peak_f3)} "
              f"(-{report.human_size(tot_peak_now - tot_peak_f3)}, -{pct}%)")
    if fail:
        sys.exit(1)


def main():
    ap = argparse.ArgumentParser(
        description='Bake IBSP38 maps into MCB1 .mcbsp containers')
    ap.add_argument('--dir', default=None, help='Directory with .bsp files')
    ap.add_argument('--jobs', '-j', type=int, default=None)
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--remove', action='store_true')
    ap.add_argument('--name', default=None, help='Filter by name substring')
    ap.add_argument('--no-fuse', action='store_true',
                    help='Skip surface fusion (bake raw faces)')
    ap.add_argument('--apply', default=None, metavar='JSON',
                    help='Review JSON: veto faces / force groups')
    ap.add_argument('--out', default=None, metavar='PATH',
                    help='Trial output path (single map, staging untouched)')
    args = ap.parse_args()

    cmd_cook_mcbsp({'dir': args.dir, 'jobs': args.jobs, 'force': args.force,
                    'remove': args.remove, 'name': args.name,
                    'fuse': not args.no_fuse, 'apply': args.apply,
                    'out': args.out})


if __name__ == '__main__':
    main()
