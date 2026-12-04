#!/usr/bin/env python3
"""Extract a file from a Dreamcast VMU image (emulator .bin or raw dump).

VMU layout from KallistiOS (kernel/arch/dreamcast/{fs/vmufs.c,
include/dc/vmufs.h}): block 255 holds vmu_root_t (fat_loc/fat_size,
dir_loc/dir_size in blocks); directory entries are 32 bytes (16/block);
the FAT is uint16 per block (0xfffc free, 0xfffa last in file).

Usage:
  python3 vmu_extract.py vmu_save_A1.bin            # list files
  python3 vmu_extract.py vmu_save_A1.bin MKLOAD     # print payload as text
  python3 vmu_extract.py vmu_save_A1.bin MKLOAD -o MKLOAD.txt
  python3 vmu_extract.py vmu_save_A1.bin --raw MKLOAD -o MKLOAD.vms

--raw keeps the 128 B VMS header (+ icons); default strips it and prints
only the payload (what MLOAD_SaveVMU wrote). Stdlib only, read-only.
"""

import struct
import sys

BLOCK = 512
FAT_FREE = 0xFFFC
FAT_LAST = 0xFFFA


def read_image(path):
    with open(path, "rb") as f:
        return f.read()


def parse_root(img):
    root = img[255 * BLOCK:256 * BLOCK]
    (fat_loc, fat_size, dir_loc, dir_size, _icon,
     blk_cnt) = struct.unpack_from("<HHHHHH", root, 70)
    return fat_loc, fat_size, dir_loc, dir_size, blk_cnt


def read_fat(img, fat_loc, fat_size):
    raw = img[fat_loc * BLOCK:(fat_loc + fat_size) * BLOCK]
    return struct.unpack("<%dH" % (len(raw) // 2), raw)


def list_dir(img, dir_loc, dir_size):
    # KOS stores the dir backwards: start at dir_loc, go down.
    entries = []
    for b in range(dir_size):
        blk = img[(dir_loc - b) * BLOCK:(dir_loc - b + 1) * BLOCK]
        for i in range(16):
            e = blk[i * 32:(i + 1) * 32]
            ftype = e[0]
            if ftype == 0x00:
                continue
            firstblk, = struct.unpack_from("<H", e, 2)
            # Names are space- or NUL-padded to 12 bytes, no terminator.
            name = e[4:16].decode("ascii", errors="replace").strip(" \x00")
            fsize, hdroff = struct.unpack_from("<HH", e, 24)
            entries.append({
                "name": name, "type": ftype,
                "firstblk": firstblk, "blocks": fsize,
                "hdroff": hdroff,
            })
    return entries


def read_chain(img, fat, firstblk, nblocks):
    out = bytearray()
    blk = firstblk
    seen = set()
    while blk != FAT_LAST and len(out) // BLOCK < nblocks + 1:
        if blk in seen or blk >= len(fat):
            break
        seen.add(blk)
        out += img[blk * BLOCK:(blk + 1) * BLOCK]
        blk = fat[blk]
    return bytes(out)


def strip_vms(blob):
    if len(blob) < 128:
        return blob
    icons = struct.unpack_from("<H", blob, 64)[0]
    return blob[128 + 512 * icons:]


def main(argv):
    args = [a for a in argv[1:] if a not in ("-h", "--help")]
    if "-h" in argv[1:] or "--help" in argv[1:] or not args:
        print(__doc__)
        return 0
    path = args[0]
    raw = "--raw" in args
    out = None
    names = []
    it = iter([a for a in args[1:] if a != "--raw"])
    for a in it:
        if a == "-o":
            out = next(it, None)
        else:
            names.append(a)
    try:
        img = read_image(path)
    except OSError as e:
        print(f"{path}: {e}")
        return 1
    fat_loc, fat_size, dir_loc, dir_size, _blk = parse_root(img)
    fat = read_fat(img, fat_loc, fat_size)
    entries = list_dir(img, dir_loc, dir_size)
    if not names:
        for e in entries:
            kind = "game" if e["type"] == 0xCC else "data"
            print(f"{e['name'].strip():12s} {kind:4s} {e['blocks']:3d} blocks")
        return 0
    ok = True
    for want in names:
        key = want.strip().upper().strip(" \x00")
        match = next((e for e in entries if e["name"] == key), None)
        if match is None:
            print(f"{want}: not found on this VMU")
            ok = False
            continue
        blob = read_chain(img, fat, match["firstblk"], match["blocks"])
        data = blob if raw else strip_vms(blob)
        if out:
            with open(out, "wb") as f:
                f.write(data)
            print(f"{want}: wrote {len(data)} bytes to {out}")
        else:
            sys.stdout.write(data.decode("ascii", errors="replace"))
            if not data.endswith(b"\n"):
                sys.stdout.write("\n")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
