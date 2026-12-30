#!/usr/bin/env python3
"""Repair legacy Makroncast VMU saves (armed trigger_once k10 gap).

Saves written before the k10 armed-trigger_once fix stored a spent
one-shot armer as mask-marked-gone (crosslevel target, trigger_key,
etc.) while the fresh TRIGGERED trigger_once stayed dormant on load:
city2 *87 (bigredoor) never opens even with the Data Spinner, and the
same happens to city3 *86, power2 *22/*34/*35 and waste1 *13.

This is an offline tool (no engine legacy path): it adds the missing
k10 record (state 1) for every dormant TRIGGERED trigger_once whose map
armers are mask-marked gone and has no remaining unmarked armer, then
rebuilds MKVL/MKLU Fletcher-16 and the VMU VMS CRC. Load the repaired
save with the fixed binary.

Accepts:
  - a Dreamcast VMU card image (.vmd / .bin, 128 KiB)
  - a raw MKLU unit file (PC MKQ2U, or a VMS stripped by vmu_extract.py)
  - a single VMS file (header + payload, e.g. vmu_extract.py --raw)

Usage:
  python3 vmu_repair.py SAVE                  # dry-run report
  python3 vmu_repair.py SAVE --apply          # modify in place (.bak)
  python3 vmu_repair.py SAVE -o SAVE.fixed    # write repaired copy
  python3 vmu_repair.py SAVE --maps DIR       # override map lookup dir

Stdlib only. Map entity strings come from the baked .mcbsp/.bsp
(maps/ next to the repo or --maps); pass --maps if the script is run
outside the repo.
"""

import argparse
import os
import re
import shutil
import struct
import sys

BLOCK = 512
FAT_FREE = 0xFFFC
FAT_LAST = 0xFFFA

MAP_NAMES = [
    "base1", "base2", "base3", "biggun", "boss1", "boss2", "bunk1",
    "city1", "city2", "city3", "command", "cool1", "fact1", "fact2",
    "fact3", "hangar1", "hangar2", "jail1", "jail2", "jail3", "jail4",
    "jail5", "lab", "mine1", "mine2", "mine3", "mine4", "mintro",
    "power1", "power2", "security", "space", "strike", "train",
    "ware1", "ware2", "waste1", "waste2", "waste3",
]

# Same skill filtering as g_spawn.c / vmulab dump.py.
NOT_SKILL = {0: 0x100, 1: 0x200, 2: 0x400, 3: 0x400}

MKVL_MAX_K10 = 512
MKVL_K10REC_SIZE = 4


# ---------------------------------------------------------------------------
# Checksums
# ---------------------------------------------------------------------------

def fletcher16(data):
    s1 = 0
    s2 = 0
    for b in data:
        s1 = (s1 + b) % 255
        s2 = (s2 + s1) % 255
    return (s2 << 8) | s1


def crc16_ccitt0(data):
    # KOS net_crc16ccitt(x, n, 0) / mkvl_crc16()
    rv = 0
    for b in data:
        tmp = ((rv >> 8) ^ b) & 0xFFFF
        tmp ^= (tmp >> 4)
        rv = ((rv << 8) ^ (tmp << 12) ^ (tmp << 5) ^ tmp) & 0xFFFF
    return rv


# ---------------------------------------------------------------------------
# Map entity strings (runtime .mcbsp / raw .bsp)
# ---------------------------------------------------------------------------

def read_ent_lump(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] == b"MCB1":
        # MCB1: 32 B header + nsec * (sid, off, size); SEC_ENTSTRING = 12
        magic, ver, flags, bsp_size, crc, nsec, _chk, _r = \
            struct.unpack_from("<4sIIIIIII", data, 0)
        off = 32
        for _ in range(nsec):
            sid, soff, ssize = struct.unpack_from("<III", data, off)
            off += 12
            if sid == 12:
                return data[soff:soff + ssize].decode("latin1")
        raise ValueError("mcbsp without SEC_ENTSTRING: %s" % path)
    if data[:4] == b"IBSP":
        ofs, ln = struct.unpack_from("<ii", data, 8)
        return data[ofs:ofs + ln].decode("latin1")
    raise ValueError("not a map container: %s" % path)


def live_entities(mapname, skill, map_dirs, cache):
    key = (mapname, skill)
    if key in cache:
        return cache[key]

    lump = None
    for d in map_dirs:
        for ext in (".mcbsp", ".bsp"):
            p = os.path.join(d, mapname + ext)
            if os.path.exists(p):
                lump = read_ent_lump(p)
                break
        if lump is not None:
            break
    if lump is None:
        raise FileNotFoundError("map %s not found in %s" %
                                (mapname, ", ".join(map_dirs)))

    ents = []
    for m in re.finditer(r"\{[^{}]*\}", lump):
        attrs = dict(re.findall(r'"([^"]+)"\s+"([^"]*)"', m.group(0)))
        if "classname" not in attrs:
            continue
        sf = int(attrs.get("spawnflags", "0"))
        if attrs["classname"] != "worldspawn" and (sf & NOT_SKILL.get(skill, 0)):
            continue
        ents.append(attrs)

    cache[key] = ents
    return ents


# ---------------------------------------------------------------------------
# MKVL payload
# ---------------------------------------------------------------------------

def u16(buf, off):
    return struct.unpack_from("<H", buf, off)[0]


def parse_mkvl(buf):
    if len(buf) < 79 or buf[:4] != b"MKVL" or buf[4] != 2:
        raise ValueError("bad MKVL header")
    if fletcher16(buf[7:]) != u16(buf, 5):
        raise ValueError("bad MKVL fletcher")

    info = {
        "skill": buf[7],
        "map_id": buf[8],
        "serverflags": buf[9],
    }
    p = 7 + 6
    itemcount = u16(buf, p)
    p += 2 + 64 + itemcount * 2
    moncount = u16(buf, p)
    p += 2 + moncount * 26
    entcount = u16(buf, p)
    p += 2
    maskbytes = (entcount + 7) // 8
    if p + maskbytes > len(buf):
        raise ValueError("truncated mask")
    info["entcount"] = entcount
    info["mask"] = buf[p:p + maskbytes]
    p += maskbytes
    k2n = u16(buf, p)
    p += 2 + k2n * 5
    k5n = u16(buf, p)
    p += 2 + k5n * 14
    p += 21  # player tail
    if p > len(buf):
        raise ValueError("truncated player")

    # Optional tails, matching mkvl_parse().
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    p += 12  # caps
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    p += 4  # secrets/goals
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    k6n = u16(buf, p)
    p += 2 + k6n * 22
    if p > len(buf):
        raise ValueError("truncated k6")
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    k7n = u16(buf, p)
    p += 2 + k7n * 16
    if p > len(buf):
        raise ValueError("truncated k7")
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    p += 2  # kills
    if p > len(buf):
        raise ValueError("truncated kills")
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    k8n = u16(buf, p)
    p += 2 + k8n * 3
    if p > len(buf):
        raise ValueError("truncated k8")
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info
    k9n = u16(buf, p)
    p += 2 + k9n * 198
    if p > len(buf):
        raise ValueError("truncated k9")
    if p == len(buf):
        info["k10_off"] = None
        info["k10_end"] = len(buf)
        info["k10"] = []
        return info

    k10_off = p
    k10n = u16(buf, p)
    if k10n > MKVL_MAX_K10:
        raise ValueError("k10 count out of range")
    p += 2
    k10 = []
    for _ in range(k10n):
        if p + MKVL_K10REC_SIZE > len(buf):
            raise ValueError("truncated k10")
        kind, idx, state = struct.unpack_from("<BHB", buf, p)
        if kind != 10:
            raise ValueError("bad k10 record kind")
        k10.append((idx, state))
        p += MKVL_K10REC_SIZE
    info["k10_off"] = k10_off
    info["k10_end"] = p
    info["k10"] = k10

    # Optional tails after k10: k11 (67), k12 (38), k13 (44),
    # k14 (10), k15 (5), k16 (5). Old saves may end after any tail.
    for rec_size in (67, 38, 44, 10, 5, 5, 15, 10, 34, 8, 12):
        if p == len(buf):
            break
        if p + 2 > len(buf):
            raise ValueError("truncated tail")
        n = u16(buf, p)
        p += 2 + n * rec_size
        if p > len(buf):
            raise ValueError("truncated tail")
    if p != len(buf):
        raise ValueError("tail mismatch")
    return info


def find_broken_triggers(ents, info):
    """Dormant TRIGGERED trigger_once whose armers are all marked gone."""
    mask = info["mask"]
    entcount = info["entcount"]
    if entcount != len(ents):
        raise ValueError("entity count mismatch (map bake differs: %d vs %d)" %
                         (entcount, len(ents)))

    def gone(idx):
        return (mask[idx >> 3] >> (idx & 7)) & 1

    have_k10 = {idx for idx, _state in info["k10"]}
    out = []
    for i, ent in enumerate(ents):
        if ent.get("classname") != "trigger_once":
            continue
        if not (int(ent.get("spawnflags", "0")) & 4):
            continue
        if gone(i):
            continue  # fired/absent: mask frees the fresh copy
        tn = ent.get("targetname", "")
        if not tn:
            continue
        gone_armers = 0
        live_armers = 0
        for j, armer in enumerate(ents):
            if armer.get("target", "") != tn:
                continue
            if gone(j):
                gone_armers += 1
            else:
                live_armers += 1
        if gone_armers > 0 and live_armers == 0 and i not in have_k10:
            out.append({
                "idx": i,
                "targetname": tn,
                "target": ent.get("target", ""),
                "model": ent.get("model", ""),
                "gone_armers": gone_armers,
            })
    return out


def repair_payload(payload, mapname, skill, map_dirs, cache):
    info = parse_mkvl(payload)
    if info["map_id"] >= len(MAP_NAMES):
        raise ValueError("unknown map_id %d" % info["map_id"])
    if MAP_NAMES[info["map_id"]] != mapname:
        raise ValueError("map id/name mismatch")
    ents = live_entities(mapname, skill, map_dirs, cache)
    broken = find_broken_triggers(ents, info)
    if not broken:
        return payload, []

    if len(info["k10"]) + len(broken) > MKVL_MAX_K10:
        raise ValueError("k10 table full")

    recs = b"".join(struct.pack("<BHB", 10, c["idx"], 1) for c in broken)
    if info["k10_off"] is None:
        new = bytearray(payload)
        new += struct.pack("<H", len(broken)) + recs
    else:
        off = info["k10_end"]
        new = bytearray(payload[:off]) + bytearray(recs) + bytearray(payload[off:])
        struct.pack_into("<H", new, info["k10_off"],
                         len(info["k10"]) + len(broken))
    struct.pack_into("<H", new, 5, fletcher16(new[7:]))
    return bytes(new), broken


# ---------------------------------------------------------------------------
# MKLU unit and VMS container
# ---------------------------------------------------------------------------

def repair_unit(raw, maps_dirs, cache):
    if len(raw) < 15 or raw[:4] != b"MKLU" or raw[4] != 0:
        raise ValueError("bad MKLU header")
    if fletcher16(raw[7:]) != u16(raw, 5):
        raise ValueError("bad MKLU fletcher")

    skill = raw[7]
    nmaps = raw[9]
    curmap = raw[10]
    if nmaps == 0 or nmaps > 8:
        raise ValueError("bad map count")
    ids = list(raw[11:11 + nmaps])
    p = 11 + nmaps
    lens = list(struct.unpack_from("<%dH" % nmaps, raw, p))
    p += 2 * nmaps
    pays = []
    for ln in lens:
        if p + ln > len(raw):
            raise ValueError("truncated unit payload")
        pays.append(raw[p:p + ln])
        p += ln
    if p != len(raw):
        raise ValueError("trailing unit bytes")

    reps = []
    new_pays = []
    for mi, (mid, pl) in enumerate(zip(ids, pays)):
        if mid >= len(MAP_NAMES):
            raise ValueError("bad map id %d" % mid)
        mn = MAP_NAMES[mid]
        try:
            new_pl, broken = repair_payload(pl, mn, skill, maps_dirs, cache)
        except ValueError as e:
            # Stash maps from other bakes may differ in entity count:
            # leave them untouched; warn only for the current map.
            if mi == curmap:
                print("  warning: %s: %s (skipped)" % (mn, e),
                      file=sys.stderr)
            new_pays.append(pl)
            continue
        new_pays.append(new_pl)
        for c in broken:
            reps.append((mi, mn, c))
    if not reps:
        return raw, []

    out = bytearray(raw[:11])
    out += bytes(ids)
    for pl in new_pays:
        out += struct.pack("<H", len(pl))
    for pl in new_pays:
        out += pl
    struct.pack_into("<H", out, 5, fletcher16(out[7:]))
    return bytes(out), reps


def repair_vms(raw, maps_dirs, cache):
    if len(raw) < 128:
        return raw, []
    icon = u16(raw, 64)
    dlen = struct.unpack_from("<I", raw, 72)[0]
    hdr_size = 128 + icon * 512
    total = hdr_size + dlen
    if total > len(raw):
        raise ValueError("truncated VMS")
    unit = raw[hdr_size:total]
    if unit[:4] != b"MKLU":
        return raw, []
    new_unit, reps = repair_unit(unit, maps_dirs, cache)
    if not reps:
        return raw, []

    new_total = hdr_size + len(new_unit)
    new_blocks = (new_total + BLOCK - 1) // BLOCK
    out = bytearray(new_blocks * BLOCK)
    out[:hdr_size] = raw[:hdr_size]
    out[hdr_size:hdr_size + len(new_unit)] = new_unit
    struct.pack_into("<I", out, 72, len(new_unit))
    out[70] = out[71] = 0
    crc = crc16_ccitt0(out[:new_total])
    struct.pack_into("<H", out, 70, crc)
    return bytes(out), reps


# ---------------------------------------------------------------------------
# VMU filesystem
# ---------------------------------------------------------------------------

def read_vmu_entries(img):
    if len(img) < 256 * BLOCK or len(img) % BLOCK:
        raise ValueError("not a 128 KiB VMU card image")
    root = img[255 * BLOCK:256 * BLOCK]
    (fat_loc, fat_size, dir_loc, dir_size, _icon,
     blk_cnt) = struct.unpack_from("<HHHHHH", root, 70)
    if fat_size != 1 or blk_cnt == 0 or blk_cnt > 256:
        raise ValueError("unsupported VMU FAT layout")
    fat = list(struct.unpack_from("<256H", img, fat_loc * BLOCK))
    entries = []
    for bi in range(dir_size):
        blkno = dir_loc - bi
        base = blkno * BLOCK
        for i in range(16):
            eoff = base + i * 32
            e = img[eoff:eoff + 32]
            if e[0] == 0:
                continue
            first = u16(e, 2)
            name = e[4:16].split(b"\0", 1)[0].decode("ascii",
                                                         "replace").strip()
            nblocks = u16(e, 24)
            blocks = []
            cur = first
            while cur != FAT_LAST:
                if cur in blocks or cur >= len(fat):
                    raise ValueError("bad FAT chain for %s" % name)
                blocks.append(cur)
                cur = fat[cur]
            if len(blocks) != nblocks:
                raise ValueError("dir/FAT size mismatch for %s" % name)
            raw = b"".join(img[b * BLOCK:(b + 1) * BLOCK] for b in blocks)
            entries.append({
                "name": name,
                "dir_off": eoff,
                "first": first,
                "blocks": blocks,
                "raw": raw,
            })
    return fat_loc, blk_cnt, fat, entries


def write_vmu_file(img, fat_loc, blk_cnt, fat, entry, new_raw):
    new_n = (len(new_raw) + BLOCK - 1) // BLOCK
    old_blocks = entry["blocks"]
    if new_n <= len(old_blocks):
        blocks = old_blocks[:new_n]
        for b in old_blocks[new_n:]:
            fat[b] = FAT_FREE
    else:
        need = new_n - len(old_blocks)
        free = [b for b in range(blk_cnt - 1, -1, -1)
                if fat[b] == FAT_FREE]
        if len(free) < need:
            raise ValueError("VMU full repairing %s" % entry["name"])
        blocks = old_blocks + free[:need]

    for i, b in enumerate(blocks):
        fat[b] = blocks[i + 1] if i + 1 < len(blocks) else FAT_LAST

    img[fat_loc * BLOCK:fat_loc * BLOCK + 512] = \
        struct.pack("<256H", *fat)
    struct.pack_into("<H", img, entry["dir_off"] + 24, len(blocks))

    padded = new_raw + b"\0" * (new_n * BLOCK - len(new_raw))
    for i, b in enumerate(blocks):
        img[b * BLOCK:(b + 1) * BLOCK] = padded[i * BLOCK:(i + 1) * BLOCK]
    entry["blocks"] = blocks
    entry["raw"] = padded


# ---------------------------------------------------------------------------
# Driver
# ---------------------------------------------------------------------------

def default_map_dirs():
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.dirname(os.path.dirname(os.path.dirname(here)))
    return [
        os.path.join(root, "gamedata", "quake2", "baseq2", "maps"),
        os.path.join(root, "gamedata", "assets", "maps"),
        "gamedata/quake2/baseq2/maps",
        "gamedata/assets/maps",
    ]


def print_reps(label, reps):
    for _mi, mn, c in reps:
        print("  %s: %s: +k10 trigger_once lump %d (%s -> %s, %s) "
              "[gone armers %d]" %
              (label, mn, c["idx"], c["targetname"], c["target"] or "-",
               c["model"] or "-", c["gone_armers"]))


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Repair legacy VMU saves missing k10 armed trigger_once")
    ap.add_argument("input", help="VMU image, MKLU/MKQ2U unit or VMS file")
    ap.add_argument("--maps", action="append", default=[],
                    help="map directory (repeatable; default repo gamedata)")
    ap.add_argument("--apply", action="store_true",
                    help="modify input in place (keeps a .bak copy)")
    ap.add_argument("-o", "--out",
                    help="write repaired image/file to this path")
    args = ap.parse_args(argv)

    if args.apply and args.out:
        ap.error("use --apply or -o, not both")

    map_dirs = args.maps + default_map_dirs()
    cache = {}

    with open(args.input, "rb") as f:
        orig = f.read()

    changed = False
    out = orig
    try:
        if orig[:4] == b"MKLU":
            new_unit, reps = repair_unit(orig, map_dirs, cache)
            if reps:
                print_reps(args.input, reps)
                out = new_unit
                changed = True
        else:
            # Try a whole VMU card first; fall back to a single VMS file.
            try:
                fat_loc, blk_cnt, fat, entries = read_vmu_entries(orig)
            except ValueError:
                new_vms, reps = repair_vms(orig, map_dirs, cache)
                if reps:
                    print_reps(args.input, reps)
                    out = new_vms
                    changed = True
            else:
                img = bytearray(orig)
                for entry in entries:
                    new_raw, reps = repair_vms(entry["raw"],
                                               map_dirs, cache)
                    if not reps:
                        continue
                    print_reps("%s:%s" % (args.input, entry["name"]), reps)
                    write_vmu_file(img, fat_loc, blk_cnt, fat, entry,
                                   new_raw)
                    changed = True
                if changed:
                    out = bytes(img)
    except (ValueError, FileNotFoundError) as e:
        print("%s: %s" % (args.input, e), file=sys.stderr)
        return 1

    if not changed:
        print("%s: no legacy trigger_once repairs needed" % args.input)
        return 0

    if args.apply:
        bak = args.input + ".bak"
        if not os.path.exists(bak):
            shutil.copyfile(args.input, bak)
            print("backup: %s" % bak)
        with open(args.input, "wb") as f:
            f.write(out)
        print("repaired: %s" % args.input)
    elif args.out:
        with open(args.out, "wb") as f:
            f.write(out)
        print("wrote: %s" % args.out)
    else:
        print("dry-run: use --apply or -o FILE to write the repair")
    return 0


if __name__ == "__main__":
    sys.exit(main())
