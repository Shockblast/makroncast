#!/usr/bin/env python3
"""Encoder MCMD2 v1 (ver SPEC.md). Uso:
  python3 enc_mcmd2.py in.tris.md2 [out.tris.mcmd2]
Sin out: mismo basename con extension .mcmd2. Informa ratio.
Regla: si el resultado >= original, avisa (conservar el MD2).
"""
import struct, re, sys, os
from collections import defaultdict

MAGIC = 0x444D434D  # 'MCMD'
VERSION_LOSSLESS = 1
VERSION_Q = 2

class BitW:
    def __init__(self):
        self.b = bytearray(); self.acc = 0; self.n = 0; self.bits = 0
    def put(self, val, nbits):
        self.bits += nbits
        for i in range(nbits - 1, -1, -1):
            self.acc = (self.acc << 1) | ((val >> i) & 1)
            self.n += 1
            if self.n == 8:
                self.b.append(self.acc); self.acc = 0; self.n = 0
    def flush(self):
        if self.n:
            self.b.append(self.acc << (8 - self.n))
        return bytes(self.b)

def enc_delta(w, d):
    if d == 0:
        w.put(0b0, 1)
    elif -8 <= d <= 7:
        w.put(0b10, 2); w.put(d & 0xF, 4)
    elif -32 <= d <= 31:
        w.put(0b110, 3); w.put(d & 0x3F, 6)
    else:
        assert -255 <= d <= 255
        w.put(0b111, 3); w.put(d & 0x1FF, 9)

def build_mcmd2(nsk, nxyz, nst, ntris, ngl, nfr, sw, sh, groups,
                scales, trans, verts, lnis, skins, st, tris, glcmds,
                profile_q):
    """Ensambla un MCMD2 completo (v1 o v2/Q). Devuelve bytes."""
    qscales, qtranss = {}, {}
    qverts = {}
    if profile_q:
        for (g, idxs) in groups:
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
                    qv.append(tuple(
                        max(0, min(255, round(
                            (trans[k][a] + verts[k][v][a] * scales[k][a] - lo[a]) / qs[a])))
                        for a in range(3)))
                qverts[k] = qv
    filever = VERSION_Q if profile_q else VERSION_LOSSLESS
    records = {}
    for (g, idxs) in groups:
        b = idxs[0]
        if profile_q:
            vspace = qverts
            rec = (b'\x00' + b''.join(bytes(v) + bytes([lnis[b][k]])
                                      for k, v in enumerate(vspace[b])))
        else:
            vspace = verts
            rec = (b'\x00' + struct.pack('<6f', *(scales[b] + trans[b]))
                   + b''.join(bytes(v) + bytes([lnis[b][k]])
                               for k, v in enumerate(vspace[b])))
        records[b] = rec
        for prev, cur in zip(idxs, idxs[1:]):
            w = BitW()
            for v in range(nxyz):
                for c in range(3):
                    enc_delta(w, vspace[cur][v][c] - vspace[prev][v][c])
                if lnis[cur][v] == lnis[prev][v]:
                    w.put(0, 1)
                else:
                    w.put(1, 1); w.put(lnis[cur][v], 8)
            bits = w.flush()
            if profile_q:
                records[cur] = b'\x01' + struct.pack('<I', w.bits) + bits
            else:
                records[cur] = (b'\x01' + struct.pack('<6f', *(scales[cur] + trans[cur]))
                                + struct.pack('<I', w.bits) + bits)
    ngrp = len(groups)
    grpsz = 48 if profile_q else 24
    hdr_size = 68  # 17 u32, ver SPEC.md
    ofs_skins = hdr_size
    ofs_groups = ofs_skins + nsk * 64
    ofs_framedir = ofs_groups + ngrp * grpsz
    ofs_st = ofs_framedir + nfr * 4
    ofs_tris = ofs_st + len(st)
    ofs_glcmds = ofs_tris + len(tris)
    base = ofs_glcmds + len(glcmds)
    off = base
    framedir = []
    for i in range(nfr):
        framedir.append(off)
        off += len(records[i])
    out = bytearray()
    out += struct.pack('<17I', MAGIC, filever, nxyz, nst, ntris, ngl,
                       nfr, ngrp, nsk, sw, sh,
                       ofs_skins, ofs_groups, ofs_framedir,
                       ofs_st, ofs_tris, ofs_glcmds)
    assert len(out) == 68
    out += skins
    for (g, idxs) in groups:
        out += g.encode()[:16].ljust(16, b'\x00') + struct.pack('<II', idxs[0], len(idxs))
        if profile_q:
            out += struct.pack('<6f', *(qscales[idxs[0]] + qtranss[idxs[0]]))
    for o in framedir:
        out += struct.pack('<I', o)
    out += st + tris + glcmds
    for i in range(nfr):
        out += records[i]
    return bytes(out)


def main(inp, outp, profile_q=False):
    d = open(inp, 'rb').read()
    (ident, md2ver, sw, sh, fs, nsk, nxyz, nst, ntris, ngl, nfr,
     osk, ost, otri, ofr, ogl, oend) = struct.unpack('<17i', d[:68])
    assert ident == 0x32504449 and md2ver == 8, 'no es un MD2 v8'
    scales, trans, verts, lnis, names = [], [], [], [], []
    for i in range(nfr):
        off = ofr + i * fs
        s = struct.unpack('<6f', d[off:off + 24])
        scales.append(s[:3]); trans.append(s[3:])
        names.append(d[off + 24:off + 40].split(b'\x00')[0].decode(errors='replace'))
        vb = d[off + 40:off + 40 + nxyz * 4]
        verts.append([(vb[v * 4], vb[v * 4 + 1], vb[v * 4 + 2]) for v in range(nxyz)])
        lnis.append([vb[v * 4 + 3] for v in range(nxyz)])
    groups = []
    seen = defaultdict(list)
    order = []
    for i, n in enumerate(names):
        g = re.sub(r'[0-9]+$', '', n)
        if g not in seen:
            order.append(g)
        seen[g].append(i)
    # Las rachas deben ser contiguas (el decoder integra por rango).
    # Un mismo nombre repetido mas adelante abre otro grupo con igual nombre.
    for g in order:
        run = []
        for i in seen[g]:
            if run and i != run[-1] + 1:
                groups.append((g, run))
                run = []
            run.append(i)
        if run:
            groups.append((g, run))

    skins = d[osk:osk + nsk * 64]
    st = d[ost:ost + nst * 4]
    tris = d[otri:otri + ntris * 12]
    glcmds = d[ogl:ogl + ngl * 4]

    common = (nsk, nxyz, nst, ntris, ngl, nfr, sw, sh, groups,
              scales, trans, verts, lnis, skins, st, tris, glcmds)
    out_v1 = build_mcmd2(*common, False)
    tag = 'v1'
    out = out_v1
    if profile_q:
        # Q no es win universal (la rejilla por frame se adapta mejor
        # cuando hay gran movimiento con bboxes cambiantes): quedarse
        # con el mejor por fichero. Sin cambios de formato.
        out_q = build_mcmd2(*common, True)
        if len(out_q) < len(out_v1):
            out = out_q
            tag = 'Q'
    open(outp, 'wb').write(out)
    ratio = (1 - len(out) / len(d)) * 100
    print(f'{os.path.basename(inp)}: MD2 {len(d)} B -> MCMD2[{tag}] {len(out)} B '
          f'(ahorro {ratio:.1f}%) {len(groups)} grupos')
    if len(out) >= len(d):
        print('AVISO: expande; conservar el MD2 original.')

if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if a != '--q']
    profile_q = '--q' in sys.argv[1:]
    inp = args[0]
    outp = args[1] if len(args) > 1 else os.path.splitext(inp)[0] + '.mcmd2'
    main(inp, outp, profile_q)
