#!/usr/bin/env python3
"""Differential test: C engine converter vs Python cook port.

Runs mcmd2lab/fanstrip_verify --dump (the real engine code,
src/backends/video/models/fanstrip.c) and the cook port
(cook/fanstrip.py) over the same corpus plus synthetic edge cases,
then byte-compares every final glcmd stream. Any divergence (or any
hard bench error) fails loudly.

Usage (from mcmd2lab/):
    make fanstrip-diff            # full baseq2 corpus
    python3 fanstrip_diff.py [--bench BIN] <models...>
"""
import os
import struct
import subprocess
import sys
import tempfile

LAB_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(LAB_DIR, '..', '..', 'tools', 'python'))
from cook import fanstrip  # noqa: E402


def parse_stream(path):
    """Returns (glcmd_ints, is_mcmd) or None when the header itself is
    out of bounds (both sides must then agree to keep/skip)."""
    try:
        with open(path, 'rb') as f:
            data = f.read()
    except OSError:
        return None
    if len(data) > 12 and data[:4] == b'IDP2':
        if len(data) < 68:
            return None
        h = struct.unpack('<17i', data[:68])
        ngl, ogl = h[9], h[15]
        if ngl <= 0 or ogl < 68 or ogl + 4 * ngl > len(data):
            return None
        return (list(struct.unpack('<%di' % ngl, data[ogl:ogl + 4 * ngl])),
                False)
    if len(data) > 68 and data[:4] == b'MCMD':
        ngl = struct.unpack('<I', data[20:24])[0]
        ogl = struct.unpack('<I', data[64:68])[0]
        if ngl <= 0 or ngl > (1 << 20) or ogl + 4 * ngl > len(data):
            return None
        return (list(struct.unpack('<%di' % ngl, data[ogl:ogl + 4 * ngl])),
                True)
    return None


def dump_name(path):
    return path.replace('/', '_') + '.glcmds'


def synth_md2(glcmds):
    """Minimal MD2 image holding just a header + glcmd section (the bench
    and the converter only ever touch those)."""
    hdr = [0x32504449, 8, 0, 0, 0, 0, 0, 0, 0, len(glcmds), 0,
           0, 0, 0, 0, 68, 68 + 4 * len(glcmds)]
    return struct.pack('<17i', *hdr) + struct.pack('<%di' % len(glcmds),
                                                   *glcmds)


def synth_cases(tmp):
    """Hand-built edge streams (chunking, degenerates, malformed)."""
    cases = {}
    ring = []
    for i in range(100):
        ring.extend([0x3F800000 + i, 0x3F800000 - i, 1000 + i])
    cases['fan100'] = [-100] + ring  # forces multi-chunk strips
    strip = []
    for i in range(100):
        strip.extend([0x3F800000 + i, 0x3F800000, 2000 + i])
    cases['strip100'] = [100] + strip  # strip over the chunk cap
    cases['fan3'] = [-3, 1, 2, 10, 3, 4, 11, 5, 6, 12]
    cases['strip3'] = [3, 1, 2, 10, 3, 4, 11, 5, 6, 12]
    cases['tiny12'] = [1, 9, 9, 9, -2, 7, 7, 7, 8, 8, 8, 0]
    cases['empty'] = [0]
    cases['unterminated'] = [3, 1, 1, 1, 2, 2, 2, 3, 3, 3]
    cases['trailing-garbage'] = [3, 1, 1, 1, 2, 2, 2, 3, 3, 3, 0,
                                 9, 9, 9]
    # closed ring (last ring vert == first, like debris1) + UV seam
    # (same xyz idx, different s/t forces extra stitches, never wrong tris)
    cases['closed-seam'] = [-6,
                            10, 10, 0,
                            11, 11, 1, 12, 12, 2, 13, 13, 3,
                            14, 14, 4, 99, 11, 1]
    out = []
    for name, ints in cases.items():
        path = os.path.join(tmp, 'synth-%s.md2' % name)
        with open(path, 'wb') as f:
            f.write(synth_md2(ints))
        out.append(path)
    return out


def main(argv):
    bench = './fanstrip_verify'
    files = []
    i = 1
    while i < len(argv):
        if argv[i] == '--bench' and i + 1 < len(argv):
            bench = argv[i + 1]
            i += 2
        else:
            files.append(argv[i])
            i += 1
    if not files:
        print('usage: fanstrip_diff.py [--bench BIN] <models...>')
        return 2
    tmp = tempfile.mkdtemp(prefix='fanstrip_diff_')
    dump = os.path.join(tmp, 'c')
    os.mkdir(dump)
    files = files + synth_cases(tmp)
    r = subprocess.run([bench, '--dump', dump] + files,
                       capture_output=True, text=True)
    if r.returncode != 0:
        print('C bench itself failed (exit %d):' % r.returncode)
        print(r.stdout[-2000:])
        print(r.stderr[-2000:])
        return 1
    fails = 0
    for path in files:
        parsed = parse_stream(path)
        if parsed is None:
            print('%-70s UNREADABLE (both sides must skip)' % path)
            cpath = os.path.join(dump, dump_name(path))
            if os.path.exists(cpath):
                print('%-70s C-DUMPED-UNREADABLE' % path)
                fails += 1
            continue
        ints, _ismcmd = parsed
        out, _info = fanstrip.convert_glcmds(ints)
        if out is None:
            expected = struct.pack('<%di' % len(ints), *ints)
        else:
            if not fanstrip.validate_glcmds(ints, out):
                print('%-70s PY-VALIDATE-FAIL' % path)
                fails += 1
                continue
            expected = struct.pack('<%di' % len(out), *out)
        cpath = os.path.join(dump, dump_name(path))
        try:
            with open(cpath, 'rb') as f:
                got = f.read()
        except OSError:
            print('%-70s C-NO-DUMP' % path)
            fails += 1
            continue
        if got != expected:
            print('%-70s BYTE-MISMATCH (c=%d py=%d)' %
                  (path, len(got) // 4, len(expected) // 4))
            fails += 1
    print('diff: %d files, %d mismatches' % (len(files), fails))
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
