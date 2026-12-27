"""Fan -> strip rewrite of alias glcmd streams (cook side).

Python port of src/backends/video/models/fanstrip.c, which stays
authoritative: this file must produce byte-identical streams, enforced by
the mcmd2lab fanstrip-diff target (C bench --dump vs this port, over the
whole corpus plus synthetic edge cases).

The engine keeps its load-time converter as a fallback (r_fanstrip) for
uncooked drops; cooked assets carry strips already, so the engine walk
finds no fans and skips (zero runtime cost, zero extra hunk).

 glcmd encoding (ints, little-endian):
   count, then |count| verts of (s_bits, t_bits, xyz_idx); count < 0 is a
   fan (triangles (v0,vi,vi+1)), count > 0 a strip, 0 terminates.
"""

import struct

CHUNK_VERTS = 64  # matches PVR_ALIAS_MAX_PRIM; cuts land on even tri counts

MD2_IDENT = 0x32504449  # 'IDP2'
MD2_VERSION = 8
MD2_HDR_INTS = 17


class _Emit:
    """Chunked strip emitter (mirrors fstrip_t)."""

    def __init__(self):
        self.out = []
        self.hdr = -1
        self.cverts = 0
        self.hist = []
        self.have_lap = False

    def put_int(self, v):
        self.out.append(v)

    def put_vert(self, t):
        t = (t[0], t[1], t[2])
        if self.hdr < 0:
            self.hdr = len(self.out)
            self.out.append(0)
            self.cverts = 0
            if self.have_lap:
                self.out.extend(self.hist[0])
                self.out.extend(self.hist[1])
                self.cverts = 2
        elif self.cverts == CHUNK_VERTS:
            self.out[self.hdr] = self.cverts
            self.hdr = len(self.out)
            self.out.append(0)
            self.out.extend(self.hist[0])
            self.out.extend(self.hist[1])
            self.cverts = 2
            self.have_lap = True
        self.out.extend(t)
        self.cverts += 1
        self.hist.append(t)
        if len(self.hist) > 2:
            del self.hist[0]

    def end_prim(self):
        if self.hdr >= 0:
            self.out[self.hdr] = self.cverts
            self.hdr = -1


def _emit_fan(em, f, n):
    """Greedy fan expansion (mirrors FS_EmitFan). f holds n triples."""
    lg0 = list(f[1])
    em.put_vert(lg0)
    lg1 = list(f[2])
    em.put_vert(lg1)
    lring = list(lg1)
    center = list(f[0])
    em.put_vert(center)
    lg0, lg1 = lg1, center
    g = 3
    for j in range(3, n):
        k = g - 2
        if k & 1:
            match = lg1 == center and lg0 == f[j - 1]
        else:
            match = lg0 == center and lg1 == f[j - 1]
        if match:
            lg0, lg1 = lg1, list(f[j])
            lring = list(lg1)
            em.put_vert(lg1)
            g += 1
        else:
            lg0, lg1 = lg1, list(lring)
            em.put_vert(lg1)
            g += 1
            lg0, lg1 = lg1, list(center)
            em.put_vert(lg1)
            g += 1
            lg0, lg1 = lg1, list(f[j])
            lring = list(lg1)
            em.put_vert(lg1)
            g += 1


def convert_glcmds(cmds):
    """Returns (out_list, 'converted') or (None, reason) with reason in
    {'kept-clean', 'malformed'}. Mirrors Mod_ConvertFanStrips passes 1+2."""
    em = _Emit()
    p = 0
    end = len(cmds)
    converted = False
    em.hdr = -1
    em.have_lap = False
    while True:
        if p >= end:
            return None, 'malformed'
        count = cmds[p]
        p += 1
        if count == 0:
            break
        n = -count if count < 0 else count
        if n < 1 or n > 4096 or p + 3 * n > end:
            return None, 'malformed'
        if n < 3:
            em.put_int(count)
            em.out.extend(cmds[p:p + 3 * n])
            p += 3 * n
            continue
        em.hdr = -1
        em.have_lap = False
        if count < 0:
            converted = True
            _emit_fan(em, [cmds[p + 3 * i:p + 3 * i + 3] for i in range(n)], n)
            p += 3 * n
        else:
            if n > CHUNK_VERTS:
                converted = True
            for j in range(n):
                em.put_vert(cmds[p + 3 * j:p + 3 * j + 3])
            p += 3 * n
        em.end_prim()
    em.put_int(0)
    if not converted:
        return None, 'kept-clean'
    return em.out, 'converted'


def _is_degen(tri):
    return tri[2] == tri[5] or tri[5] == tri[8] or tri[2] == tri[8]


def _tri_eq_rot(a, b):
    for r in range(3):
        ok = True
        for k in range(3):
            if a[3 * k:3 * k + 3] != b[3 * ((k + r) % 3):3 * ((k + r) % 3) + 3]:
                ok = False
                break
        if ok:
            return True
    return False


class _Iter:
    """Triangle-stream iterator (mirrors tri_iter_t)."""

    def __init__(self, cmds):
        self.cmds = cmds
        self.end = len(cmds)
        self.p = 0
        self.count = 0
        self.n = 0
        self.t = 0
        self.a = None
        self.b = None
        self.prim_open = False

    def next(self):
        cmds = self.cmds
        while True:
            if not self.prim_open:
                if self.p >= self.end:
                    return None
                self.count = cmds[self.p]
                self.p += 1
                if self.count == 0:
                    return None
                n = -self.count if self.count < 0 else self.count
                if n < 1 or self.p + 3 * n > self.end:
                    return None
                if n < 3:
                    self.p += 3 * n
                    continue
                self.n = n
                self.t = 1 if self.count < 0 else 0
                self.a = cmds[self.p:self.p + 3]
                self.p += 3
                self.b = cmds[self.p:self.p + 3]
                self.p += 3
                self.prim_open = True
            if self.count < 0:
                if self.t > self.n - 2:
                    self.prim_open = False
                    continue
                if self.p + 3 > self.end:
                    return None
                c = cmds[self.p:self.p + 3]
                self.p += 3
                tri = self.a + self.b + c
                self.b = c
                self.t += 1
                return tri
            if self.t > self.n - 3:
                self.prim_open = False
                continue
            if self.p + 3 > self.end:
                return None
            c = cmds[self.p:self.p + 3]
            self.p += 3
            if self.t & 1:
                tri = self.b + self.a + c
            else:
                tri = self.a + self.b + c
            self.a, self.b = self.b, c
            self.t += 1
            return tri


def validate_glcmds(src, dst):
    """Lockstep proof (mirrors FS_Validate): same triangle sequence up to
    cyclic rotation, no fans left in dst, no prim over the chunk cap, both
    terminators exactly at their ends."""
    sp = 0
    while sp < len(dst):
        oc = dst[sp]
        sp += 1
        if oc == 0:
            break
        if oc < 0 or oc > CHUNK_VERTS:
            return False
        if sp + 3 * oc > len(dst):
            return False
        sp += 3 * oc
    ei = _Iter(src)
    eo = _Iter(dst)
    while True:
        te = ei.next()
        while te is not None and _is_degen(te):
            te = ei.next()
        to = eo.next()
        while to is not None and _is_degen(to):
            to = eo.next()
        if te is None and to is None:
            # output must end exactly; input may carry trailing garbage
            # past its terminator (legacy renderers stop at the first 0)
            return (eo.p == eo.end and eo.p > 0 and dst[eo.p - 1] == 0 and
                    ei.p <= ei.end and ei.p > 0 and src[ei.p - 1] == 0)
        if te is None or to is None:
            return False
        if not _tri_eq_rot(te, to):
            return False


def rewrite_md2_file(path):
    """Convert an MD2 file's glcmd fans to strips in place (staging tree).
    Returns (status, detail) with status in {'converted', 'kept',
    'malformed', 'failed-validation', 'not-md2'}. Only writes when the
    stream actually changes (mtime-stable idempotent runs)."""
    with open(path, 'rb') as f:
        data = f.read()
    if len(data) < 68:
        return 'malformed', 'short file'
    hdr = list(struct.unpack('<17i', data[:68]))
    (ident, ver, sw, sh, fs, nsk, nxyz, nst, ntris, ngl, nfr,
     osk, ost, otri, ofr, ogl, _oend) = hdr
    if ident != MD2_IDENT or ver != MD2_VERSION:
        return 'not-md2', 'ident/version'
    if nxyz <= 0 or nfr <= 0 or ngl <= 0 or ngl > (1 << 20):
        return 'malformed', 'counts'
    spans = {
        'skins': (osk, nsk * 64),
        'st': (ost, nst * 4),
        'tris': (otri, ntris * 12),
        'frames': (ofr, nfr * fs),
        'glcmds': (ogl, ngl * 4),
    }
    for _name, (off, size) in spans.items():
        if off < 68 or size < 0 or off + size > len(data):
            return 'malformed', 'section out of range'
    gl = list(struct.unpack('<%di' % ngl, data[ogl:ogl + 4 * ngl]))
    out, info = convert_glcmds(gl)
    if out is None:
        return ('kept', info)
    if not validate_glcmds(gl, out):
        return ('failed-validation', 'lockstep mismatch')
    # rebuild preserving the original section order
    order = sorted(spans, key=lambda k: spans[k][0])
    blobs = {
        'skins': data[osk:osk + nsk * 64],
        'st': data[ost:ost + nst * 4],
        'tris': data[otri:otri + ntris * 12],
        'frames': data[ofr:ofr + nfr * fs],
        'glcmds': struct.pack('<%di' % len(out), *out),
    }
    new_off = {}
    pos = 68
    for key in order:
        new_off[key] = pos
        pos += len(blobs[key])
    hdr[9] = len(out)  # num_glcmds
    hdr[11] = new_off['skins']
    hdr[12] = new_off['st']
    hdr[13] = new_off['tris']
    hdr[14] = new_off['frames']
    hdr[15] = new_off['glcmds']
    hdr[16] = pos
    new_data = bytearray(struct.pack('<17i', *hdr))
    for key in order:
        new_data += blobs[key]
    with open(path, 'wb') as f:
        f.write(new_data)
    return ('converted', (ngl, len(out)))


def strip_md2_files(candidates, staging, tag='FANSTRIP'):
    """Rewrite glcmd fans -> strips in the given staging .md2 files."""
    import os
    from lib import report

    stripped = 0
    for src in candidates:
        rel = os.path.relpath(src, staging)
        try:
            status, detail = rewrite_md2_file(src)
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
        print(f"[{tag}] Stripped fans in {stripped} model(s).")
    return stripped


def cmd_cook_fanstrip(flags: dict):
    """Standalone MD2 fan->strip pass (also run by cook --mcmd2)."""
    import os
    import sys
    import config

    staging = flags.get('dir') or str(config.cfg.ASSETS_DIR)
    if not os.path.isdir(staging):
        print(f"Error: staging dir not found: {staging}")
        sys.exit(1)
    if flags.get('remove'):
        print("[FANSTRIP] Nothing to remove (in-place MD2 pass).")
        return
    name_filter = flags.get('name')
    candidates = []
    for dirpath, dirnames, files in os.walk(staging):
        dirnames.sort()
        for entry in sorted(files):
            if not entry.lower().endswith('.md2'):
                continue
            src = os.path.join(dirpath, entry)
            rel = os.path.relpath(src, staging)
            if name_filter and name_filter.lower() not in rel.lower():
                continue
            candidates.append(src)
    if not candidates:
        print("[FANSTRIP] Nothing to do.")
        return
    strip_md2_files(candidates, staging, 'FANSTRIP')
