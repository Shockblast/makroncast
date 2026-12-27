#!/usr/bin/env python3
"""Ad-hoc v2->v3 transform for the MCMD2 SH-4 decode benchmark.

v3 layout used by the experiment: every record gets 1 pad byte after kind so
the bitstream (and ABS raw data) starts 2-byte aligned; each SEQ bitstream is
zero-padded to an even byte count and stored as little-endian uint16 words
whose *value* is the big-endian bitstream pair (bytes swapped), so a SH-4
`mov.w` load yields the next 16 MSB-first stream bits directly.
"""
import struct, sys

def main(src, dst):
    d = open(src, 'rb').read()
    h = list(struct.unpack('<17I', d[:68]))
    (magic, ver, nxyz, nst, ntris, ngl, nfr, ngrp, nsk, skinw, skinh,
     osk, ogrp, ofdir, ost, otri, ogl) = h
    assert ver == 2
    gs = 48
    skins = d[osk:osk+nsk*64]
    groups = d[ogrp:ogrp+ngrp*gs]
    fd_in = [struct.unpack('<I', d[ofdir+i*4:ofdir+i*4+4])[0] for i in range(nfr)]
    st = d[ost:ost+nst*4]; tris = d[otri:otri+ntris*12]; glcmds = d[ogl:ogl+ngl*4]
    records = []
    for i in range(nfr):
        off = fd_in[i]; lim = fd_in[i+1] if i+1 < nfr else len(d)
        rec = d[off:lim]; kind = rec[0]
        if kind == 0:
            nr = bytes([0, 0]) + rec[1:1+nxyz*4]
        elif kind == 1:
            nbits = struct.unpack('<I', rec[1:5])[0]
            bits = rec[5:]
            if len(bits) % 2: bits += b'\0'
            sw = bytearray(len(bits))
            for j in range(0, len(bits), 2):
                sw[j] = bits[j+1]; sw[j+1] = bits[j]
            nr = bytes([1, 0]) + struct.pack('<I', nbits) + bytes(sw)
        else:
            raise SystemExit('bad kind')
        if len(nr) % 2: nr += b'\0'
        records.append(nr)
    ofs_skins = 68
    ofs_groups = ofs_skins + len(skins)
    ofs_framedir = ofs_groups + len(groups)
    ofs_st = ofs_framedir + nfr*4
    ofs_tris = ofs_st + len(st)
    ofs_glcmds = ofs_tris + len(tris)
    rec0 = ofs_glcmds + len(glcmds)
    assert rec0 % 2 == 0
    fd = []; off = rec0
    for nr in records:
        assert off % 2 == 0
        fd.append(off); off += len(nr)
    nh = [magic, ver, nxyz, nst, ntris, ngl, nfr, ngrp, nsk, skinw, skinh,
          ofs_skins, ofs_groups, ofs_framedir, ofs_st, ofs_tris, ofs_glcmds]
    out = bytearray(struct.pack('<17I', *nh))
    out += skins + groups + b''.join(struct.pack('<I', x) for x in fd)
    out += st + tris + glcmds + b''.join(records) + b'\0\0\0\0'
    open(dst, 'wb').write(out)
    print(f'{src}: {len(d)} B -> v3 {len(out)} B (+{len(out)-len(d)} B)')

if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
