#!/usr/bin/env python3
"""vmulab — inspect a real MKQ2U against its map entities.

Uso:
    python3 dump.py <MKQ2U> <mapa.mcbsp|mapa.bsp>

Decode the MKLU header + current-map MKVL payload and list:
pers, nonzero inventory, monsters with/without record and mask bits
with their lump classname. Entities come from the .mcbsp container
(SEC_ENTSTRING: the baked runtime string, fixes included) or, for a
raw .bsp, from its entity lump. Parse-order alignment, minus the
inhibidas por skill: usa --skill N, default 1/medium).
"""

import re
import struct
import sys

NOT_SKILL = {0: 0x100, 1: 0x200, 2: 0x400, 3: 0x400}


def parse_bsp(path, skill):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] == b"MCB1":
        # .mcbsp container: SEC_ENTSTRING (12) is the baked runtime
        # string (fixes included), same bytes the engine spawns.
        magic, ver, flags, bsp_size, crc, nsec, chk, _ = \
            struct.unpack_from("<4sIIIIIII", data, 0)
        off = 32
        lump = None
        for _ in range(nsec):
            sid, soff, ssize = struct.unpack_from("<III", data, off)
            off += 12
            if sid == 12:
                lump = data[soff:soff + ssize].decode("ascii", "ignore")
                break
        if lump is None:
            raise SystemExit("mcbsp without SEC_ENTSTRING")
    elif data[:4] == b"IBSP":
        ofs, ln = struct.unpack_from("<ii", data, 8)
        lump = data[ofs:ofs + ln].decode("ascii", "ignore")
    else:
        raise SystemExit("no es IBSP ni MCB1")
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
    off = pos + sum(lens[:cur])
    pay = raw[off:off + lens[cur]]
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
        fr, sk = struct.unpack_from("<HH", pay, p + 22)
        rec[sidx] = (cls, hp2, ox, oy, oz, yaw, fl, fr, sk)
        p += 26
    entcount = struct.unpack_from("<H", pay, p)[0]
    p += 2
    mask = pay[p:p + (entcount + 7) // 8]
    p += (entcount + 7) // 8
    k2n = struct.unpack_from("<H", pay, p)[0]
    p += 2 + k2n * 5
    k5n = struct.unpack_from("<H", pay, p)[0]
    p += 2 + k5n * 14
    pox, poy, poz = struct.unpack_from("<fff", pay, p)
    print("player at (%.0f %.0f %.0f)" % (pox, poy, poz))
    p += 21  # player tail
    caps = struct.unpack_from("<6H", pay, p) if p + 12 <= len(pay) else ()
    p += 12 if caps else 0
    stats = struct.unpack_from("<2H", pay, p) if p + 4 == len(pay) or p + 4 + 2 <= len(pay) else ()
    p += 4 if stats else 0
    k6 = []
    if p + 2 <= len(pay):
        k6n = struct.unpack_from("<H", pay, p)[0]
        p += 2
        if p + k6n * 22 <= len(pay):
            k6 = [struct.unpack_from("<BHBHffff", pay, p + i * 22)
                  for i in range(k6n)]
            p += k6n * 22
    k7 = []
    if p + 2 <= len(pay):
        k7n = struct.unpack_from("<H", pay, p)[0]
        p += 2
        if p + k7n * 16 <= len(pay):
            k7 = [struct.unpack_from("<BHBfff", pay, p + i * 16)
                  for i in range(k7n)]
            p += k7n * 16
    bits = [i for i in range(entcount) if mask[i >> 3] & (1 << (i & 7))]
    print("hp %d/%d weapon %d items %d mons %d/%d ents %d maskbits %s" %
          (hp, maxhp, weap, itemcount, len(rec), moncount, entcount, bits))
    print("caps:", caps if caps else "(defaults)")
    print("stats (secrets, goals):", stats if stats else "(old save)")
    print("k6 trains:", k6 if k6 else "(none)")
    print("k7 mid-travel:", k7 if k7 else "(none)")
    if p + 2 <= len(pay):
        kills = struct.unpack_from("<H", pay, p)[0]
        print("kills:", kills)
    else:
        kills = None
        print("kills: (old save)")
    k8 = []
    k8n = 0
    q = p + 4
    if kills is not None and p + 4 <= len(pay):
        k8n = struct.unpack_from("<H", pay, p + 2)[0]
        if q + k8n * 4 <= len(pay):
            k8 = [struct.unpack_from("<BH", pay, q + i * 4)
                  for i in range(k8n)]
    print("k8 revealed/armed:", k8 if k8 else "(none)")
    k9 = []
    k9n = 0
    r = q + k8n * 4
    if kills is not None and r + 2 <= len(pay):
        k9n = struct.unpack_from("<H", pay, r)[0]
        r += 2
        if r + k9n * 198 <= len(pay):
            for i in range(k9n):
                b = r + i * 198
                kind, act = pay[b], pay[b + 1]
                tgt = pay[b + 2:b + 34].split(b"\0")[0].decode()
                kil = pay[b + 34:b + 66].split(b"\0")[0].decode()
                msg = pay[b + 66:b + 194].split(b"\0")[0].decode()
                wl = struct.unpack_from("<f", pay, b + 194)[0]
                k9.append((kind, act, tgt, kil, msg, round(wl, 2)))
    print("k9 delayed:", k9 if k9 else "(none)")
    k10 = []
    k10n = 0
    r2 = r + k9n * 198
    if kills is not None and r2 + 2 <= len(pay):
        k10n = struct.unpack_from("<H", pay, r2)[0]
        r2 += 2
        if r2 + k10n * 4 <= len(pay):
            for i in range(k10n):
                kind, idx, st = struct.unpack_from("<BHB", pay, r2 + i * 4)
                k10.append((kind, idx, st))
    print("k10 toggles:", k10 if k10 else "(none)")
    k11 = []
    r3 = r2 + k10n * 4
    if kills is not None and r3 + 2 <= len(pay):
        k11n = struct.unpack_from("<H", pay, r3)[0]
        r3 += 2
        if r3 + k11n * 67 <= len(pay):
            for i in range(k11n):
                b = r3 + i * 67
                kind, style, slen = struct.unpack_from("<BBB", pay, b)
                txt = pay[b + 3:b + 3 + slen].decode()
                k11.append((kind, style, txt))
    print("k11 styles:", k11 if k11 else "(none)")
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
