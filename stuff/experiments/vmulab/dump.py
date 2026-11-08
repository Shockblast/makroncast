#!/usr/bin/env python3
"""vmulab — inspecciona un MKQ2U real contra su .bsp.

Uso:
    python3 dump.py <MKQ2U> <mapa.bsp>

Decodifica cabecera MKLU + payload MKVL del mapa en curso y lista:
pers, inventario no-cero, monstruos con/sin record y bits de máscara
con su classname del lump (alineación por orden de parse, sin las
inhibidas por skill: usa --skill N, default 1/medium).
"""

import re
import struct
import sys

NOT_SKILL = {0: 0x100, 1: 0x200, 2: 0x400, 3: 0x400}


def parse_bsp(path, skill):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"IBSP":
        raise SystemExit("no es IBSP")
    ofs, ln = struct.unpack_from("<ii", data, 8)
    lump = data[ofs:ofs + ln].decode("ascii", "ignore")
    ents = re.findall(r"\{[^{}]*\}", lump)
    live = []
    for e in ents:
        m = dict(re.findall(r'"([^"]+)"\s+"([^"]*)"', e))
        if int(m.get("spawnflags", "0")) & NOT_SKILL.get(skill, 0):
            continue
        live.append(m)
    return live


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    skill = 1
    args = [a for a in sys.argv[1:] if not a.startswith("--skill")]
    for a in sys.argv[1:]:
        if a.startswith("--skill"):
            skill = int(a.split("=")[1])
    raw = open(args[0], "rb").read()
    assert raw[:4] == b"MKLU", raw[:4]
    nmaps, cur = raw[9], raw[10]
    pos = 11
    ids = list(raw[pos:pos + nmaps])
    pos += nmaps
    lens = struct.unpack_from("<%dH" % nmaps, raw, pos)
    pos += 2 * nmaps
    pay = raw[pos:pos + lens[cur]]
    assert pay[:4] == b"MKVL", pay[:4]
    print("skill %d serverflags %02x maps %d cur %d (%s)" %
          (pay[7], pay[9], nmaps, cur, args[0]))
    hp, maxhp, weap = pay[10], pay[11], pay[12]
    itemcount = struct.unpack_from("<H", pay, 13)[0]
    p = 79
    inv = struct.unpack_from("<%dH" % itemcount, pay, p)
    p += itemcount * 2
    moncount = struct.unpack_from("<H", pay, p)[0]
    p += 2
    rec = {}
    for _ in range(moncount):
        sidx, cls = struct.unpack_from("<HB", pay, p)
        hp2 = struct.unpack_from("<H", pay, p + 3)[0]
        ox, oy, oz, yaw = struct.unpack_from("<ffff", pay, p + 5)
        fl = pay[p + 21]
        rec[sidx] = (cls, hp2, ox, oy, oz, yaw, fl)
        p += 22
    entcount = struct.unpack_from("<H", pay, p)[0]
    p += 2
    mask = pay[p:p + (entcount + 7) // 8]
    bits = [i for i in range(entcount) if mask[i >> 3] & (1 << (i & 7))]
    caps = ()
    if p + (entcount + 7) // 8 + 12 <= len(pay):
        caps = struct.unpack_from("<6H", pay, p + (entcount + 7) // 8)
    print("hp %d/%d weapon %d items %d mons %d/%d ents %d maskbits %s" %
          (hp, maxhp, weap, itemcount, len(rec), moncount, entcount, bits))
    print("caps:", caps if caps else "(defaults)")
    live = parse_bsp(args[1], skill)
    print("lump(parse, skill %d): %d ents" % (skill, len(live)))
    if len(live) != entcount:
        print("nota: %d difieren (spawn-funcs que se auto-eliminan: "
              "los bits se alinean tras ellos)" % abs(len(live) - entcount))
    for i in bits:
        m = live[i] if i < len(live) else {}
        print("  bit %d: %s tn=%s" %
              (i, m.get("classname"), m.get("targetname", "")))
    mons = [(i, m) for i, m in enumerate(live)
            if m.get("classname", "").startswith("monster_")]
    print("monstruos lump: %d, sin record:" % len(mons),
          [i for i, _ in mons if i not in rec])
    print("inventario no-cero:", [(k, v) for k, v in enumerate(inv) if v])
    return 0


if __name__ == "__main__":
    sys.exit(main())
