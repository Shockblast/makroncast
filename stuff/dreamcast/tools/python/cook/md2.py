import struct
import os
import sys
import re
from pathlib import Path

import config
from lib import report

IDMD2LITE_HEADER = 0x324C4449
IDALIASHEADER    = 0x32504449

HDR_FMT = '<17i'
HDR_SIZE = struct.calcsize(HDR_FMT)


def _group_frames(names: list[str]) -> list[list[int]]:
    groups = []
    current_prefix = None
    current_group = []

    for i, name in enumerate(names):
        prefix = name.rstrip('0123456789')
        if not prefix:
            prefix = name
        if prefix != current_prefix:
            if current_group:
                groups.append(current_group)
            current_prefix = prefix
            current_group = []
        current_group.append(i)

    if current_group:
        groups.append(current_group)

    return groups


def cook_md2lite(data: bytes, force: bool = False, name: str = "") -> bytes | None:
    prefix = f"  [MD2LITE] {name}: " if name else "  [MD2LITE] "

    if len(data) < HDR_SIZE:
        print(f"{prefix}File too small for header")
        return None

    hdr = struct.unpack_from(HDR_FMT, data, 0)
    (ident, version, skinwidth, skinheight, framesize,
     num_skins, num_xyz, num_st, num_tris, num_glcmds,
     num_frames, ofs_skins, ofs_st, ofs_tris, ofs_frames,
     ofs_glcmds, ofs_end) = hdr

    if ident not in (IDALIASHEADER, IDMD2LITE_HEADER):
        print(f"{prefix}Unknown ident: 0x{ident:08X}")
        return None

    if ident == IDMD2LITE_HEADER and not force:
        print(f"{prefix}Already lite, skipping (use --force to reprocess)")
        return None

    if version != 8:
        print(f"{prefix}Unsupported version: {version}")
        return None

    if num_frames <= 2:
        print(f"{prefix}Only {num_frames} frames, no reduction needed")
        return None

    frame_names = []
    for i in range(num_frames):
        off = ofs_frames + i * framesize + 24
        name = data[off:off+16].split(b'\x00')[0].decode('ascii', errors='replace')
        frame_names.append(name)

    groups = _group_frames(frame_names)

    keep_indices = []
    for group in groups:
        if len(group) <= 2:
            keep_indices.extend(group)
        else:
            keep_indices.extend(group[0::2])

    keep_indices.sort()

    if len(keep_indices) == num_frames:
        print(f"{prefix}No frames removed, skipping")
        return None

    st_size = num_st * 4
    tri_size = num_tris * 12
    new_frame_size = len(keep_indices) * framesize
    glcmd_size = num_glcmds * 4
    skin_names_size = num_skins * 64

    new_ofs_st = HDR_SIZE
    new_ofs_tris = new_ofs_st + st_size
    new_ofs_frames = new_ofs_tris + tri_size
    new_ofs_glcmds = new_ofs_frames + new_frame_size
    new_ofs_skins = new_ofs_glcmds + glcmd_size
    new_ofs_end = new_ofs_skins + skin_names_size

    new_hdr = list(hdr)
    new_hdr[0] = IDMD2LITE_HEADER
    new_hdr[10] = len(keep_indices)
    new_hdr[11] = new_ofs_skins
    new_hdr[12] = new_ofs_st
    new_hdr[13] = new_ofs_tris
    new_hdr[14] = new_ofs_frames
    new_hdr[15] = new_ofs_glcmds
    new_hdr[16] = new_ofs_end

    result = bytearray(struct.pack(HDR_FMT, *new_hdr))
    result.extend(data[ofs_st:ofs_st + st_size])
    result.extend(data[ofs_tris:ofs_tris + tri_size])
    for new_idx, old_idx in enumerate(keep_indices):
        src_off = ofs_frames + old_idx * framesize
        result.extend(data[src_off:src_off + framesize])
    result.extend(data[ofs_glcmds:ofs_glcmds + glcmd_size])
    result.extend(data[ofs_skins:ofs_skins + skin_names_size])

    return bytes(result)


def cmd_cook_md2lite(args: list[str]):
    import glob

    force = "--force" in args
    is_remove = "--remove" in args
    staging = config.cfg.ASSETS_DIR

    if is_remove:
        pattern = str(staging / "**" / "*.md2lite")
        files = sorted(glob.glob(pattern, recursive=True))
        for f in files:
            os.remove(f)
        print(f"[MD2LITE] Removed {len(files)} .md2lite files")
        return

    pattern = str(staging / "**" / "*.md2")
    files = sorted(glob.glob(pattern, recursive=True))

    if not files:
        print("[MD2LITE] No .md2 files found")
        return

    total_orig = 0
    total_lite = 0
    total_count = 0
    skipped_count = 0

    for src_path in files:
        rel = os.path.relpath(src_path, str(staging))
        dst_path = os.path.splitext(src_path)[0] + ".md2lite"

        with open(src_path, 'rb') as f:
            data = f.read()

        orig_size = len(data)
        result = cook_md2lite(data, force=force, name=rel)

        if result is None:
            skipped_count += 1
            continue

        with open(dst_path, 'wb') as f:
            f.write(result)

        total_orig += orig_size
        total_lite += len(result)
        total_count += 1
        print(report.conv_line(rel, "MD2", orig_size, "MD2LITE", len(result)))

    print(f"[MD2LITE] Done. {total_count} converted{', '+str(skipped_count)+' skipped' if skipped_count else ''}.")
    if total_count > 0:
        print(f"  {report.conv_summary('MD2', 'MD2LITE', total_orig, total_lite, total_count)}")


def _load_unused_db():
    db_path = Path(__file__).parent.parent.parent.parent / "unused_md2frames.txt"
    db = {}
    if not db_path.exists():
        return db
    current_monster = None
    with open(db_path) as f:
        for line in f:
            line = line.strip()
            m = re.match(r'# (\S+/tris\.md2)\s+', line)
            if m:
                current_monster = m.group(1)  # e.g. "berserk/tris.md2"
                db[current_monster] = []
                continue
            m = re.match(r'frames\s+(\d+)-(\d+)', line)
            if m and current_monster:
                db[current_monster].append((int(m.group(1)), int(m.group(2))))
    return db


def _rebuild_md2(data: bytes, keep_indices: list[int]) -> bytes | None:
    hdr = struct.unpack_from(HDR_FMT, data, 0)
    (ident, version, skinwidth, skinheight, framesize,
     num_skins, num_xyz, num_st, num_tris, num_glcmds,
     num_frames, ofs_skins, ofs_st, ofs_tris, ofs_frames,
     ofs_glcmds, ofs_end) = hdr

    if len(keep_indices) == num_frames:
        return None

    st_size = num_st * 4
    tri_size = num_tris * 12
    new_frame_size = len(keep_indices) * framesize
    glcmd_size = num_glcmds * 4
    skin_names_size = num_skins * 64

    new_ofs_st = HDR_SIZE
    new_ofs_tris = new_ofs_st + st_size
    new_ofs_frames = new_ofs_tris + tri_size
    new_ofs_glcmds = new_ofs_frames + new_frame_size
    new_ofs_skins = new_ofs_glcmds + glcmd_size
    new_ofs_end = new_ofs_skins + skin_names_size

    new_hdr = list(hdr)
    new_hdr[10] = len(keep_indices)
    new_hdr[11] = new_ofs_skins
    new_hdr[12] = new_ofs_st
    new_hdr[13] = new_ofs_tris
    new_hdr[14] = new_ofs_frames
    new_hdr[15] = new_ofs_glcmds
    new_hdr[16] = new_ofs_end

    result = bytearray(struct.pack(HDR_FMT, *new_hdr))
    result.extend(data[ofs_st:ofs_st + st_size])
    result.extend(data[ofs_tris:ofs_tris + tri_size])
    for idx in keep_indices:
        src_off = ofs_frames + idx * framesize
        result.extend(data[src_off:src_off + framesize])
    result.extend(data[ofs_glcmds:ofs_glcmds + glcmd_size])
    result.extend(data[ofs_skins:ofs_skins + skin_names_size])
    return bytes(result)


def cook_md2stripped(data: bytes, unused_ranges: list, name: str = "") -> bytes | None:
    prefix = f"  [MD2STRIPPED] {name}: " if name else "  [MD2STRIPPED] "

    if len(data) < HDR_SIZE:
        print(f"{prefix}File too small for header")
        return None

    hdr = struct.unpack_from(HDR_FMT, data, 0)
    ident = hdr[0]
    num_frames = hdr[10]

    if ident != IDALIASHEADER:
        print(f"{prefix}Not a regular MD2 (ident=0x{ident:08X})")
        return None

    remove = [False] * num_frames
    for us, ue in unused_ranges:
        for i in range(us, ue + 1):
            if i < num_frames:
                remove[i] = True

    keep_indices = [i for i in range(num_frames) if not remove[i]]

    if len(keep_indices) == num_frames:
        print(f"{prefix}No unused frames, skipping")
        return None

    return _rebuild_md2(data, keep_indices)


def cmd_cook_md2stripped(args: list[str]):
    import glob

    staging = config.cfg.ASSETS_DIR
    db = _load_unused_db()
    if not db:
        print("[MD2STRIPPED] No unused frame data found (unused_md2frames.txt missing)")
        return

    pattern = str(staging / "**" / "*.md2")
    files = sorted(glob.glob(pattern, recursive=True))

    total_orig = 0
    total_stripped = 0
    total_count = 0
    skipped_count = 0

    for src_path in files:
        rel = os.path.relpath(src_path, str(staging))  # e.g. "models/monsters/berserk/tris.md2"
        # DB key is like "berserk/tris.md2" — extract the tail
        rel_tail = rel
        for pfx in ["models/monsters/", "models/objects/", "models/weapons/", "players/"]:
            if rel.startswith(pfx):
                rel_tail = rel[len(pfx):]
                break
        unused_ranges = db.get(rel_tail)
        if not unused_ranges:
            continue

        with open(src_path, 'rb') as f:
            data = f.read()

        orig_size = len(data)
        result = cook_md2stripped(data, unused_ranges, name=rel)

        if result is None:
            skipped_count += 1
            continue

        with open(src_path, 'wb') as f:
            f.write(result)

        total_orig += orig_size
        total_stripped += len(result)
        total_count += 1
        print(report.conv_line(rel, "MD2", orig_size, "MD2STRIPPED", len(result)))

    print(f"[MD2STRIPPED] Done. {total_count} stripped{', '+str(skipped_count)+' skipped' if skipped_count else ''}.")
    if total_count > 0:
        print(f"  {report.conv_summary('MD2', 'MD2STRIPPED', total_orig, total_stripped, total_count)}")


def main():
    force = "--force" in sys.argv
    src = None
    dst = None
    for a in sys.argv[1:]:
        if a == "--force":
            continue
        if src is None:
            src = a
        elif dst is None:
            dst = a

    if not src or not dst:
        print(f"Usage: {sys.argv[0]} [--force] <input.md2> <output.md2>")
        sys.exit(1)

    with open(src, 'rb') as f:
        data = f.read()

    result = cook_md2lite(data, force=force)
    if result is None:
        print("No output written.")
        sys.exit(1)

    with open(dst, 'wb') as f:
        f.write(result)

    orig = len(data)
    new = len(result)
    print(f"{src}: {orig} bytes -> {dst}: {new} bytes (saves {orig-new} bytes, {(orig-new)/orig*100:.1f}%)")


if __name__ == "__main__":
    main()
