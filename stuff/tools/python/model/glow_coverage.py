#!/usr/bin/env python3
"""P0-D3: glow triangle-coverage diagnostic (offline, zero engine risk).

For each alias model (.mcmd2 or raw .md2) whose skins resolve to a
`<stem>_glow.png` twin in staging, reports which fraction of its glcmd
triangles touch a non-black glow texel (UV bbox test). Predicts
triangle-mask gain per model before implementing the mask
(PLAN-glow-optimization P3).

Inputs (deliberately NOT the cooked containers):
  - plain MD2 tables inside .mcmd2 or raw .md2 (verbatim copies:
    skins/st/tris/glcmds, see mcmd2lab/SPEC.md) — no MCMD frame decode
    needed (UVs don't animate)
  - staging PNG glows (pre-VQ, gamedata/assets/...) — decoding VQ codebooks
    is unnecessary work

Skin glow twins are resolved from the full skin path (like GetGlowImage),
so cross-folder skins (player view weapons) find their shared glow twin.

Usage:
  python3 glow_coverage.py [MODELS...] [--assets gamedata/assets] [--threshold 8]

With no MODELS args, scans all models/ + players/ under assets.
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path, PurePosixPath

MCMD_MAGIC = (ord('D') << 24) + (ord('M') << 16) + (ord('C') << 8) + ord('M')
MD2_MAGIC = 0x32504449
GLMS_MAGIC = (ord('S') << 24) + (ord('M') << 16) + (ord('L') << 8) + ord('G')
GLMS_VERSION = 1
PVR_ALIAS_MAX_PRIM = 64
MCMD_HEADER_SIZE = 68
MAX_SKINNAME = 64


def parse_model(path):
    d = Path(path).read_bytes()
    if len(d) < MCMD_HEADER_SIZE:
        raise ValueError('too small for header')
    magic = struct.unpack('<I', d[:4])[0]
    if magic == MCMD_MAGIC:
        (_mg, _ver, nxyz, nst, ntris, ngl, _nfr, _ngrp, nsk, sw, sh,
         o_sk, _o_gr, _o_fd, o_st, o_tri, o_gl) = struct.unpack('<17I', d[:68])
    elif magic == MD2_MAGIC:
        (_id, _ver, sw, sh, _fs, nsk, nxyz, nst, ntris, ngl, _nfr,
         o_sk, o_st, o_tri, _o_fr, o_gl, _o_end) = struct.unpack('<17i', d[:68])
    else:
        raise ValueError('bad magic (not MCMD/MD2)')
    skins = []
    for i in range(nsk):
        raw = d[o_sk + i * MAX_SKINNAME:o_sk + (i + 1) * MAX_SKINNAME]
        skins.append(raw.split(b'\x00')[0].decode(errors='replace'))
    st = []
    for i in range(nst):
        s, t = struct.unpack('<2h', d[o_st + i * 4:o_st + i * 4 + 4])
        st.append((s, t))
    tris = []
    for i in range(ntris):
        v = struct.unpack('<6h', d[o_tri + i * 12:o_tri + i * 12 + 12])
        tris.append((tuple(v[0:3]), tuple(v[3:6])))
    glcmds = struct.unpack('<%di' % ngl, d[o_gl:o_gl + ngl * 4])
    # walk glcmds for the prim denominator (1 Count call == 1 prim in engine)
    prims = 0
    p = 0
    while p < ngl:
        count = glcmds[p]
        p += 1
        if count == 0:
            break
        prims += 1
        p += abs(count) * 3
    return {'nskins': nsk, 'nxyz': nxyz, 'skinw': sw, 'skinh': sh,
            'skins': skins, 'st': st, 'tris': tris, 'prims': prims,
            'glcmds': glcmds}


def load_png_gray(path):
    """Minimal PNG reader: 8-bit, color types 0/2/3/4/6 -> RGB bytes."""
    d = Path(path).read_bytes()
    if d[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG')
    pos, w, h, depth, ctype, plte = 8, 0, 0, 0, 0, None
    idat = bytearray()
    while pos < len(d):
        (ln,) = struct.unpack('>I', d[pos:pos + 4])
        typ = d[pos + 4:pos + 8]
        chunk = d[pos + 8:pos + 8 + ln]
        if typ == b'IHDR':
            w, h, depth, ctype = struct.unpack('>IIBB', chunk[:10])
        elif typ == b'PLTE':
            plte = chunk
        elif typ == b'IDAT':
            idat += chunk
        elif typ == b'IEND':
            break
        pos += 12 + ln
    if depth != 8 or ctype not in (0, 2, 3, 4, 6):
        raise ValueError(f'unsupported PNG depth={depth} type={ctype}')
    ch = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[ctype]
    raw = zlib.decompress(bytes(idat))
    stride = w * ch
    px = bytearray(w * h * 3)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        f = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        if f == 1:  # Sub
            for i in range(ch, stride):
                line[i] = (line[i] + line[i - ch]) & 0xFF
        elif f == 2:  # Up
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif f == 3:  # Average
            for i in range(stride):
                a = line[i - ch] if i >= ch else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif f == 4:  # Paeth
            for i in range(stride):
                a = line[i - ch] if i >= ch else 0
                b = prev[i]
                c = prev[i - ch] if i >= ch else 0
                pp = a + b - c
                pa, pb, pc = abs(pp - a), abs(pp - b), abs(pp - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
        elif f != 0:
            raise ValueError(f'unknown filter {f}')
        for x in range(w):
            o = y * w + x
            if ctype == 3:
                r, g, b = plte[line[x] * 3:line[x] * 3 + 3]
            elif ctype in (0, 4):
                r = g = b = line[x * ch]
            else:
                r, g, b = line[x * ch:x * ch + 3]
            px[o * 3:o * 3 + 3] = (r, g, b)
        prev = line
    return w, h, px


def integral_mask(w, h, px, threshold):
    """Integral image of (max(r,g,b) > threshold); O(1) bbox queries."""
    integ = [0] * ((w + 1) * (h + 1))
    for y in range(h):
        row = 0
        for x in range(w):
            o = (y * w + x) * 3
            row += 1 if max(px[o], px[o + 1], px[o + 2]) > threshold else 0
            integ[(y + 1) * (w + 1) + x + 1] = integ[y * (w + 1) + x + 1] + row
    return integ


def bbox_hit(integ, w, h, x0, y0, x1, y1):
    x0 = max(0, min(w - 1, x0))
    y0 = max(0, min(h - 1, y0))
    x1 = max(0, min(w - 1, x1))
    y1 = max(0, min(h - 1, y1))
    if x1 < x0 or y1 < y0:
        return False
    s = (integ[(y1 + 1) * (w + 1) + x1 + 1] - integ[y0 * (w + 1) + x1 + 1]
         - integ[(y1 + 1) * (w + 1) + x0] + integ[y0 * (w + 1) + x0])
    return s > 0


def decompose_glcmds(glcmds):
    """Yield glowing-candidate tris as ((u,v,x) x3), mirroring the PVR
    emitter decomposition exactly (fan (0,i,i+1); strip (i,i+1,i+2) with
    b/c swap on odd i; >64-vert prims skipped, count==0 ends)."""
    out = []
    p = 0
    n = len(glcmds)
    while p < n:
        count = glcmds[p]
        p += 1
        if count == 0:
            break
        fan = count < 0
        c = abs(count)
        if c > PVR_ALIAS_MAX_PRIM or c < 3 or p + c * 3 > n:
            p += c * 3
            continue
        verts = []
        for _ in range(c):
            u = struct.unpack('<f', struct.pack('<i', glcmds[p]))[0]
            v = struct.unpack('<f', struct.pack('<i', glcmds[p + 1]))[0]
            x = glcmds[p + 2]
            p += 3
            verts.append((u, v, x))
        if fan:
            idxs = [(0, i, i + 1) for i in range(1, c - 1)]
        else:
            idxs = []
            for i in range(c - 2):
                if i & 1:
                    idxs.append((i, i + 2, i + 1))
                else:
                    idxs.append((i, i + 1, i + 2))
        for a, b, cc in idxs:
            out.append((verts[a], verts[b], verts[cc]))
    return out


def skin_glow_path(model_path, skin_name, assets_root=None):
    """Staging PNG twin for a skin, resolved like GetGlowImage: the glow
    name comes from the FULL skin path (e.g. models/weapons/g_bfg/skin),
    not from the model's directory. assets_root is the staging root that
    skin names are relative to; without it, fall back to the model dir."""
    name = skin_name.replace('\\', '/')
    stem = PurePosixPath(name).stem
    if assets_root is not None:
        cand = (Path(assets_root) / PurePosixPath(name).parent
                / (stem + '_glow.png'))
    else:
        cand = Path(model_path).parent / (stem + '_glow.png')
    return cand if cand.is_file() else None


def bake_model(model_path, threshold, assets_root=None):
    """Build the .glowmask sidecar; returns (path, nskins, total_tris) or None
    when no skin has a glow twin (absent file == legacy full redraw)."""
    m = parse_model(model_path)
    skins_soup = []
    any_twin = False
    for skin in m['skins']:
        gp = skin_glow_path(model_path, skin, assets_root)
        if gp is None:
            skins_soup.append([])
            continue
        any_twin = True
        gw, gh, px = load_png_gray(str(gp))
        integ = integral_mask(gw, gh, px, threshold)
        soup = []
        for (u0, v0, x0), (u1, v1, x1), (u2, v2, x2) in decompose_glcmds(m['glcmds']):
            if x0 < 0 or x1 < 0 or x2 < 0:
                continue
            if x0 >= m['nxyz'] or x1 >= m['nxyz'] or x2 >= m['nxyz']:
                continue
            xa = int(min(u0, u1, u2) * gw)
            xb = int(max(u0, u1, u2) * gw)
            ya = int(min(v0, v1, v2) * gh)
            yb = int(max(v0, v1, v2) * gh)
            if bbox_hit(integ, gw, gh, xa, ya, xb, yb):
                soup += [(u0, v0, x0), (u1, v1, x1), (u2, v2, x2)]
        skins_soup.append(soup)
    if not any_twin:
        return None
    out = bytearray()
    out += struct.pack('<3I', GLMS_MAGIC, GLMS_VERSION, m['nskins'])
    for soup in skins_soup:
        out += struct.pack('<I', len(soup) // 3)
    for soup in skins_soup:
        for u, v, x in soup:
            out += struct.pack('<ffHH', u, v, x, 0)
    sidecar = str(model_path)
    sidecar = sidecar[:sidecar.rindex('.')] + '.glowmask'
    Path(sidecar).write_bytes(bytes(out))
    return sidecar, m['nskins'], sum(len(s) // 3 for s in skins_soup)


def analyze(model_path, threshold, assets_root=None):
    m = parse_model(model_path)
    sw, sh = m['skinw'], m['skinh']
    rows = []
    for skin in m['skins']:
        gp = skin_glow_path(model_path, skin, assets_root)
        if gp is None:
            rows.append((skin, None, 0, 0, 0, 0))
            continue
        gw, gh, px = load_png_gray(str(gp))
        integ = integral_mask(gw, gh, px, threshold)
        glow_tris = 0
        glow_xyz = set()
        for xyz, sts in m['tris']:
            us = [m['st'][si][0] for si in sts]
            vs = [m['st'][si][1] for si in sts]
            x0 = int(min(us) / sw * gw)
            x1 = int(max(us) / sw * gw)
            y0 = int(min(vs) / sh * gh)
            y1 = int(max(vs) / sh * gh)
            if bbox_hit(integ, gw, gh, x0, y0, x1, y1):
                glow_tris += 1
                glow_xyz.update(xyz)
        rows.append((skin, gp.name, len(m['tris']), glow_tris,
                     len(glow_xyz), len(glow_xyz) * 16))
    return m, rows


def _iter_models(roots):
    files = []
    for r in roots:
        if r.is_file() and r.suffix.lower() in ('.mcmd2', '.md2'):
            files.append(r)
        elif r.is_dir():
            for m in sorted(r.rglob('*.mcmd2')) + sorted(r.rglob('*.md2')):
                if m.suffix.lower() == '.md2' and m.with_suffix('.mcmd2').is_file():
                    continue  # cooked container wins; MD2 is stale
                files.append(m)
    return files


def main():
    ap = argparse.ArgumentParser(description='glow triangle coverage per model (.mcmd2 or .md2)')
    ap.add_argument('models', nargs='*', help='.mcmd2/.md2 files or dirs to scan')
    ap.add_argument('--assets', default='gamedata/assets',
                    help='staging root (default: gamedata/assets)')
    ap.add_argument('--threshold', type=int, default=8,
                    help='non-black texel threshold (default: 8)')
    ap.add_argument('--min-glow', action='store_true',
                    help='only show models that have a glow twin')
    ap.add_argument('--bake', action='store_true',
                    help='write .glowmask sidecars next to staged models')
    args = ap.parse_args()
    assets_root = Path(args.assets)

    if args.bake:
        roots = [Path(a) for a in (args.models or
                 [str(assets_root / 'models'),
                  str(assets_root / 'players')])]
        files = _iter_models(roots)
        wrote = tris_total = 0
        for f in files:
            try:
                res = bake_model(str(f), args.threshold, str(assets_root))
            except Exception as e:  # noqa: BLE001 - diagnostic tool
                print(f'{f}: SKIP ({e})', file=sys.stderr)
                continue
            if res is None:
                continue
            sidecar, nskins, ntris = res
            wrote += 1
            tris_total += ntris
            print(f'{sidecar}: {nskins} skins, {ntris} glow tris')
        print(f'baked {wrote} sidecars, {tris_total} glow tris total')
        return 0

    roots = [Path(a) for a in (args.models or
                               [str(Path(args.assets) / 'models'),
                                str(Path(args.assets) / 'players')])]
    files = _iter_models(roots)
    if not files:
        print('no models found', file=sys.stderr)
        return 1

    total_tris = total_glow = 0
    print(f'{"model":50s} {"skin":22s} {"tris":>5s} {"glow":>5s} '
          f'{"cov%":>6s} {"vtx":>5s} {"snapB":>7s}')
    for f in files:
        try:
            m, rows = analyze(str(f), args.threshold, str(assets_root))
        except Exception as e:  # noqa: BLE001 - diagnostic tool, keep going
            print(f'{f}: SKIP ({e})', file=sys.stderr)
            continue
        rel = str(f.relative_to(args.assets)
                  if str(f).startswith(str(args.assets)) else f)
        for skin, glow, ntris, gtris, gvtx, snap in rows:
            if args.min_glow and glow is None:
                continue
            cov = (100.0 * gtris / ntris) if (glow and ntris) else 0.0
            print(f'{rel:50s} {skin[:22]:22s} {ntris:5d} '
                  f'{gtris if glow else "-":>5} {cov:6.1f} {gvtx:5d} {snap:7d}')
            total_tris += ntris if glow else 0
            total_glow += gtris
    if total_tris:
        print(f'\nGLOBAL: {total_glow}/{total_tris} tris with glow '
              f'({100.0 * total_glow / total_tris:.1f}%) — mask would skip '
              f'{100.0 * (1 - total_glow / total_tris):.1f}% of flush prims')
    return 0


if __name__ == '__main__':
    sys.exit(main())
