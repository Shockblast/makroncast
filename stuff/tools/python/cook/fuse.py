#!/usr/bin/env python3
"""Fuse coplanar same-texture faces of a map -> <name>v2 (experimental).

Offline prototype: union-find islands within same (planenum, side, texinfo,
styles, submodel, node); single-boundary-loop islands are fused into one
dface with repacked RGB lightdata. Multi-loop (holes) / ambiguous walks /
oversized / inexact islands are left untouched.

Caveats encoded here (see fuse investigation Oct-2026):
- node ranges must stay contiguous (R_RecursiveWorldNode) -> same node only.
- submodel ranges must stay contiguous (Mod_LoadSubmodels) -> same submodel.
- merged luxel box must fit s_blocklights (<=867 luxels, engine hard limit).
- luxels are RGB triplets (3 B), styles packed style-major.
- warp faces carry decoy lightofs (engine never builds their lightmap).
- lump blocks are shared between faces -> dedupe repack by distinct lofs.
- only islands whose members match layout-delta sizes exactly are fused.

Usage: python3 -m cook.fuse [name]   (reads/writes staging maps dir)
"""

import array
import os
import random
import struct
import sys
from collections import deque
from math import floor, ceil

from cook.mcbsp import (BspSource, L_FACES, L_EDGES, L_SURFEDGES, L_VERTEXES,
                        L_TEXINFO, L_LIGHTING, L_LEAFFACES, L_MODELS, L_NODES,
                        F_DFACE, F_DMODEL, _f32)

S_TEXINFO = struct.Struct('<8fii32si')
S_DNODE = struct.Struct('<i2i3h3hHH')

# Bump when the fusion algorithm changes: baked .fusemap.json files and
# review marks tied to older revisions are rejected, not mistranslated.
# rev 2: gap-fill dilation of uncovered bounding-rect luxels (was black).
FUSE_REV = 2


def _default_mapsdir():
    # stuff/tools/python/cook/fuse.py -> project root -> gamedata/assets/maps
    d = os.path.abspath(__file__)
    for _ in range(5):
        d = os.path.dirname(d)
    return os.path.join(d, 'gamedata', 'assets', 'maps')


class UF:
    def __init__(self, n):
        self.p = list(range(n))

    def f(self, a):
        while self.p[a] != a:
            self.p[a] = self.p[self.p[a]]
            a = self.p[a]
        return a

    def u(self, a, b):
        ra, rb = self.f(a), self.f(b)
        if ra != rb:
            self.p[ra] = rb


def texel_minmax(verts, tv0, tv1, vlist):
    mins = [999999.0, 999999.0]
    maxs = [-99999.0, -99999.0]
    for v in vlist:
        px, py, pz = verts[v * 3], verts[v * 3 + 1], verts[v * 3 + 2]
        for j, tv in enumerate((tv0, tv1)):
            val = _f32(_f32(_f32(_f32(px * tv[0]) + _f32(py * tv[1])) +
                       _f32(pz * tv[2])) + tv[3])
            mins[j] = min(mins[j], val)
            maxs[j] = max(maxs[j], val)
    tmin = (int(floor(mins[0] / 16.0)) * 16, int(floor(mins[1] / 16.0)) * 16)
    bmax = (int(ceil(maxs[0] / 16.0)) * 16, int(ceil(maxs[1] / 16.0)) * 16)
    return tmin, (bmax[0] - tmin[0], bmax[1] - tmin[1])


def fuse_bsp(raw: bytes, srcname='map', marks=None, fused_map=None):
    """Fuse coplanar same-texture faces of an IBSP38 blob.

    Returns (blob, stats); stats carries counts plus 'mapping': per
    fused-face list of source (.bsp) face indices, for the editor loop.

    marks (optional): parsed review JSON {"map":..,"bsp_checksum":..,
    "space":"fused"|"raw","groups":[{"id":..,"faces":[..],
    "method":"auto|single|split|off"}]}. With space=="fused" (lab output)
    face ids refer to the fused map and are translated through fused_map
    (the .fusemap.json sidecar of the current bake); with "raw" they are
    used directly. "off" groups veto their faces from all fusion.
    """
    bsp = BspSource.from_bytes(raw)
    raw = bsp.raw
    nf = bsp.count(L_FACES, 20)
    ne = bsp.count(L_EDGES, 4)
    nt = bsp.count(L_TEXINFO, 76)

    edges = array.array('H')
    edges.frombytes(bsp.lump_bytes(L_EDGES))
    surfedges = array.array('i')
    surfedges.frombytes(bsp.lump_bytes(L_SURFEDGES))
    verts = array.array('f')
    verts.frombytes(bsp.lump_bytes(L_VERTEXES))
    lighting = bsp.lump_bytes(L_LIGHTING)
    face_base = bsp.lumps[L_FACES][0]

    tiflags, tivecs = [], []
    ti_base = bsp.lumps[L_TEXINFO][0]
    for i in range(nt):
        t = S_TEXINFO.unpack_from(raw, ti_base + i * 76)
        tiflags.append(t[8])
        tivecs.append((t[0:4], t[4:8]))

    faces = []
    for i in range(nf):
        r = F_DFACE.unpack_from(raw, face_base + i * 20)
        faces.append(dict(planenum=r[0], side=r[1], firstedge=r[2],
                          numedges=r[3], ti=r[4], styles=r[5:9],
                          lightofs=r[9]))

    nnodes = bsp.count(L_NODES, 28)
    node_base = bsp.lumps[L_NODES][0]
    nodes = []
    face_node = [-1] * nf
    for i in range(nnodes):
        r = S_DNODE.unpack_from(raw, node_base + i * 28)
        ff, n = r[9] & 0xFFFF, r[10] & 0xFFFF
        nodes.append(r)
        for f in range(ff, ff + n):
            assert face_node[f] == -1, (srcname, f)
            face_node[f] = i
    assert all(v >= 0 for v in face_node), "node ranges must partition faces"

    nmodels = bsp.count(L_MODELS, 48)
    model_base = bsp.lumps[L_MODELS][0]
    models = []
    face_sub = [-1] * nf
    for i in range(nmodels):
        m = F_DMODEL.unpack_from(raw, model_base + i * 48)
        models.append(m)
        for f in range(m[10], m[10] + m[11]):
            face_sub[f] = i
    for i, r in enumerate(nodes):
        ff, n = r[9] & 0xFFFF, r[10] & 0xFFFF
        subs = {face_sub[f] for f in range(ff, ff + n)}
        assert len(subs) <= 1, (srcname, i, subs)

    def key(i):
        f = faces[i]
        return (f['planenum'], f['side'], f['ti'], f['styles'],
                face_sub[i], face_node[i])

    # Review marks (editor JSON): {"map":..,"bsp_checksum":..,
    # "space":"fused"|"raw","groups":[{"id":..,"faces":[..],
    # "method":"auto|single|split|off"}]}.
    # The lab marks fused-map faces; translate them to source (.bsp)
    # indices through the current bake's .fusemap.json sidecar.
    veto = set()
    forced = []  # (id, [raw members], method)
    if marks:
        import zlib as _zl
        orig_crc = _zl.crc32(raw) & 0xFFFFFFFF
        if marks.get('bsp_checksum') != orig_crc:
            raise ValueError(
                f"marks bsp_checksum mismatch for {srcname}: map changed "
                f"since marking, re-mark")
        space = marks.get('space', 'fused')
        fmap = None
        if space != 'raw':
            fmap = fused_map
            if fmap is None:
                raise ValueError(
                    f"marks need the current .fusemap.json for {srcname}: "
                    f"bake once without marks first")
            if fmap.get('fuse_rev') != FUSE_REV:
                raise ValueError(
                    f"marks target fuse_rev {fmap.get('fuse_rev')} but "
                    f"baker is at {FUSE_REV}: re-bake and re-mark")
            if fmap.get('bsp_crc32') != orig_crc:
                raise ValueError(
                    f"marks target a stale bake of {srcname}: re-bake "
                    f"without marks first, then re-mark")
        for g in marks.get('groups', []):
            if space == 'raw':
                mem = sorted({int(v) for v in g.get('faces', [])
                              if 0 <= int(v) < nf})
            else:
                flat = fmap['faces']
                mem = set()
                for v in g.get('faces', []):
                    if 0 <= int(v) < len(flat):
                        mem.update(flat[int(v)])
                mem = sorted(mem)
            if not mem:
                continue
            method = g.get('method', 'auto')
            if method == 'off':
                veto.update(mem)
            else:
                if method not in ('auto', 'single', 'split'):
                    method = 'auto'
                forced.append((g.get('id'), mem, method))

    groups = {}
    for i in range(nf):
        if i in veto:
            continue
        if tiflags[faces[i]['ti']] & (0x8 | 0x4):
            continue
        groups.setdefault(key(i), []).append(i)
    uf = UF(nf)
    edge_first = {}
    for k, idxs in groups.items():
        for i in idxs:
            f = faces[i]
            seen = set()
            for e_i in range(f['firstedge'], f['firstedge'] + f['numedges']):
                ei = abs(surfedges[e_i])
                if ei in seen:
                    continue
                seen.add(ei)
                if ei in edge_first:
                    o = edge_first[ei]
                    if o is not None and key(o) == k and o != i:
                        uf.u(i, o)
                        edge_first[ei] = None
                else:
                    edge_first[ei] = i
    islands = {}
    for k, idxs in groups.items():
        for i in idxs:
            islands.setdefault((k, uf.f(i)), []).append(i)
    multi = {k2: v for k2, v in islands.items() if len(v) > 1}
    print(f"{srcname}: faces={nf} groups={len(groups)} multi_islands={len(multi)}")

    # True original block sizes from lump layout (sorted DISTINCT lightofs
    # deltas). The lump is not a clean packing: faces share/overlap blocks,
    # so per-face deltas lie; per-DISTINCT-offset deltas are the ground truth
    # for each stored block.
    losorted = sorted({faces[i]['lightofs'] for i in range(nf)
                       if faces[i]['lightofs'] != -1
                       and not (tiflags[faces[i]['ti']] & 0x8)})
    blocksize = {}
    for k in range(len(losorted)):
        lo = losorted[k]
        nxt = losorted[k + 1] if k + 1 < len(losorted) else len(lighting)
        blocksize[lo] = nxt - lo
    orig_size = {}
    for i in range(nf):
        lo = faces[i]['lightofs']
        if lo != -1 and not (tiflags[faces[i]['ti']] & 0x8):
            orig_size[i] = blocksize.get(lo, -1)

    ext = {}
    for i in range(nf):
        f = faces[i]
        tv0, tv1 = tivecs[f['ti']]
        vlist = []
        for e_i in range(f['firstedge'], f['firstedge'] + f['numedges']):
            se = surfedges[e_i]
            ei = se if se >= 0 else -se
            vlist.append(edges[ei * 2] if se >= 0 else edges[ei * 2 + 1])
        ext[i] = texel_minmax(verts, tv0, tv1, vlist)

    def nstyles(face):
        c = 0
        for s in face['styles']:
            if s == 255:
                break
            c += 1
        return c

    def need_of(i):
        f = faces[i]
        (t0, t1), (e0, e1) = ext[i]
        return (e0 // 16 + 1) * (e1 // 16 + 1) * nstyles(f) * 3

    absorbed = set()
    merged_by_node = {}
    fused = 0
    split_faces = 0
    sk_walk = sk_mix = sk_867 = sk_exact = sk_fan = 0

    def fuse_candidate(idxs, allow_split=False):
        """Try fusing one index set.

        Returns (merged_list, None) on success or (None, reason) with
        reason in walk/mix/867/exact/fan. With allow_split, islands that
        fail as a whole fall back to greedy convex pieces (each a union
        of whole members: no new edges, no light clipping, single
        marksurface mapping stays sound). Geometry-identical whatever the
        entry rotation; orientation is never mirrored.
        """
        def _walk_members(mset):
            """Boundary walk over a member subset. Returns (loop, entries)
            with a single loop, or (None, None). NOTE: no per-face edge
            dedup here on purpose: a spike (same undirected edge twice
            in opposite directions, i.e. a zero-area tail QBSP sometimes
            emits) cancels itself out exactly when both directions are
            counted. Deduping would break the cancellation and reject
            valid unions. Same-direction duplicates fail safely below."""
            dc, em = {}, {}
            for i in mset:
                f = faces[i]
                for e_i in range(f['firstedge'],
                                 f['firstedge'] + f['numedges']):
                    se = surfedges[e_i]
                    ei = se if se >= 0 else -se
                    a, b = (edges[ei * 2], edges[ei * 2 + 1]) if se >= 0 \
                        else (edges[ei * 2 + 1], edges[ei * 2])
                    em[frozenset((a, b))] = ei
                    dc[(a, b)] = dc.get((a, b), 0) + 1
            for ab in list(dc):
                if ab not in dc:
                    continue
                ba = (ab[1], ab[0])
                if ba not in dc:
                    continue
                n1, n2 = dc[ab], dc[ba]
                if n1 == n2:
                    del dc[ab]
                    del dc[ba]
                elif n1 > n2:
                    dc[ab] = n1 - n2
                    del dc[ba]
                else:
                    dc[ba] = n2 - n1
                    del dc[ab]
            nx = {}
            ok = bool(dc)
            for (a, b) in dc:
                if a in nx:
                    ok = False
                    break
                nx[a] = b
            loop = None
            if ok:
                start = next(iter(nx))
                loop = [start]
                cur = start
                while True:
                    cur = nx.get(cur)
                    if cur is None:
                        ok = False
                        break
                    if cur == start:
                        break
                    loop.append(cur)
                    if len(loop) > len(dc):
                        ok = False
                        break
                if ok and len(loop) != len(dc):
                    ok = False
            if not ok or not loop or len(set(loop)) != len(loop):
                return None, None
            entries = []
            for j in range(len(loop)):
                a, b = loop[j], loop[(j + 1) % len(loop)]
                ei = em.get(frozenset((a, b)))
                if ei is None:
                    return None, None
                entries.append(ei if (edges[ei * 2] == a and
                                      edges[ei * 2 + 1] == b) else -ei)
            return loop, entries

        def _project(ploop):
            pts = [(verts[v * 3], verts[v * 3 + 1], verts[v * 3 + 2])
                   for v in ploop]
            nnx = nny = nnz = 0.0
            nl = len(pts)
            for j in range(nl):
                x1, y1, z1 = pts[j]
                x2, y2, z2 = pts[(j + 1) % nl]
                nnx += (y1 - y2) * (z1 + z2)
                nny += (z1 - z2) * (x1 + x2)
                nnz += (x1 - x2) * (y1 + y2)
            ax = 0 if abs(nnx) >= abs(nny) and abs(nnx) >= abs(nnz) else \
                 1 if abs(nny) >= abs(nnz) else 2
            return ([p[(ax + 1) % 3] for p in pts],
                    [p[(ax + 2) % 3] for p in pts])

        def _seg_int(px1, py1, px2, py2, qx1, qy1, qx2, qy2):
            d = (px2 - px1) * (qy2 - qy1) - (py2 - py1) * (qx2 - qx1)
            if abs(d) < 1e-9:
                return False
            t = ((qx1 - px1) * (qy2 - qy1) - (qy1 - py1) * (qx2 - qx1)) / d
            u = ((qx1 - px1) * (py2 - py1) - (qy1 - py1) * (px2 - px1)) / d
            return 1e-9 < t < 1 - 1e-9 and 1e-9 < u < 1 - 1e-9

        def _inside(x, y, qx, qy):
            # Ray cast; points on the boundary count as inside (a diagonal
            # running along an edge is valid).
            nl_ = len(qx)
            inside = False
            for j in range(nl_):
                x1, y1 = qx[j], qy[j]
                x2, y2 = qx[(j + 1) % nl_], qy[(j + 1) % nl_]
                if ((y1 > y) != (y2 > y)) and \
                   (x < (x2 - x1) * (y - y1) / (y2 - y1) + x1):
                    inside = not inside
            if inside:
                return True
            for j in range(nl_):
                x1, y1 = qx[j], qy[j]
                x2, y2 = qx[(j + 1) % nl_], qy[(j + 1) % nl_]
                ex, ey = x2 - x1, y2 - y1
                if abs(ex * (y - y1) - ey * (x - x1)) < 1e-6 and \
                   min(x1, x2) - 1e-6 <= x <= max(x1, x2) + 1e-6 and \
                   min(y1, y2) - 1e-6 <= y <= max(y1, y2) + 1e-6:
                    return True
            return False

        def _fan_ok_at(qx, qy, off):
            nl_ = len(qx)
            o0 = off % nl_
            for j in range(2, nl_ - 1):
                oj = (off + j) % nl_
                mx = (qx[o0] + qx[oj]) / 2.0
                my = (qy[o0] + qy[oj]) / 2.0
                if not _inside(mx, my, qx, qy):
                    return False
                for k in range(nl_):
                    k2 = (k + 1) % nl_
                    if k in (o0, oj) or k2 in (o0, oj):
                        continue
                    if _seg_int(qx[o0], qy[o0], qx[oj], qy[oj],
                                 qx[k], qy[k], qx[k2], qy[k2]):
                        return False
            return True

        def _is_convex(qx, qy):
            m = len(qx)
            s = 0.0
            for j in range(m):
                s += qx[j] * qy[(j + 1) % m] - qx[(j + 1) % m] * qy[j]
            if abs(s) < 1e-12:
                return False
            sgn = 1.0 if s > 0 else -1.0
            for j in range(m):
                ax_, ay_ = qx[j], qy[j]
                bx_, by_ = qx[(j + 1) % m], qy[(j + 1) % m]
                cx_, cy_ = qx[(j + 2) % m], qy[(j + 2) % m]
                ex1, ey1 = bx_ - ax_, by_ - ay_
                ex2, ey2 = cx_ - bx_, cy_ - by_
                l1 = (ex1 * ex1 + ey1 * ey1) ** 0.5
                l2 = (ex2 * ex2 + ey2 * ey2) ** 0.5
                if l1 < 1e-12 or l2 < 1e-12:
                    return False
                if ((ex1 * ey2 - ey1 * ex2) / (l1 * l2)) * sgn < -1e-9:
                    return False
            return True

        def _emit(ploop, pentries, pmembers):
            """Build one merged face dict. Returns (dict, None) or
            (None, reason). Assumes exact members and homogeneous light."""
            f0 = faces[pmembers[0]]
            lo0 = f0['lightofs']
            assert all((faces[i]['lightofs'] != -1) == (lo0 != -1)
                       for i in pmembers)
            tv0, tv1 = tivecs[f0['ti']]
            tmin, mext = texel_minmax(verts, tv0, tv1, ploop)
            ns = nstyles(f0)
            mw, mh = mext[0] // 16 + 1, mext[1] // 16 + 1
            if mw * mh > 867:
                # Engine hard limit: R_BuildLightMap builds into a static
                # 34x34x3 s_blocklights buffer (QBSP cuts faces to fit it).
                return None, '867'
            qx, qy = _project(ploop)
            wk = -1
            for k in range(len(ploop)):
                if _fan_ok_at(qx, qy, k):
                    wk = k
                    break
            if wk < 0:
                return None, 'fan'
            if wk:
                ploop = ploop[wk:] + ploop[:wk]
                pentries = pentries[wk:] + pentries[:wk]
            if lo0 != -1:
                # Luxels are RGB triplets (3 B), styles packed style-major.
                block = bytearray(mw * mh * ns * 3)
                # Per-member copy spans clipped to the merged rect. Members
                # can overshoot it: spike tails (zero-area QBSP edges) cancel
                # out of the walked loop but stay in the member extents, so
                # the raw rect may stick out past the loop bbox on any side.
                # Clipping also keeps every block exactly mw*mh*ns*3 (the old
                # slice-assign quirk silently grew overlong blocks here).
                spans = []
                for i in pmembers:
                    f = faces[i]
                    (t0, t1), (e0, e1) = ext[i]
                    w, h = e0 // 16 + 1, e1 // 16 + 1
                    dx, dy = (t0 - tmin[0]) // 16, (t1 - tmin[1]) // 16
                    assert (t0 - tmin[0]) % 16 == 0 and \
                           (t1 - tmin[1]) % 16 == 0
                    old = lighting[f['lightofs']:f['lightofs'] +
                                   w * h * ns * 3]
                    assert len(old) == w * h * ns * 3, \
                        (srcname, i, w, h, ns)
                    x0 = dx if dx > 0 else 0
                    y0 = dy if dy > 0 else 0
                    x1 = dx + w if dx + w < mw else mw
                    y1 = dy + h if dy + h < mh else mh
                    spans.append((old, w, h, dx, dy, x0, y0, x1, y1))
                    for s_idx in range(ns):
                        for y in range(y0, y1):
                            so = (s_idx * w * h + (y - dy) * w +
                                  (x0 - dx)) * 3
                            do = (s_idx * mw * mh + y * mw + x0) * 3
                            n3 = (x1 - x0) * 3
                            block[do:do + n3] = old[so:so + n3]
                # Gap fill: concave unions leave bounding-rect luxels no
                # member covers (zeros = black above). Bilinear sampling at
                # the inner edges bleeds them in as dark shimmering specks
                # in atlas mode (vertex mode only samples member verts, so
                # it never saw them). Flood-fill every gap from the nearest
                # covered luxel, per style: deterministic, offline, no
                # runtime cost, and GL improves identically.
                for s_idx in range(ns):
                    base = s_idx * mw * mh
                    seen = bytearray(mw * mh)
                    q = deque()
                    for old, w, h, dx, dy, x0, y0, x1, y1 in spans:
                        for y in range(y0, y1):
                            for x in range(x0, x1):
                                c = y * mw + x
                                if not seen[c]:
                                    seen[c] = 1
                                    q.append(c)
                    while q:
                        c = q.popleft()
                        cx, cy = c % mw, c // mw
                        so = (base + c) * 3
                        if cx > 0:
                            n = c - 1
                            if not seen[n]:
                                seen[n] = 1
                                block[(base + n) * 3:(base + n) * 3 + 3] = \
                                    block[so:so + 3]
                                q.append(n)
                        if cx + 1 < mw:
                            n = c + 1
                            if not seen[n]:
                                seen[n] = 1
                                block[(base + n) * 3:(base + n) * 3 + 3] = \
                                    block[so:so + 3]
                                q.append(n)
                        if cy > 0:
                            n = c - mw
                            if not seen[n]:
                                seen[n] = 1
                                block[(base + n) * 3:(base + n) * 3 + 3] = \
                                    block[so:so + 3]
                                q.append(n)
                        if cy + 1 < mh:
                            n = c + mw
                            if not seen[n]:
                                seen[n] = 1
                                block[(base + n) * 3:(base + n) * 3 + 3] = \
                                    block[so:so + 3]
                                q.append(n)
                block = bytes(block)
            else:
                block = None
            return dict(planenum=f0['planenum'], side=f0['side'],
                        numedges=len(ploop), ti=f0['ti'],
                        styles=f0['styles'], block=block,
                        members=list(pmembers), tmin=tmin, mext=mext,
                        loop_entries=list(pentries),
                        osum=sum(orig_size.get(i, -1)
                                 if orig_size.get(i, -1) is not None and
                                 orig_size.get(i, -1) > 0
                                 else need_of(i) for i in pmembers)), None

        def _box_luxels(mset):
            x0 = min(ext[i][0][0] for i in mset)
            y0 = min(ext[i][0][1] for i in mset)
            x1 = max(ext[i][0][0] + ext[i][1][0] for i in mset)
            y1 = max(ext[i][0][1] + ext[i][1][1] for i in mset)
            return ((x1 - x0) // 16 + 1) * ((y1 - y0) // 16 + 1)

        # Exactness prefilter: lit members must be delta-sized and match
        # the replica grid (else the blit source is unanchored). Inexact
        # members are simply left out; -1 (unlit) members need no check.
        fusible = [i for i in idxs
                   if faces[i]['lightofs'] == -1 or
                   orig_size.get(i, -1) == need_of(i)]
        if not fusible:
            return None, 'exact'
        lit0 = {faces[i]['lightofs'] != -1 for i in idxs}
        # Single attempt on the whole set (homogeneous light only).
        first_reason = None
        if len(lit0) <= 1:
            loop, entries = _walk_members(fusible)
            if loop is None:
                first_reason = 'walk'
            else:
                merged, reason = _emit(loop, entries, fusible)
                if merged is not None:
                    return [merged], None
                first_reason = reason
        else:
            first_reason = 'mix'
        if not allow_split:
            return None, first_reason
        # Greedy convex growth fallback: union-find components that fail
        # as a whole are re-grown as maximal convex pieces (each a union
        # of whole members). New edges are never created and light blocks
        # are never clipped, so node ranges, marksurface mapping and the
        # light layout stay sound by construction. Best of 3 deterministic
        # seed orders (min-first, max-first, fixed shuffle).
        adj = {i: set() for i in fusible}
        emap2 = {}
        for i in fusible:
            f = faces[i]
            seen = set()
            for e_i in range(f['firstedge'],
                             f['firstedge'] + f['numedges']):
                ei = abs(surfedges[e_i])
                if ei in seen:
                    continue
                seen.add(ei)
                if ei in emap2:
                    o = emap2[ei]
                    if o is not None:
                        adj[i].add(o)
                        adj[o].add(i)
                        emap2[ei] = None
                else:
                    emap2[ei] = i
        lit_status = {i: faces[i]['lightofs'] != -1 for i in fusible}

        def _grow_run(order):
            pos = {v: k for k, v in enumerate(order)}
            remaining = set(fusible)
            pieces = []
            while remaining:
                seed = min(remaining, key=lambda i: pos[i])
                pmembers = {seed}
                ploop, pentries = _walk_members(pmembers)
                if ploop is None:
                    remaining.discard(seed)
                    continue
                progressed = True
                while progressed:
                    progressed = False
                    nbrs = sorted(
                        (set().union(*[adj[i] for i in pmembers]) &
                         remaining) - pmembers,
                        key=lambda i: pos[i])
                    for nb in nbrs:
                        if lit_status[nb] != lit_status[seed]:
                            continue
                        trial = pmembers | {nb}
                        if _box_luxels(trial) > 867:
                            continue
                        tloop, tentries = _walk_members(trial)
                        if tloop is None:
                            continue
                        qx, qy = _project(tloop)
                        if not _is_convex(qx, qy):
                            continue
                        if not any(_fan_ok_at(qx, qy, k)
                                   for k in range(len(tloop))):
                            continue
                        pmembers, ploop, pentries = trial, tloop, tentries
                        progressed = True
                        break
                if len(pmembers) > 1:
                    d, reason = _emit(ploop, pentries, sorted(pmembers))
                    if d is None:
                        # Cannot happen (box/fan pre-verified); be safe.
                        for i in pmembers:
                            remaining.discard(i)
                        continue
                    pieces.append(d)
                for i in pmembers:
                    remaining.discard(i)
            return pieces

        _orders = [sorted(fusible), sorted(fusible, reverse=True)]
        _shuf = list(fusible)
        random.Random(0xF05E).shuffle(_shuf)
        _orders.append(_shuf)
        _best = None
        for _ord in _orders:
            _p = _grow_run(_ord)
            _a = sum(len(d['members']) for d in _p)
            _k = (_a, -len(_p))
            if _best is None or _k > _best[0]:
                _best = (_k, _p)
        pieces = _best[1]
        if not pieces:
            return None, first_reason
        return pieces, None

    for (k, root), idxs in multi.items():
        merged_list, reason = fuse_candidate(idxs, allow_split=True)
        if merged_list is None:
            if reason == 'walk':
                sk_walk += 1
            elif reason == 'mix':
                sk_mix += 1
            elif reason == '867':
                sk_867 += 1
            elif reason == 'exact':
                sk_exact += 1
            else:
                sk_fan += 1
            continue
        for merged in merged_list:
            merged_by_node.setdefault(face_node[idxs[0]], []).append(merged)
            for i in merged['members']:
                absorbed.add(i)
            if len(merged_list) > 1:
                split_faces += 1
        fused += 1

    print(f"fused={fused} (convex+rotated, {split_faces} split "
          f"pieces) skipped_walk/multi={sk_walk} "
          f"skipped[mix={sk_mix} 867={sk_867} exact={sk_exact} fan={sk_fan}] "
          f"absorbed={len(absorbed)}")

    # Second pass: pairwise fusion over leftovers. A pair sharing exactly
    # one edge always forms a single loop, recovering fusions from islands
    # rejected as a whole. Priority to triangle-involving pairs, greedy
    # without face reuse.
    pf_used = set(absorbed)
    edge_left = {}
    for i in range(nf):
        if i in absorbed or i in veto:
            continue
        f = faces[i]
        if tiflags[f['ti']] & (0x8 | 0x4):
            continue
        seen = set()
        for e_i in range(f['firstedge'], f['firstedge'] + f['numedges']):
            ei = abs(surfedges[e_i])
            if ei in seen:
                continue
            seen.add(ei)
            edge_left.setdefault(ei, []).append(i)
    pair_cands = []
    for ei, owners in edge_left.items():
        if len(owners) != 2:
            continue
        a, b = owners
        if a == b:
            continue
        if key(a) != key(b):
            continue
        tri = 0 if (faces[a]['numedges'] == 3 or
                    faces[b]['numedges'] == 3) else 1
        pair_cands.append((tri, a, b))
    pair_cands.sort()
    pf_fused = 0
    pf_skip = {'walk': 0, 'mix': 0, '867': 0, 'exact': 0, 'fan': 0}
    for _, a, b in pair_cands:
        if a in pf_used or b in pf_used:
            continue
        merged_list, reason = fuse_candidate([a, b])
        if merged_list is None:
            pf_skip[reason] += 1
            continue
        merged = merged_list[0]  # pairs never split (allow_split=False)
        merged_by_node.setdefault(face_node[a], []).append(merged)
        # Absorb only what the merge actually claims: the exactness
        # prefilter can shrink the pair to a single member, and absorbing
        # the dropped partner would leave it unmapped (leaffaces remap
        # asserts). The survivor stays available for other pairs.
        for i in merged['members']:
            pf_used.add(i)
            absorbed.add(i)
        if len(merged['members']) > 1:
            pf_fused += 1

    print(f"pairs: fused={pf_fused} skipped={pf_skip} "
          f"absorbed={len(absorbed)}")

    # Forced groups from the review JSON (editor marks): exact subsets
    # attempted with the requested method. Vetoed faces never reach any
    # pass; members already absorbed are reported, not re-fused.
    ap_fused = ap_skipped = 0
    for gid, members, method in forced:
        members = [i for i in members
                   if not (tiflags[faces[i]['ti']] & (0x8 | 0x4))]
        if not members:
            print(f"  group {gid}: empty (warp/sky), skipped")
            ap_skipped += 1
            continue
        if any(i in veto for i in members):
            print(f"  group {gid}: contains vetoed faces, skipped")
            ap_skipped += 1
            continue
        # Split by key (plane/texture/node/submodel): only homogeneous
        # subsets can fuse. The blocking dimension is reported (e.g.
        # different nodes => PVS culling would prevent drawing the fused
        # face).
        bykey = {}
        for i in members:
            bykey.setdefault(key(i), []).append(i)
        if len(bykey) > 1:
            kinds = set()
            ks = list(bykey)
            for a in ks:
                for b in ks:
                    if a == b:
                        continue
                    if a[0] != b[0]:
                        kinds.add('plane')
                    elif a[1] != b[1]:
                        kinds.add('side')
                    elif a[2] != b[2]:
                        kinds.add('texture')
                    elif a[4] != b[4]:
                        kinds.add('submodel')
                    elif a[5] != b[5]:
                        kinds.add('node')
            print(f"  group {gid}: {len(members)} faces in "
                  f"{len(bykey)} distinct keys "
                  f"({', '.join(sorted(kinds))}), trying per part")
        allow = method in ('split', 'auto')
        for sub in sorted(bykey.values(), key=lambda s: -len(s)):
            if len(sub) < 2:
                print(f"    subgroup {[sub[0]]}: single face, nothing to "
                      f"fuse")
                ap_skipped += 1
                continue
            if all(i in absorbed for i in sub):
                print(f"    subgroup {sub}: already fused by auto, "
                      f"skipped")
                ap_skipped += 1
                continue
            rest = [i for i in sub if i not in absorbed]
            if len(rest) < len(sub):
                print(f"    subgroup {sub}: partial (some already "
                      f"fused), trying rest {rest}")
                sub = rest
                if len(sub) < 2:
                    print(f"    subgroup: single-face rest, nothing to "
                          f"fuse")
                    ap_skipped += 1
                    continue
            merged_list, reason = fuse_candidate(sub, allow_split=allow)
            if merged_list is None:
                print(f"    subgroup {sub}: rejected ({reason})")
                ap_skipped += 1
                continue
            for merged in merged_list:
                merged_by_node.setdefault(face_node[sub[0]], []).append(
                    merged)
                for i in merged['members']:
                    absorbed.add(i)
            print(f"    subgroup {sub}: fused into "
                  f"{len(merged_list)} face(s)")
            ap_fused += 1
    if forced or veto:
        print(f"review: {len(forced)} forced groups "
              f"({ap_fused} fused, {ap_skipped} skipped), "
              f"{len(veto)} vetoed faces")

    # Assemble: per submodel -> per node (lump order) -> untouched + merged.
    # Keeps BOTH node ranges and submodel ranges contiguous (required by
    # R_RecursiveWorldNode and Mod_LoadSubmodels).
    node_sub = []
    for r in nodes:
        ff, n = r[9] & 0xFFFF, r[10] & 0xFFFF
        if n > 0:
            node_sub.append(face_sub[ff])
        else:
            node_sub.append(face_sub[min(ff, nf - 1)])
    out = []
    old2new = {}
    new_models = []
    new_nodes = []
    for mi, m in enumerate(models):
        base_m = len(out)
        for ni, r in enumerate(nodes):
            if node_sub[ni] != mi:
                continue
            ff, n = r[9] & 0xFFFF, r[10] & 0xFFFF
            base_n = len(out)
            for f in range(ff, ff + n):
                if f in absorbed:
                    continue
                old2new[f] = len(out)
                out.append(('orig', f))
            for nf_ in merged_by_node.get(ni, []):
                out.append(('new', nf_))
            new_nodes.append(r[:9] + (base_n, len(out) - base_n))
        new_models.append((m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                           m[8], m[9], base_m, len(out) - base_m))
    n_emitted = sum(len(v) for v in merged_by_node.values())
    assert len(new_nodes) == len(nodes), "every node emitted exactly once"
    assert len(out) == nf - len(absorbed) + n_emitted
    assert len(old2new) == nf - len(absorbed)

    # Per-fused-face member list (source .bsp indices) for the review loop.
    fuse_map = []
    for typ, ref in out:
        if typ == 'orig':
            fuse_map.append([ref])
        else:
            fuse_map.append(list(ref['members']))
    new_surfedges = array.array('i')  # compacted: rebuilt in pack order
    new_lighting = bytearray()
    packed = []
    newlofs = {}  # orig lightofs -> new lightofs (preserves block sharing)
    for typ, ref in out:
        if typ == 'orig':
            f = faces[ref]
            entries = list(surfedges[f['firstedge']:
                                     f['firstedge'] + f['numedges']])
            lo = f['lightofs']
            if lo != -1 and not (tiflags[f['ti']] & 0x8):
                if lo in newlofs:
                    lo = newlofs[lo]
                else:
                    sz = orig_size.get(ref, -1)
                    if sz is None or sz <= 0:
                        (t0, t1), (e0, e1) = ext[ref]
                        ns = nstyles(f)
                        sz = (e0 // 16 + 1) * (e1 // 16 + 1) * ns * 3
                    blk = lighting[lo:lo + sz]
                    assert len(blk) == sz, (ref, len(blk), sz)
                    newlofs[lo] = len(new_lighting)
                    new_lighting.extend(blk)
                    lo = newlofs[lo]
            else:
                lo = -1
            firstedge = len(new_surfedges)
            new_surfedges.extend(entries)
            packed.append((f['planenum'], f['side'], firstedge,
                           f['numedges'], f['ti']) + f['styles'] + (lo,))
        else:
            if ref['block'] is None:
                lo = -1
            else:
                lo = len(new_lighting)
                new_lighting.extend(ref['block'])
            firstedge = len(new_surfedges)
            new_surfedges.extend(ref['loop_entries'])
            packed.append((ref['planenum'], ref['side'], firstedge,
                           ref['numedges'], ref['ti']) + ref['styles'] + (lo,))

    # Leaffaces remap (absorbed faces -> their merged face index).
    isle_new = {}
    for newidx, (typ, ref) in enumerate(out):
        if typ == 'new':
            for o in ref['members']:
                isle_new[o] = newidx
    for o in absorbed:
        assert o in isle_new, o
    marks = array.array('H')
    marks.frombytes(bsp.lump_bytes(L_LEAFFACES))
    remapped = []
    for v in marks:
        v = int(v)
        remapped.append(old2new[v] if v in old2new else isle_new[v])
    new_marks = array.array('H', remapped)

    # Assemble new BSP: same lump order, new offsets.
    blobs = {}
    blobs[L_FACES] = b''.join(F_DFACE.pack(*p) for p in packed)
    blobs[L_SURFEDGES] = new_surfedges.tobytes()
    blobs[L_LIGHTING] = bytes(new_lighting)
    blobs[L_LEAFFACES] = new_marks.tobytes()
    blobs[L_MODELS] = b''.join(F_DMODEL.pack(*m) for m in new_models)
    blobs[L_NODES] = b''.join(S_DNODE.pack(*r) for r in new_nodes)
    for i in range(19):
        if i not in blobs:
            blobs[i] = bsp.lump_bytes(i)

    hdr_ofs = 8 + 19 * 8
    new_lumps = []
    for i in range(19):
        new_lumps.append((hdr_ofs, len(blobs[i])))
        hdr_ofs += len(blobs[i])
    ident, version = struct.unpack_from('<ii', raw, 0)
    outb = bytearray()
    outb += struct.pack('<ii', ident, version)
    for ofs, ln in new_lumps:
        outb += struct.pack('<ii', ofs, ln)
    assert len(outb) == 8 + 19 * 8
    for i in range(19):
        outb += blobs[i]
    assert len(outb) == hdr_ofs
    stats = {'islands': fused, 'pairs': pf_fused, 'applied': ap_fused,
             'vetoed': len(veto), 'absorbed': len(absorbed),
             'mapping': fuse_map}
    return bytes(outb), stats


def main(srcname='base1', mapsdir=None, out=None, apply=None,
         fusedmap=None):
    """Standalone driver (testing only): reports fusion stats; writes the
    fused blob only if --out is given (never <name>v2.bsp: the integrated
    `cook --mcbsp` bake is the only producer)."""
    mapsdir = mapsdir or _default_mapsdir()
    src = os.path.join(mapsdir, srcname + '.bsp')
    marks = None
    if apply:
        import json as _json
        with open(apply) as f:
            marks = _json.load(f)
    if fusedmap is None and marks and marks.get('space', 'fused') != 'raw':
        fusedmap = os.path.join(mapsdir, srcname + '.fusemap.json')
    fmap = None
    if fusedmap and os.path.exists(fusedmap):
        import json as _json
        with open(fusedmap) as f:
            fmap = _json.load(f)
    with open(src, 'rb') as f:
        outb, _stats = fuse_bsp(f.read(), srcname, marks, fmap)
    if out:
        with open(out, 'wb') as f:
            f.write(outb)
        print(f"wrote {out}: {len(outb) / 1024:.0f} KB")


if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser(description='Fuse coplanar faces (testing)')
    ap.add_argument('name', nargs='?', default='base1')
    ap.add_argument('--dir', default=None, help='staging maps dir')
    ap.add_argument('--out', default=None, help='write fused blob here (debug)')
    ap.add_argument('--apply', default=None, help='review JSON path')
    ap.add_argument('--fusedmap', default=None, help='fusemap sidecar path')
    args = ap.parse_args()
    main(args.name, args.dir, args.out, args.apply, args.fusedmap)
