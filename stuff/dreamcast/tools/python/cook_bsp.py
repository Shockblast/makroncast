"""
Makroncast BSP Lightmap Slimming Tool (Operación "Pig BSP")
Generates .xbsp files with downsampled lightmaps from .bsp files.

Usage:
  python3 cook_bsp.py input.bsp -o output.xbsp          # single file
  python3 cook_bsp.py input.bsp --dry-run               # stats only
  python3 cook_bsp.py --dir staging/maps/                # batch directory
  python3 cook_bsp.py --info input.bsp                   # show BSP info

The .xbsp output is a fully valid IBSP v38 BSP file with:
  - LUMP_LIGHTING: lightmaps downsampled by factor (default 2)
  - LUMP_FACES: lightofs updated to point to the new smaller data
  - All other lumps: unchanged
"""

import argparse
import os
import struct
import sys
from math import ceil, floor
from pathlib import Path


# ── BSP Format Constants ──────────────────────────────────────────────

HEADER_LUMPS = 19

LUMP_ENTITIES = 0
LUMP_PLANES = 1
LUMP_VERTEXES = 2
LUMP_VISIBILITY = 3
LUMP_NODES = 4
LUMP_TEXINFO = 5
LUMP_FACES = 6
LUMP_LIGHTING = 7
LUMP_LEAFS = 8
LUMP_LEAFFACES = 9
LUMP_LEAFBRUSHES = 10
LUMP_EDGES = 11
LUMP_SURFEDGES = 12
LUMP_MODELS = 13
LUMP_BRUSHES = 14
LUMP_BRUSHSIDES = 15
LUMP_POP = 16
LUMP_AREAS = 17
LUMP_AREAPORTALS = 18

# Struct sizes (confirmed by BSP.spec.md and yquake2/files.h)
SIZE_BSP_HEADER = 160       # 8 + 19 * 8
SIZE_LUMP = 8               # int fileofs + int filelen
SIZE_FACE = 20              # dface_t: Hhihh4Bi = 2+2+4+2+2+4+4 = 20
SIZE_TEXINFO = 76           # bsp_texinfo: 8 floats + 2 u32 + 32 chars + u32
SIZE_VERTEX = 12            # point3f: 3 floats
SIZE_EDGE = 4               # dedge_t: 2 ushort
SIZE_PLANE = 20             # dplane_t: 3 floats + float + u32
SIZE_NODE = 28              # dnode_t
SIZE_LEAF = 28              # dleaf_t

IBSP_MAGIC = 0x50534249     # "IBSP" little-endian
BSP_VERSION = 38
MAXLIGHTMAPS = 4
IMPASSIVE_STYLE = 255       # style 255 = no lightmap

# Surface flags
SURF_DRAWSKY = 0x4
SURF_DRAWTURB = 0x8
SURF_TRANS33 = 0x10
SURF_TRANS66 = 0x20
SURF_NODRAW = 0x80


# ── BSP Parsing ───────────────────────────────────────────────────────

def read_bsp(path):
    """Read a BSP file and return (header_lumps, raw_faces, raw_lighting, raw_data)."""
    with open(path, 'rb') as f:
        data = bytearray(f.read())

    if len(data) < SIZE_BSP_HEADER:
        raise ValueError("File too small to be a BSP")

    magic, version = struct.unpack('<ii', data[0:8])
    if magic != IBSP_MAGIC:
        raise ValueError(f"Not a BSP file (magic: {magic:#010x}, expected IBSP)")
    if version != BSP_VERSION:
        raise ValueError(f"Unsupported BSP version {version}, expected {BSP_VERSION}")

    lumps = []
    for i in range(HEADER_LUMPS):
        ofs, sz = struct.unpack('<ii', data[8 + i*8 : 8 + (i+1)*8])
        lumps.append({'fileofs': ofs, 'filelen': sz})

    faces_raw = data[lumps[LUMP_FACES]['fileofs'] : lumps[LUMP_FACES]['fileofs'] + lumps[LUMP_FACES]['filelen']]
    lighting_raw = data[lumps[LUMP_LIGHTING]['fileofs'] : lumps[LUMP_LIGHTING]['fileofs'] + lumps[LUMP_LIGHTING]['filelen']]

    return lumps, faces_raw, lighting_raw, data


def parse_face(raw, idx):
    """Parse a dface_t (20 bytes) from raw bytes at index idx.
    Returns tuple: (planenum, side, firstedge, numedges, texinfo,
                    style0..3, lightofs)"""
    off = idx * SIZE_FACE
    return struct.unpack('<Hhihh4Bi', raw[off : off + SIZE_FACE])


def pack_face(planenum, side, firstedge, numedges, texinfo,
              s0, s1, s2, s3, lightofs):
    """Pack a dface_t back into 20 bytes."""
    return struct.pack('<Hhihh4Bi',
        planenum, side, firstedge, numedges, texinfo,
        s0, s1, s2, s3, lightofs)


def calc_lightmap_size(data, lumps, face):
    """Calculate smax, tmax for a face using UV projection onto texinfo axes.

    Formula from BSP spec (section Lightmap Lump):
      lightmap_w = ceil(max_u / 16) - floor(min_u / 16) + 1
      lightmap_h = ceil(max_v / 16) - floor(min_v / 16) + 1
    """
    _, _, firstedge, numedges, texinfo_idx, *_, lightofs = face

    if lightofs < 0:
        return 0, 0

    # Read texinfo (76 bytes)
    ti_off = lumps[LUMP_TEXINFO]['fileofs'] + texinfo_idx * SIZE_TEXINFO
    # Layout: u_axis(12) + u_off(4) + v_axis(12) + v_off(4) + flags(4) + value(4) + name(32) + next(4)
    ux, uy, uz, uo, vx, vy, vz, vo = struct.unpack('<8f', data[ti_off : ti_off + 32])

    # Read face vertices through surfedges → edges → vertexes
    se_lump = lumps[LUMP_SURFEDGES]
    e_lump  = lumps[LUMP_EDGES]
    v_lump  = lumps[LUMP_VERTEXES]

    min_u = float('inf')
    max_u = float('-inf')
    min_v = float('inf')
    max_v = float('-inf')

    for i in range(numedges):
        se_off = se_lump['fileofs'] + (firstedge + i) * 4
        se_idx = struct.unpack('<i', data[se_off : se_off + 4])[0]

        e_abs = abs(se_idx)
        e_off = e_lump['fileofs'] + e_abs * SIZE_EDGE
        v0, v1 = struct.unpack('<HH', data[e_off : e_off + SIZE_EDGE])
        vert_idx = v0 if se_idx >= 0 else v1  # winding direction

        v_off = v_lump['fileofs'] + vert_idx * SIZE_VERTEX
        vx_, vy_, vz_ = struct.unpack('<fff', data[v_off : v_off + SIZE_VERTEX])

        u = vx_ * ux + vy_ * uy + vz_ * uz + uo
        v = vx_ * vx + vy_ * vy + vz_ * vz + vo

        if u < min_u: min_u = u
        if u > max_u: max_u = u
        if v < min_v: min_v = v
        if v > max_v: max_v = v

    smax = int(ceil(max_u / 16.0) - floor(min_u / 16.0) + 1)
    tmax = int(ceil(max_v / 16.0) - floor(min_v / 16.0) + 1)

    return max(1, smax), max(1, tmax)


# ── Lightmap Processing ───────────────────────────────────────────────

def box_filter_downsample(rgb24_data, src_w, src_h, factor=2):
    """Downsample a 24-bit RGB lightmap by factor using box filter.

    Args:
        rgb24_data: bytes, src_w * src_h * 3 bytes of RGB data
        src_w, src_h: original dimensions
        factor: downsample factor (2 = half resolution)

    Returns:
        bytearray of (ceil(src_w/factor) * ceil(src_h/factor) * 3) bytes
    """
    dst_w = (src_w + factor - 1) // factor
    dst_h = (src_h + factor - 1) // factor

    result = bytearray(dst_w * dst_h * 3)

    for dy in range(dst_h):
        for dx in range(dst_w):
            r, g, b, n = 0, 0, 0, 0
            for sy in range(factor):
                iy = dy * factor + sy
                if iy >= src_h:
                    continue
                for sx in range(factor):
                    ix = dx * factor + sx
                    if ix >= src_w:
                        continue
                    idx = (iy * src_w + ix) * 3
                    r += rgb24_data[idx]
                    g += rgb24_data[idx + 1]
                    b += rgb24_data[idx + 2]
                    n += 1

            if n == 0:
                n = 1

            o = (dy * dst_w + dx) * 3
            result[o]     = r // n
            result[o + 1] = g // n
            result[o + 2] = b // n

    return result


def process_lightmaps(data, lumps, factor=2, info_only=False):
    """Process all face lightmaps in the BSP.

    Args:
        data: raw BSP bytes
        lumps: parsed lump directory
        factor: downsample factor (2 or 4)
        info_only: if True, only count/measure without modifying

    Returns:
        (new_lighting, new_faces, stats_dict) or (None, None, stats_dict) for info_only
    """
    faces_raw = data[lumps[LUMP_FACES]['fileofs'] : lumps[LUMP_FACES]['fileofs'] + lumps[LUMP_FACES]['filelen']]
    lighting_raw = data[lumps[LUMP_LIGHTING]['fileofs'] : lumps[LUMP_LIGHTING]['fileofs'] + lumps[LUMP_LIGHTING]['filelen']]

    num_faces = len(faces_raw) // SIZE_FACE

    total_original = 0
    total_new = 0
    processed_faces = 0
    skipped_faces = 0
    max_dimen = 0

    new_lighting = bytearray()
    new_faces = bytearray()
    new_lightofs_map = []

    for face_idx in range(num_faces):
        f = parse_face(faces_raw, face_idx)
        planenum, side, firstedge, numedges, texinfo = f[0:5]
        styles = f[5:9]
        lightofs = f[9]

        # Check texinfo flags — skip sky, warp, trans, nodraw faces
        ti_off = lumps[LUMP_TEXINFO]['fileofs'] + texinfo * SIZE_TEXINFO
        ti_flags = struct.unpack('<i', data[ti_off + 32 : ti_off + 36])[0]
        if ti_flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW):
            new_lightofs_map.append(-1)
            new_faces += pack_face(*f[0:5], *f[5:9], -1)
            skipped_faces += 1
            continue

        # Skip faces without lightmap data
        if lightofs < 0 or styles[0] == IMPASSIVE_STYLE:
            new_lightofs_map.append(-1)
            new_faces += pack_face(*f[0:5], *f[5:9], -1)
            skipped_faces += 1
            continue

        # Compute smax, tmax from geometry
        smax, tmax = calc_lightmap_size(data, lumps, f)
        geo_per_style = smax * tmax * 3

        if geo_per_style < 3:
            new_lightofs_map.append(-1)
            new_faces += pack_face(*f[0:5], *f[5:9], -1)
            skipped_faces += 1
            continue

        # Count active styles
        num_styles = 0
        for s in styles:
            if s == IMPASSIVE_STYLE:
                break
            num_styles += 1

        if num_styles == 0:
            num_styles = 1

        # Verify enough data exists at this lightofs for all styles.
        # Always use geometry-based size per style — never scale.
        total_needed = geo_per_style * num_styles
        if lightofs + total_needed > len(lighting_raw):
            new_lightofs_map.append(-1)
            new_faces += pack_face(*f[0:5], *f[5:9], -1)
            skipped_faces += 1
            continue

        if smax > max_dimen:
            max_dimen = smax
        if tmax > max_dimen:
            max_dimen = tmax

        smax_dst = (smax + factor - 1) // factor
        tmax_dst = (tmax + factor - 1) // factor

        # First style offset for this face
        new_lightofs_map.append(len(new_lighting))
        processed_faces += 1

        # Process each style
        for style_idx in range(num_styles):
            old_off = lightofs + style_idx * geo_per_style
            old_lm = lighting_raw[old_off : old_off + geo_per_style]
            new_lm = box_filter_downsample(old_lm, smax, tmax, factor)

            new_lighting.extend(new_lm)
            total_original += geo_per_style
            total_new += len(new_lm)

    # Rebuild face array with updated lightofs
    new_faces = bytearray()
    for face_idx in range(num_faces):
        f = parse_face(faces_raw, face_idx)
        new_faces += pack_face(*f[0:5], *f[5:9], new_lightofs_map[face_idx])

    stats = {
        'num_faces': num_faces,
        'processed_faces': processed_faces,
        'skipped_faces': skipped_faces,
        'total_original': total_original,
        'total_new': total_new,
        'max_dimen': max_dimen,
    }

    if info_only:
        return None, None, stats

    return new_lighting, new_faces, stats


# ── BSP Rebuild ───────────────────────────────────────────────────────

def rebuild_bsp(orig_data, lumps, new_faces, new_lighting):
    """Reconstruct a BSP with replaced LUMP_FACES and LUMP_LIGHTING lumps.

    The output BSP is compacted: lumps are written sequentially without
    the holes left by the original (larger) lightmap data.
    """
    result = bytearray()

    # Copy header (will patch lumps at the end)
    result.extend(orig_data[:SIZE_BSP_HEADER])

    modified_lumps = {LUMP_FACES, LUMP_LIGHTING}

    # Copy unmodified lumps in order
    for lump_idx in range(HEADER_LUMPS):
        if lump_idx in modified_lumps:
            continue
        lump_data = orig_data[lumps[lump_idx]['fileofs'] :
                              lumps[lump_idx]['fileofs'] + lumps[lump_idx]['filelen']]
        lumps[lump_idx]['fileofs'] = len(result)
        result.extend(lump_data)

    # Write new FACES lump
    lumps[LUMP_FACES]['fileofs'] = len(result)
    lumps[LUMP_FACES]['filelen'] = len(new_faces)
    result.extend(new_faces)

    # Write new LIGHTING lump
    lumps[LUMP_LIGHTING]['fileofs'] = len(result)
    lumps[LUMP_LIGHTING]['filelen'] = len(new_lighting)
    result.extend(new_lighting)

    # Patch header with updated lump directory
    for i in range(HEADER_LUMPS):
        struct.pack_into('<ii', result, 8 + i * 8,
                         lumps[i]['fileofs'], lumps[i]['filelen'])

    return result


# ── CLI ───────────────────────────────────────────────────────────────

def show_info(lumps, stats):
    """Print BSP statistics."""
    light_pct = 0
    total_size = lumps[LUMP_LIGHTING]['fileofs'] + lumps[LUMP_LIGHTING]['filelen']
    if total_size > 0:
        light_pct = lumps[LUMP_LIGHTING]['filelen'] * 100.0 / total_size

    print(f"Faces:           {stats['num_faces']}")
    print(f"  with lightmap: {stats['processed_faces']}")
    print(f"  skipped:       {stats['skipped_faces']}")
    print(f"Max lightmap dimen: {stats['max_dimen']}×{stats['max_dimen']}")
    print(f"LUMP_LIGHTING:   {lumps[LUMP_LIGHTING]['filelen']:,} bytes ({light_pct:.0f}% of file)")
    if lumps[LUMP_LIGHTING]['filelen'] > 0 and stats['total_new'] > 0:
        old_size = lumps[LUMP_LIGHTING]['filelen']
        new_size = stats['total_new']
        saved = old_size - new_size
        pct = saved * 100.0 / old_size
        print(f"  After factor 2: ~{new_size:,} bytes (saves {pct:.0f}%)")


def cmd_cook_bsp(args):
    """Entry point for 'mkdc cook --xbsp'."""
    parser = argparse.ArgumentParser(description='Makroncast BSP Lightmap Slimming')
    parser.add_argument('--input', '-i', help='Input .bsp file')
    parser.add_argument('--output', '-o', help='Output .xbsp file')
    parser.add_argument('--dir', help='Process all .bsp files in directory')
    parser.add_argument('--factor', '-f', type=int, default=2, choices=[1, 2, 4],
                        help='Downsample factor (1=copy only, default: 2)')
    parser.add_argument('--info', action='store_true',
                        help='Show BSP stats and exit')
    parser.add_argument('--dry-run', '-n', action='store_true',
                        help='Show stats without writing output')
    parser.add_argument('--force', '-F', action='store_true',
                        help='Force rebuild even if .xbsp is newer')
    parser.add_argument('--remove', action='store_true',
                        help='Remove all .xbsp files instead of generating')

    parsed = parser.parse_args(args)

    # --remove mode: delete all .xbsp from directory
    if parsed.remove:
        dir_path = parsed.dir or str(Path.cwd())
        removed = 0
        for entry in os.listdir(dir_path):
            if entry.lower().endswith('.xbsp'):
                os.remove(os.path.join(dir_path, entry))
                removed += 1
        print(f"  Removed {removed} .xbsp files from {dir_path}")
        return

    if parsed.info and parsed.input:
        if parsed.input.lower().endswith('.xbsp'):
            print("Info: .xbsp files are already optimized. Run on the original .bsp instead.")
            return
        lumps, _, _, data = read_bsp(parsed.input)
        _, _, stats = process_lightmaps(data, lumps, parsed.factor, info_only=True)
        show_info(lumps, stats)
        return

    if parsed.dir:
        process_directory(parsed.dir, parsed.factor, parsed.dry_run,
                          parsed.force, True)
        return

    if not parsed.input:
        # Default: process all .bsp in staging maps directory
        try:
            from config import ASSETS_DIR
            default_dir = str(ASSETS_DIR / "maps")
        except Exception:
            print("Error: specify --dir or --input (no config.ASSETS_DIR available)")
            sys.exit(1)

        if not os.path.isdir(default_dir):
            print(f"Error: default maps dir not found: {default_dir}")
            print("  Use --dir to specify a different directory, or --input for a single file.")
            sys.exit(1)

        print(f"  Processing all .bsp files in {default_dir}")
        process_directory(default_dir, parsed.factor, parsed.dry_run,
                          parsed.force, True)
        return

    process_single(parsed.input, parsed.output, parsed.factor,
                   parsed.dry_run, True, parsed.force)


def needs_rebuild(bsp_path, xbsp_path):
    """Check if .xbsp needs to be regenerated."""
    if not os.path.exists(xbsp_path):
        return True
    bsp_mtime = os.path.getmtime(bsp_path)
    xbsp_mtime = os.path.getmtime(xbsp_path)
    return xbsp_mtime < bsp_mtime


def process_single(input_path, output_path, factor=2, dry_run=False, in_place=False, force=False):
    """Process a single BSP file and generate .xbsp."""
    if not os.path.exists(input_path):
        print(f"Error: input file not found: {input_path}")
        return
    if input_path.lower().endswith('.xbsp'):
        print(f"  SKIP: {input_path} is already an .xbsp")
        return

    if in_place and not output_path:
        base, _ = os.path.splitext(input_path)
        output_path = base + '.xbsp'

    if not force and output_path and os.path.exists(output_path) and not needs_rebuild(input_path, output_path):
        print(f"  SKIP: {output_path} is up to date")
        return

    lumps, _, _, data = read_bsp(input_path)

    new_lighting, new_faces, stats = process_lightmaps(data, lumps, factor,
                                                        info_only=dry_run)

    if dry_run:
        show_info(lumps, stats)
        return

    if new_lighting is None:
        print(f"  Error: processing failed for {input_path}")
        return

    original_lighting_size = lumps[LUMP_LIGHTING]['filelen']

    result = rebuild_bsp(data, lumps, new_faces, new_lighting)

    with open(output_path, 'wb') as f:
        f.write(result)

    saved = original_lighting_size - len(new_lighting)
    pct = saved * 100.0 / (original_lighting_size or 1)
    print(f"  {input_path} → {output_path}")
    print(f"    Lightmap: {original_lighting_size:,} → {len(new_lighting):,} bytes ({pct:.0f}% reduction)")
    print(f"    Faces processed: {stats['processed_faces']}/{stats['num_faces']}")


def process_directory(dir_path, factor=2, dry_run=False, force=False, in_place=False):
    """Process all .bsp files in a directory."""
    if not os.path.isdir(dir_path):
        print(f"Error: directory not found: {dir_path}")
        return

    for entry in sorted(os.listdir(dir_path)):
        if not entry.lower().endswith('.bsp'):
            continue

        input_path = os.path.join(dir_path, entry)
        base, _ = os.path.splitext(input_path)
        output_path = base + '.xbsp'

        if not force and output_path and os.path.exists(output_path) and not needs_rebuild(input_path, output_path):
            print(f"  SKIP: {entry} → {base}.xbsp (up to date)")
            continue

        process_single(input_path, output_path, factor, dry_run, in_place, force)


if __name__ == '__main__':
    cmd_cook_bsp(sys.argv[1:])
