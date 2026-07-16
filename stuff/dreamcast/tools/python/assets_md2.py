"""MD2 model tools: MD2 Lite frame reduction.

Usage:
    python assets_md2.py input.md2 output.md2

Or via mkdc:
    mkdc cook --md2lite
"""

import struct
import os
import sys
import re
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import config

IDMD2LITE_HEADER = 0x324C4449  # "IDL2"
IDALIASHEADER    = 0x32504449  # "IDP2"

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

    # Read frame names for grouping
    frame_names = []
    for i in range(num_frames):
        off = ofs_frames + i * framesize + 24  # scale(12) + translate(12)
        name = data[off:off+16].split(b'\x00')[0].decode('ascii', errors='replace')
        frame_names.append(name)

    # Group frames by prefix
    groups = _group_frames(frame_names)

    # Decide which frames to keep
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

    # Calculate new layout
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

    # Build header
    new_hdr = list(hdr)
    new_hdr[0] = IDMD2LITE_HEADER  # ident
    new_hdr[10] = len(keep_indices)  # num_frames
    new_hdr[11] = new_ofs_skins
    new_hdr[12] = new_ofs_st
    new_hdr[13] = new_ofs_tris
    new_hdr[14] = new_ofs_frames
    new_hdr[15] = new_ofs_glcmds
    new_hdr[16] = new_ofs_end  # ofs_end

    # Write header
    result = bytearray(struct.pack(HDR_FMT, *new_hdr))

    # Copy ST vertices (unchanged)
    result.extend(data[ofs_st:ofs_st + st_size])

    # Copy triangles (unchanged)
    result.extend(data[ofs_tris:ofs_tris + tri_size])

    # Copy kept frames (re-indexed)
    for new_idx, old_idx in enumerate(keep_indices):
        src_off = ofs_frames + old_idx * framesize
        result.extend(data[src_off:src_off + framesize])

    # Copy GL commands (unchanged)
    result.extend(data[ofs_glcmds:ofs_glcmds + glcmd_size])

    # Copy skin names (unchanged)
    result.extend(data[ofs_skins:ofs_skins + skin_names_size])

    return bytes(result)


def cmd_cook_md2lite(args: list[str]):
    import glob

    force = "--force" in args
    is_remove = "--remove" in args
    staging = config.ASSETS_DIR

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
    errors = []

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

        savings = orig_size - len(result)
        pct = (savings / orig_size) * 100
        total_orig += orig_size
        total_lite += len(result)
        total_count += 1
        print(f"  [MD2LITE] {rel} -> {os.path.basename(dst_path)}: {orig_size/1024:.1f}K -> {len(result)/1024:.1f}K (saves {savings/1024:.1f}K, {pct:.1f}%)")

    print(f"[MD2LITE] Done. {total_count} converted{', '+str(skipped_count)+' skipped' if skipped_count else ''}.")
    if total_count > 0:
        print(f"  Total: {total_orig/1024:.1f}K -> {total_lite/1024:.1f}K (saves {(total_orig-total_lite)/1024:.1f}K, {(total_orig-total_lite)/total_orig*100:.1f}%)")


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
