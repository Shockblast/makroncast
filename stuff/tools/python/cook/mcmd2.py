"""MCMD offline baker: MD2 -> MCMD (.mcmd2).

Cooks Quake II alias models into the Makroncast compressed container so
the engine loads a small file and expands it to a classic MD2 image.

Encoding logic is vendored from the mcmd2lab reference encoder
(enc_mcmd2.py), which is the source of truth alongside mcmd2lab/SPEC.md.
The C decoder (src/backends/video/models/mcmd2.c) is bit-identical there.

Two steps per model (see cook/fanstrip.py for the why):
  1. glcmd fans are rewritten to strips in the staging .md2 itself
     (idempotent: no fans found -> file untouched, mtime preserved).
  2. the .mcmd2 container is baked from the stripped file, so its
     glcmd section is already strips (offsets recompute naturally).

Policy: best-of per file (v3 lossless per-frame grid vs v3 Q unified
grid); Q is kept only when smaller AND its worst world-space error stays
under MCMD_Q_MAXERR. If the .mcmd2 would expand, the MD2 is left unbaked
(engine loads raw .md2; mirror-only models survive via CDI fallback).
v3 stores each record bitstream aligned to 2 bytes as byte-swapped
16-bit words so SH-4 reads 16 MSB-first bits with one aligned mov.w.

Usage:
    ./mkdc cook --mcmd2 [--jobs N] [--force] [--name SUBSTR] [--remove]
"""

import argparse
import multiprocessing
import os
import re
import struct
import sys
from collections import defaultdict

from lib import report
from cook import fanstrip

MCMD_MAGIC = 0x444D434D  # 'MCMD'
MCMD_V1 = 1
MCMD_V2 = 2
MCMD_V3 = 3
MCMD_V3_Q_FLAG = 1

# Q profile: worst world-space error (units) allowed before falling
# back to v1 for that file. Lab worst case over the catalog: 0.8 u.
MCMD_Q_MAXERR = 1.0


class _BitW:
    def __init__(self):
        self.b = bytearray()
        self.acc = 0
        self.n = 0
        self.bits = 0

    def put(self, val, nbits):
        self.bits += nbits
        for i in range(nbits - 1, -1, -1):
            self.acc = (self.acc << 1) | ((val >> i) & 1)
            self.n += 1
            if self.n == 8:
                self.b.append(self.acc)
                self.acc = 0
                self.n = 0

    def flush(self):
        if self.n:
            self.b.append(self.acc << (8 - self.n))
        return bytes(self.b)


def _enc_delta(w, d):
    if d == 0:
        w.put(0b0, 1)
    elif -8 <= d <= 7:
        w.put(0b10, 2)
        w.put(d & 0xF, 4)
    elif -32 <= d <= 31:
        w.put(0b110, 3)
        w.put(d & 0x3F, 6)
    else:
        assert -255 <= d <= 255
        w.put(0b111, 3)
        w.put(d & 0x1FF, 9)


def _group_runs(names):
    """Animation groups as contiguous runs (decoder integrates by range;
    a repeated name later on opens another group with the same name)."""
    seen = defaultdict(list)
    order = []
    for i, n in enumerate(names):
        g = re.sub(r'[0-9]+$', '', n)
        if g not in seen:
            order.append(g)
        seen[g].append(i)
    groups = []
    for g in order:
        run = []
        for i in seen[g]:
            if run and i != run[-1] + 1:
                groups.append((g, run))
                run = []
            run.append(i)
        if run:
            groups.append((g, run))
    return groups


def _bits_v3(bits):
    """Zero-pad to 2 bytes and byte-swap pairs: reading little-endian
    uint16 words yields (b0 << 8) | b1 (the MSB-first stream word)."""
    if len(bits) & 1:
        bits += b'\x00'
    out = bytearray(len(bits))
    out[0::2] = bits[1::2]
    out[1::2] = bits[0::2]
    return bytes(out)


def _build(data, hdr, groups, scales, trans, verts, lnis,
           skins, st, tris, glcmds, use_q):
    (nsk, nxyz, nst, ntris, ngl, nfr, sw, sh) = hdr
    qscales, qtranss, qverts = {}, {}, {}
    maxerr = 0.0
    if use_q:
        for (_g, idxs) in groups:
            lo = [1e30] * 3
            hi = [-1e30] * 3
            for k in idxs:
                for v in range(nxyz):
                    for a in range(3):
                        wv = trans[k][a] + verts[k][v][a] * scales[k][a]
                        lo[a] = min(lo[a], wv)
                        hi[a] = max(hi[a], wv)
            qs = tuple(((hi[a] - lo[a]) / 255.0 if hi[a] > lo[a] else 1.0)
                       for a in range(3))
            qscales[idxs[0]] = qs
            qtranss[idxs[0]] = tuple(lo)
            for k in idxs:
                qv = []
                for v in range(nxyz):
                    q = []
                    for a in range(3):
                        wv = trans[k][a] + verts[k][v][a] * scales[k][a]
                        qq = max(0, min(255, round((wv - lo[a]) / qs[a])))
                        maxerr = max(maxerr, abs(lo[a] + qq * qs[a] - wv))
                        q.append(qq)
                    qv.append(tuple(q))
                qverts[k] = qv
    records = {}
    for (_g, idxs) in groups:
        b = idxs[0]
        vspace = qverts if use_q else verts
        raw = b''.join(bytes(v) + bytes([lnis[b][k]])
                       for k, v in enumerate(vspace[b]))
        if use_q:
            rec = b'\x00\x00' + raw
        else:
            rec = (b'\x00\x00' + struct.pack('<6f', *(scales[b] + trans[b]))
                   + raw)
        records[b] = rec
        for prev, cur in zip(idxs, idxs[1:]):
            w = _BitW()
            for v in range(nxyz):
                for c in range(3):
                    _enc_delta(w, vspace[cur][v][c] - vspace[prev][v][c])
                if lnis[cur][v] == lnis[prev][v]:
                    w.put(0, 1)
                else:
                    w.put(1, 1)
                    w.put(lnis[cur][v], 8)
            bits = _bits_v3(w.flush())
            if use_q:
                records[cur] = (b'\x01\x00' + struct.pack('<I', w.bits)
                                + bits)
            else:
                records[cur] = (b'\x01\x00'
                                + struct.pack('<6f', *(scales[cur] + trans[cur]))
                                + struct.pack('<I', w.bits) + bits)
    ngrp = len(groups)
    grpsz = 48 if use_q else 24
    hdr_size = 72
    ofs_skins = hdr_size
    ofs_groups = ofs_skins + len(skins)
    ofs_framedir = ofs_groups + ngrp * grpsz
    ofs_st = ofs_framedir + nfr * 4
    ofs_tris = ofs_st + len(st)
    ofs_glcmds = ofs_tris + len(tris)
    base = ofs_glcmds + len(glcmds)
    assert (base & 1) == 0
    off = base
    framedir = []
    for i in range(nfr):
        assert (off & 1) == 0 and (len(records[i]) & 1) == 0
        framedir.append(off)
        off += len(records[i])
    out = bytearray()
    out += struct.pack('<17I', MCMD_MAGIC, MCMD_V3, nxyz, nst, ntris, ngl,
                       nfr, ngrp, nsk, sw, sh,
                       ofs_skins, ofs_groups, ofs_framedir,
                       ofs_st, ofs_tris, ofs_glcmds)
    out += struct.pack('<I', MCMD_V3_Q_FLAG if use_q else 0)
    out += skins
    for (g, idxs) in groups:
        out += g.encode()[:16].ljust(16, b'\x00')
        out += struct.pack('<II', idxs[0], len(idxs))
        if use_q:
            out += struct.pack('<6f', *(qscales[idxs[0]] + qtranss[idxs[0]]))
    for o in framedir:
        out += struct.pack('<I', o)
    out += st + tris + glcmds
    for i in range(nfr):
        out += records[i]
    return bytes(out), MCMD_V3, maxerr

def _parse_md2(data):
    (ident, ver, sw, sh, fs, nsk, nxyz, nst, ntris, ngl, nfr,
     osk, ost, otri, ofr, ogl, _oend) = struct.unpack('<17i', data[:68])
    if ident != 0x32504449 or ver != 8:
        return None
    scales, trans, verts, lnis, names = [], [], [], [], []
    for i in range(nfr):
        off = ofr + i * fs
        s = struct.unpack('<6f', data[off:off + 24])
        scales.append(s[:3])
        trans.append(s[3:])
        names.append(data[off + 24:off + 40].split(b'\x00')[0].decode(errors='replace'))
        vb = data[off + 40:off + 40 + nxyz * 4]
        verts.append([(vb[v * 4], vb[v * 4 + 1], vb[v * 4 + 2])
                      for v in range(nxyz)])
        lnis.append([vb[v * 4 + 3] for v in range(nxyz)])
    hdr = (nsk, nxyz, nst, ntris, ngl, nfr, sw, sh)
    sections = (data[osk:osk + nsk * 64], data[ost:ost + nst * 4],
                data[otri:otri + ntris * 12], data[ogl:ogl + ngl * 4])
    return hdr, _group_runs(names), scales, trans, verts, lnis, sections


def _bake_one(src, dst):
    """Returns a result dict (mirrors cook.mcbsp worker reporting)."""
    with open(src, 'rb') as f:
        data = f.read()
    if len(data) < 68 or struct.unpack('<I', data[:4])[0] == MCMD_MAGIC:
        return {'ok': False, 'src': src,
                'err': 'not a raw MD2 (already cooked?)'}
    parsed = _parse_md2(data)
    if parsed is None:
        return {'ok': False, 'src': src, 'err': 'bad MD2 header'}
    hdr, groups, scales, trans, verts, lnis, sections = parsed
    if hdr[5] <= 1:
        return {'ok': False, 'src': src, 'err': 'static (1 frame)'}
    v1, ver, _e1 = _build(data, hdr, groups, scales, trans, verts, lnis,
                          *sections, False)
    best, maxerr, use_q = v1, 0.0, False
    v2, _vver, e2 = _build(data, hdr, groups, scales, trans, verts, lnis,
                           *sections, True)
    if len(v2) < len(v1) and e2 <= MCMD_Q_MAXERR:
        best, ver, maxerr, use_q = v2, MCMD_V3, e2, True
    if len(best) >= len(data):
        return {'ok': False, 'src': src, 'err': 'would expand'}
    with open(dst, 'wb') as f:
        f.write(best)
    return {'ok': True, 'src': src, 'md2_size': len(data),
            'mcmd_size': len(best), 'ver': ver, 'maxerr': maxerr,
            'q': use_q, 'groups': len(groups)}


def _bake_worker(t):
    src, dst = t
    try:
        return _bake_one(src, dst)
    except Exception as e:  # noqa: BLE001 - report per-file, keep going
        return {'ok': False, 'src': src, 'err': str(e)}


def _remove_mcmd2(root):
    count = total = 0
    for dirpath, _dirs, files in os.walk(root):
        for f in files:
            if f.lower().endswith('.mcmd2'):
                path = os.path.join(dirpath, f)
                total += os.path.getsize(path)
                os.remove(path)
                count += 1
    print(f"[MCMD2] Removed {count} files "
          f"({total / 1048576:.1f} MB) from staging.")


def cmd_cook_mcmd2(flags: dict):
    import config
    remove = flags.get('remove', False)
    force = flags.get('force', False)
    jobs = flags.get('jobs')
    name_filter = flags.get('name')

    staging = flags.get('dir') or str(config.cfg.ASSETS_DIR)
    if not os.path.isdir(staging):
        print(f"Error: staging dir not found: {staging}")
        sys.exit(1)

    if remove:
        _remove_mcmd2(staging)
        return

    candidates = []
    for dirpath, dirnames, files in os.walk(staging):
        dirnames.sort()
        for entry in sorted(files):
            if not entry.lower().endswith('.md2'):
                continue
            src = os.path.join(dirpath, entry)
            # NOTE: bodies are all named tris.md2: match against the
            # staging-relative path, not the basename.
            rel = os.path.relpath(src, staging)
            if name_filter and name_filter.lower() not in rel.lower():
                continue
            candidates.append(src)

    if not candidates:
        print("[MCMD2] Nothing to do.")
        return

    # Step 1: strip glcmd fans in the staging .md2 files themselves.
    # Idempotent (no fans -> file untouched, mtime preserved), so the
    # up-to-date checks below stay stable across runs.
    stripped = 0
    for src in candidates:
        rel = os.path.relpath(src, staging)
        try:
            status, detail = fanstrip.rewrite_md2_file(src)
        except OSError as e:
            print(report.conv_error(rel, 'MD2', f'strip pass I/O error: {e}'))
            continue
        if status == 'converted':
            stripped += 1
            print(report.conv_line(rel, 'MD2', detail[0] * 4,
                                   'MD2+strip', detail[1] * 4))
        elif status == 'failed-validation':
            # internal bug (own output rejected): loud, keep legacy
            print(report.conv_error(rel, 'MD2',
                                    f'strip validation failed: {detail}'))
    if stripped:
        print(f"[MCMD2] Stripped fans in {stripped} model(s).")

    # Step 2: bake containers (reads the stripped files, so glcmds
    # land in the container already as strips).
    sources = []
    for src in candidates:
        rel = os.path.relpath(src, staging)
        dst = os.path.join(os.path.dirname(src),
                           os.path.splitext(os.path.basename(src))[0] + '.mcmd2')
        if (not force and os.path.exists(dst)
                and os.path.getmtime(dst) >= os.path.getmtime(src)):
            print(report.conv_skip(rel, 'MD2', 'mcmd2 up to date'))
            continue
        sources.append((src, dst))

    if not sources:
        print("[MCMD2] Nothing to do.")
        return

    workers = jobs or multiprocessing.cpu_count()
    workers = max(1, min(workers, len(sources)))
    print(f"[MCMD2] Baking {len(sources)} model(s) with {workers} worker(s)...")

    if workers == 1:
        results = [_bake_worker(t) for t in sources]
    else:
        with multiprocessing.Pool(processes=workers) as pool:
            results = pool.map(_bake_worker, sources)

    ok = fail = 0
    tot_md2 = tot_mcmd = 0
    for r in results:
        rel = os.path.relpath(r['src'], staging)
        if r['ok']:
            ok += 1
            tot_md2 += r['md2_size']
            tot_mcmd += r['mcmd_size']
            extra = f" v{r['ver']}" + (" Q" if r.get('q') else "")
            if r.get('q'):
                extra += f" err={r['maxerr']:.3f}u"
            print(report.conv_line(rel, 'MD2',
                                   r['md2_size'], 'MCMD2' + extra,
                                   r['mcmd_size']))
        else:
            fail += 1
            print(f"  [MCMD2] SKIP {rel}: {r['err']}")
    if tot_md2:
        print(f"[MCMD2] {ok} baked, {fail} skipped: "
              f"{report.human_size(tot_md2)} -> {report.human_size(tot_mcmd)} "
              f"({(1 - tot_mcmd / tot_md2) * 100:.1f}% saved)")


def main():
    ap = argparse.ArgumentParser(
        description='Bake MD2 models into MCMD .mcmd2 containers '
                    '(glcmd fans are rewritten to strips in the staging '
                    '.md2 first; see cook/fanstrip.py)')
    ap.add_argument('--dir', default=None, help='Directory with .md2 files')
    ap.add_argument('--jobs', '-j', type=int, default=None)
    ap.add_argument('--force', action='store_true')
    ap.add_argument('--remove', action='store_true')
    ap.add_argument('--name', default=None, help='Filter by name substring')
    args = ap.parse_args()

    cmd_cook_mcmd2({'dir': args.dir, 'jobs': args.jobs, 'force': args.force,
                    'remove': args.remove, 'name': args.name})


if __name__ == '__main__':
    main()
