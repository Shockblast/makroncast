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
import struct
import sys
from math import floor, ceil

from cook.mcbsp import (BspSource, L_FACES, L_EDGES, L_SURFEDGES, L_VERTEXES,
                        L_TEXINFO, L_LIGHTING, L_LEAFFACES, L_MODELS, L_NODES,
                        F_DFACE, F_DMODEL, _f32)

S_TEXINFO = struct.Struct('<8fii32si')
S_DNODE = struct.Struct('<i2i3h3hHH')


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


def fuse_bsp(raw: bytes, srcname='map') -> bytes:
    """Fuse coplanar same-texture faces of an IBSP38 blob, return new blob.

    Pure stage used by `cook --mcbsp` (integrated bake): all fusion gates
    (node/submodel ranges, s_blocklights cap, fan validity, exact light
    blocks) live here. Raises on validation failure.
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

    groups = {}
    for i in range(nf):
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
    print(f"{srcname}: faces={nf} grupos={len(groups)} islas_multi={len(multi)}")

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
    sk_walk = sk_mix = sk_867 = sk_exact = sk_fan = 0

    def fuse_candidate(idxs):
        """Try fusing one index set into a single face.

        Returns (merged_dict, None) on success or (None, reason) with
        reason in walk/mix/867/exact/fan. Geometry-identical whatever the
        entry rotation; orientation is never mirrored.
        """
        dcnt, eimap = {}, {}
        for i in idxs:
            f = faces[i]
            for e_i in range(f['firstedge'], f['firstedge'] + f['numedges']):
                se = surfedges[e_i]
                ei = se if se >= 0 else -se
                a, b = (edges[ei * 2], edges[ei * 2 + 1]) if se >= 0 else \
                       (edges[ei * 2 + 1], edges[ei * 2])
                eimap[frozenset((a, b))] = ei
                dcnt[(a, b)] = dcnt.get((a, b), 0) + 1
        for ab in list(dcnt):
            ba = (ab[1], ab[0])
            if ba in dcnt:
                del dcnt[ab]
                dcnt.pop(ba, None)
        nxt = {}
        ok = bool(dcnt)
        for (a, b) in dcnt:
            if a in nxt:
                ok = False
                break
            nxt[a] = b
        loop = None
        if ok:
            start = next(iter(nxt))
            loop = [start]
            cur = start
            while True:
                cur = nxt.get(cur)
                if cur is None:
                    ok = False
                    break
                if cur == start:
                    break
                loop.append(cur)
                if len(loop) > len(dcnt):
                    ok = False
                    break
            if ok and len(loop) != len(dcnt):
                ok = False
        if not ok or not loop:
            return None, 'walk'
        f0 = faces[idxs[0]]
        lofs = {faces[i]['lightofs'] for i in idxs}
        if len({l != -1 for l in lofs}) > 1:
            return None, 'mix'
        loop_edges = []
        for j in range(len(loop)):
            a, b = loop[j], loop[(j + 1) % len(loop)]
            ei = eimap.get(frozenset((a, b)))
            if ei is None:
                ok = False
                break
            loop_edges.append(ei if (edges[ei * 2] == a and
                                     edges[ei * 2 + 1] == b) else -ei)
        if not ok:
            return None, 'walk'
        tv0, tv1 = tivecs[f0['ti']]
        tmin, mext = texel_minmax(verts, tv0, tv1, loop)
        ns = nstyles(f0)
        mw, mh = mext[0] // 16 + 1, mext[1] // 16 + 1
        if mw * mh > 867:
            # Engine hard limit: R_BuildLightMap builds into a static
            # 34x34x3 s_blocklights buffer (QBSP cuts faces to fit it).
            return None, '867'
        # Fan-validity gate: the engine draws every polygon as a TRIANGLE_FAN
        # from vertex 0 (LM_BuildPolygonFromSurface; PVR assumes a convex
        # boundary ring too). The original maps already contain mildly
        # concave faces that fan fine -- what breaks is a fan diagonal
        # leaving the polygon (spills phantom one-sided triangles across
        # notches: covered doorways, z-fighting, invisible from behind).
        # So instead of requiring convexity, verify every fan diagonal
        # (0,i) stays inside the loop (projected to 2D on the dominant axis).
        pts = [(verts[v * 3], verts[v * 3 + 1], verts[v * 3 + 2])
               for v in loop]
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
        px = [p[(ax + 1) % 3] for p in pts]
        py = [p[(ax + 2) % 3] for p in pts]

        def _seg_int(px1, py1, px2, py2, qx1, qy1, qx2, qy2):
            d = (px2 - px1) * (qy2 - qy1) - (py2 - py1) * (qx2 - qx1)
            if abs(d) < 1e-9:
                return False
            t = ((qx1 - px1) * (qy2 - qy1) - (qy1 - py1) * (qx2 - qx1)) / d
            u = ((qx1 - px1) * (py2 - py1) - (qy1 - py1) * (px2 - px1)) / d
            return 1e-9 < t < 1 - 1e-9 and 1e-9 < u < 1 - 1e-9

        def _inside(x, y):
            # Ray cast; points on the boundary count as inside (a diagonal
            # running along an edge is valid).
            inside = False
            for j in range(nl):
                x1, y1 = px[j], py[j]
                x2, y2 = px[(j + 1) % nl], py[(j + 1) % nl]
                if ((y1 > y) != (y2 > y)) and \
                   (x < (x2 - x1) * (y - y1) / (y2 - y1) + x1):
                    inside = not inside
            if inside:
                return True
            for j in range(nl):
                x1, y1 = px[j], py[j]
                x2, y2 = px[(j + 1) % nl], py[(j + 1) % nl]
                ex, ey = x2 - x1, y2 - y1
                if abs(ex * (y - y1) - ey * (x - x1)) < 1e-6 and \
                   min(x1, x2) - 1e-6 <= x <= max(x1, x2) + 1e-6 and \
                   min(y1, y2) - 1e-6 <= y <= max(y1, y2) + 1e-6:
                    return True
            return False

        # Fan validity is checked in every rotation of the loop: the fan
        # origin (vertex 0) is arbitrary, and a diagonal set that spills
        # from one origin can be fully inside from another. The emitted
        # face keeps the winning rotation (geometry identical, only the
        # firstedge start changes). Orientation is never mirrored.
        def _fan_ok_at(off):
            o0 = off % nl
            for j in range(2, nl - 1):
                oj = (off + j) % nl
                mx = (px[o0] + px[oj]) / 2.0
                my = (py[o0] + py[oj]) / 2.0
                if not _inside(mx, my):
                    return False
                for k in range(nl):
                    k2 = (k + 1) % nl
                    if k in (o0, oj) or k2 in (o0, oj):
                        continue
                    if _seg_int(px[o0], py[o0], px[oj], py[oj],
                                 px[k], py[k], px[k2], py[k2]):
                        return False
            return True

        fan_k = -1
        for k in range(nl):
            if _fan_ok_at(k):
                fan_k = k
                break
        if fan_k < 0:
            return None, 'fan'
        if fan_k > 0:
            loop = loop[fan_k:] + loop[:fan_k]
            loop_edges = loop_edges[fan_k:] + loop_edges[:fan_k]
        # Exactness: every member must be delta-sized and match the replica
        # grid (else the blit source is unanchored). All-(-1) islands (no
        # light at all) skip this check.
        if -1 not in lofs:
            exact = all(orig_size.get(i, -1) == need_of(i) for i in idxs)
            if not exact:
                return None, 'exact'
        if -1 in lofs:
            block = None
        else:
            # Luxels are RGB triplets (3 B), styles packed style-major.
            block = bytearray(mw * mh * ns * 3)
            for i in idxs:
                f = faces[i]
                (t0, t1), (e0, e1) = ext[i]
                w, h = e0 // 16 + 1, e1 // 16 + 1
                dx, dy = (t0 - tmin[0]) // 16, (t1 - tmin[1]) // 16
                assert (t0 - tmin[0]) % 16 == 0 and \
                       (t1 - tmin[1]) % 16 == 0
                old = lighting[f['lightofs']:f['lightofs'] + w * h * ns * 3]
                assert len(old) == w * h * ns * 3, (srcname, i, w, h, ns)
                for s_idx in range(ns):
                    for y in range(h):
                        so = (s_idx * w * h + y * w) * 3
                        do = (s_idx * mw * mh + (dy + y) * mw + dx) * 3
                        block[do:do + w * 3] = old[so:so + w * 3]
            block = bytes(block)
        return dict(planenum=f0['planenum'], side=f0['side'],
                    numedges=len(loop), ti=f0['ti'], styles=f0['styles'],
                    block=block, members=list(idxs),
                    tmin=tmin, mext=mext, loop_entries=list(loop_edges),
                    osum=sum(orig_size.get(i, -1)
                             if orig_size.get(i, -1) is not None and
                             orig_size.get(i, -1) > 0
                             else need_of(i) for i in idxs)), None

    for (k, root), idxs in multi.items():
        merged, reason = fuse_candidate(idxs)
        if merged is None:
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
        merged_by_node.setdefault(face_node[idxs[0]], []).append(merged)
        for i in idxs:
            absorbed.add(i)
        fused += 1

    print(f"fusionadas={fused} skipped_walk/multi={sk_walk} "
          f"skipped[mix={sk_mix} 867={sk_867} exact={sk_exact} fan={sk_fan}] "
          f"absorbidas={len(absorbed)}")

    # Second pass: pairwise fusion over leftovers. A pair sharing exactly
    # one edge always forms a single loop, recovering fusions from islands
    # rejected as a whole. Priority to triangle-involving pairs, greedy
    # without face reuse.
    pf_used = set(absorbed)
    edge_left = {}
    for i in range(nf):
        if i in absorbed:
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
        merged, reason = fuse_candidate([a, b])
        if merged is None:
            pf_skip[reason] += 1
            continue
        merged_by_node.setdefault(face_node[a], []).append(merged)
        pf_used.add(a)
        pf_used.add(b)
        absorbed.add(a)
        absorbed.add(b)
        pf_fused += 1

    print(f"parejas: fusionadas={pf_fused} skipped={pf_skip} "
          f"absorbidas={len(absorbed)}")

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
    assert len(new_nodes) == len(nodes), "every node emitted exactly once"
    assert len(out) == nf - len(absorbed) + fused + pf_fused
    assert len(old2new) == nf - len(absorbed)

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
    return bytes(outb)


def main(srcname='base1', mapsdir=None, out=None):
    """Standalone driver (testing only): reports fusion stats; writes the
    fused blob only if --out is given (never <name>v2.bsp: the integrated
    `cook --mcbsp` bake is the only producer)."""
    mapsdir = mapsdir or _default_mapsdir()
    src = os.path.join(mapsdir, srcname + '.bsp')
    with open(src, 'rb') as f:
        outb = fuse_bsp(f.read(), srcname)
    if out:
        with open(out, 'wb') as f:
            f.write(outb)
        print(f"escrito {out}: {len(outb) / 1024:.0f} KB")


if __name__ == '__main__':
    import argparse
    ap = argparse.ArgumentParser(description='Fuse coplanar faces -> <name>v2.bsp')
    ap.add_argument('name', nargs='?', default='base1')
    ap.add_argument('--dir', default=None, help='staging maps dir')
    ap.add_argument('--out', default=None, help='write fused blob here (debug)')
    args = ap.parse_args()
    main(args.name, args.dir, args.out)
