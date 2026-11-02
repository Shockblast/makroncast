#!/usr/bin/env python3
"""Census of animated-lightmap load per .mcbsp map (static, no emulator).

Reads SEC_RFACE (19) from each MCB1 container:
  F_RFACE = <iHhIihhhhBBBBi (32B)
    firstedge, numedges, flags, plane, texinfo,
    tmin_s, tmin_t, ext_s, ext_t, styles[4], lightofs

A face needs dynamic lightmap work when it is lit (lightofs != -1),
not warped (forced 16384 extents), and any style in 1..11 (the animated
set from g_spawn.c: 0 and 63 are single-char static, 12..62 unset).

Luxels per face = ((ext_s >> 4) + 1) * ((ext_t >> 4) + 1).
"""
import glob
import os
import struct
import sys

F_HEADER = struct.Struct('<4sIIIIIII')
F_DIR = struct.Struct('<III')
F_RFACE = struct.Struct('<iHhIihhhhBBBBi')
SEC_RFACE = 19
ANIM_STYLES = set(range(1, 12))


def census(path):
    with open(path, 'rb') as f:
        data = f.read()
    magic, ver, flags, bsp_size, crc, nsec, cksum, _ = F_HEADER.unpack_from(data, 0)
    assert magic == b'MCB1', path
    rface = None
    for i in range(nsec):
        sid, off, size = F_DIR.unpack_from(data, 32 + i * 12)
        if sid == SEC_RFACE:
            rface = (off, size)
    assert rface, path
    off, size = rface
    n = size // 32
    faces = lit = anim = 0
    lit_lux = anim_lux = 0
    per_style = {}
    for i in range(n):
        (fe, ne, fl, pl, ti, t0, t1, ex, ey,
         s0, s1, s2, s3, lightofs) = F_RFACE.unpack_from(data, off + i * 32)
        faces += 1
        if lightofs == -1 or ex >= 16384 or ey >= 16384:
            continue
        lit += 1
        lux = ((ex >> 4) + 1) * ((ey >> 4) + 1)
        lit_lux += lux
        styles = {s for s in (s0, s1, s2, s3) if s in ANIM_STYLES}
        if styles:
            anim += 1
            anim_lux += lux
            for s in styles:
                per_style[s] = per_style.get(s, 0) + lux
    return faces, lit, anim, lit_lux, anim_lux, per_style


def main():
    maps = sorted(glob.glob('gamedata/quake2/baseq2/maps/*.mcbsp'))
    rows = []
    for m in maps:
        try:
            rows.append((os.path.basename(m)[:-6],) + census(m)[:5] + (census(m)[5],))
        except Exception as e:  # noqa: BLE001
            print(f'{m}: ERROR {e}', file=sys.stderr)
    rows.sort(key=lambda r: r[5], reverse=True)
    print(f'{"map":<14}{"faces":>7}{"lit":>7}{"anim":>7}'
          f'{"lit_lux":>10}{"anim_lux":>10}{"anim%":>7}')
    tot_lit = tot_anim = 0
    for name, faces, lit, anim, lit_lux, anim_lux, _ps in rows:
        tot_lit += lit_lux
        tot_anim += anim_lux
        pct = 100.0 * anim_lux / lit_lux if lit_lux else 0.0
        print(f'{name:<14}{faces:>7}{lit:>7}{anim:>7}'
              f'{lit_lux:>10}{anim_lux:>10}{pct:>6.1f}%')
    print(f'TOTAL lit luxels: {tot_lit}, animated: {tot_anim} '
          f'({100.0 * tot_anim / tot_lit:.1f}%)')
    print()
    print('Top animated maps detail (styles contributing luxels):')
    for name, faces, lit, anim, lit_lux, anim_lux, ps in rows[:8]:
        detail = ' '.join(f's{s}:{v}' for s, v in sorted(ps.items()))
        print(f'  {name:<14} {detail}')


main()
