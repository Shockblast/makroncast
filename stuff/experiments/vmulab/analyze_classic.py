#!/usr/bin/env python3
"""vmulab — census: real .bsps + classic .savs -> MKVL projection.

Uso:
    python3 analyze_classic.py <dir-maps-bsp> [dir-save]

Por cada .bsp cuenta entidades (lump 0) y monstruos por classname, y
projects MKVL payload/blocks with the SPEC §1-2 formula:

    payload = 79 + itemcount*2 + 2 + moncount*22 + 2 + ceil(ent/8) +
              2 + 2 + 21          (no k2/k5, common case)
    bloques = 2 + ceil(payload / 512)

With a save dir, it measures the classic .sav/.ssv files and their gzip
ratio (why the snapshot cannot fit on a VMU).
"""

import gzip
import os
import re
import struct
import sys

MONSTER_CLASSES = {
    "monster_berserk", "monster_boss2", "monster_boss3_stand",
    "monster_brain", "monster_chick", "monster_commander_body",
    "monster_flipper", "monster_floater", "monster_flyer",
    "monster_gladiator", "monster_gunner", "monster_hover",
    "monster_infantry", "monster_jorg", "monster_makron",
    "monster_medic", "monster_mutant", "monster_parasite",
    "monster_soldier", "monster_soldier_light", "monster_soldier_ss",
    "monster_supertank", "monster_tank", "monster_tank_commander",
    "misc_insane", "turret_driver",
}

ITEMCOUNT = 42  # medido en game.ssv reales (PLAN §9)


def parse_bsp(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 8 or data[:4] != b"IBSP":
        return None
    (ent_ofs, ent_len) = struct.unpack_from("<ii", data, 8)
    lump = data[ent_ofs:ent_ofs + ent_len].decode("ascii", "ignore")
    classes = re.findall(r'"classname"\s+"([^"]+)"', lump)
    mons = sum(1 for c in classes if c in MONSTER_CLASSES)
    return len(classes), mons


def project(nent, nmon, nitem=ITEMCOUNT, icons=1):
    payload = (79 + nitem * 2 + 2 + nmon * 26 + 2 +
               (nent + 7) // 8 + 2 + 2 + 21 + 12 + 4 + 2)
    # En tarjeta: align_up(128 + 512*icons + payload), cf. SPEC §1.
    blocks = (128 + 512 * icons + payload + 511) // 512
    return payload, blocks


def parse_edges(path):
    """(changelevel targets, unit-cut targets) of a .bsp."""
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 8 or data[:4] != b"IBSP":
        return [], set()
    (ent_ofs, ent_len) = struct.unpack_from("<ii", data, 8)
    lump = data[ent_ofs:ent_ofs + ent_len].decode("ascii", "ignore")
    targets, cuts = [], set()
    for m in re.finditer(r"\{[^{}]*\}", lump):
        e = m.group(0)
        if "target_changelevel" not in e:
            continue
        mm = re.search(r"\"map\"\s+\"([^\"]+)\"", e)
        if not mm:
            continue
        t = mm.group(1)
        t = t.split("+")[-1].split("$")[0].lstrip("*")
        if not t or t.endswith(".cin") or t.endswith(".pcx"):
            continue
        targets.append(t)
        if "*" in mm.group(1):
            cuts.add(t)
    return targets, cuts


def campaign_order(mapdir):
    for cand in ("maps.lst", "../../quake2/baseq2/maps.lst",
                 "../quake2/baseq2/maps.lst"):
        p = os.path.normpath(os.path.join(mapdir, cand))
        if os.path.exists(p):
            break
    else:
        return None
    order = []
    with open(p) as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                order.append(line.split()[0].strip('"'))
    return order


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    mapdir = sys.argv[1]
    savedir = sys.argv[2] if len(sys.argv) > 2 else None

    rows = []
    for fn in sorted(os.listdir(mapdir)):
        if not fn.endswith(".bsp"):
            continue
        r = parse_bsp(os.path.join(mapdir, fn))
        if r is None:
            continue
        nent, nmon = r
        payload, blocks = project(nent, nmon)
        rows.append((fn, nent, nmon, payload, blocks))

    print(f"{'mapa':12} {'ents':>5} {'mons':>4} {'payload':>8} {'bloq':>4}")
    worst = (0, "", 0)
    for fn, nent, nmon, payload, blocks in rows:
        print(f"{fn[:-4]:12} {nent:5} {nmon:4} {payload:7}B {blocks:4}")
        if payload > worst[0]:
            worst = (payload, fn, blocks)
    print(f"-- {len(rows)} mapas; peor: {worst[1]} "
          f"{worst[0]}B -> {worst[2]} bloques")

    # Unidades (episodios): cortes '*' = nueva unidad (el engine borra
    # los mapas archivados y resetea serverflags, cf. SV_GameMap_f y
    # use_target_changelevel). Se derivan de los lumps, no a mano.
    bymap = {fn[:-4]: (nent, nmon, pay, bl) for fn, nent, nmon, pay, bl in rows}
    cuts = set()
    for fn in bymap:
        _, c = parse_edges(os.path.join(mapdir, fn + ".bsp"))
        cuts |= c
    order = campaign_order(mapdir) or sorted(bymap)
    units, cur = [], []
    for m in order:
        if m in cuts and cur:
            units.append(cur)
            cur = []
        if m in bymap:
            cur.append(m)
    if cur:
        units.append(cur)

    print("")
    print(f"{'unit':6} {'maps':>5} {'payload':>8} {'vms1':>7} {'blk1':>4} "
          f"{'vms3':>7} {'blq3':>4}  contenido")
    for i, u in enumerate(units, 1):
        pay = 11 + len(u) + 2 * len(u) + sum(bymap[m][2] for m in u)
        vms1 = 128 + 512 + (pay + 511) // 512 * 512
        vms3 = 128 + 3 * 512 + (pay + 511) // 512 * 512
        print(f"U{i:<5} {len(u):5} {pay:7}B {vms1:6}B {vms1 // 512:4} "
              f"{vms3:6}B {vms3 // 512:4}  {','.join(u)}")

    if savedir and os.path.isdir(savedir):
        print("")
        print(f"{'classic save':40} {'bytes':>9} {'gzip%':>6} {'blks':>5}")
        for root, _, files in os.walk(savedir):
            for fn in sorted(files):
                if not fn.endswith((".sav", ".ssv")):
                    continue
                p = os.path.join(root, fn)
                raw = open(p, "rb").read()
                gz = len(gzip.compress(raw, compresslevel=9))
                ratio = 100.0 * gz / max(len(raw), 1)
                blocks = 2 + (gz + 511) // 512
                print(f"{os.path.relpath(p, savedir):40} "
                      f"{len(raw):9} {ratio:5.1f}% {blocks:5}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
