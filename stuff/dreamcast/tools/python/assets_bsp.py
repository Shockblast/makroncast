"""
Makroncast BSP Lightmap Slimming Tool (Operación "Pig BSP")
Generates .xbsp files with downsampled lightmaps from .bsp files.

Usage:
  python3 assets_bsp.py input.bsp -o output.xbsp          # single file
  python3 assets_bsp.py input.bsp --dry-run               # stats only
  python3 assets_bsp.py --dir staging/maps/                # batch directory
  python3 assets_bsp.py --info input.bsp                   # show BSP info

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

# ── Path resolution ──────────────────────────────────────────────────

def resolve_bsp_path(name: str) -> str:
    """Resolve a short map name to a .bsp file path.
    
    Tries, in order:
      1. name as-is (if it exists)
      2. ASSETS_DIR/maps/name (with .bsp extension if needed)
    
    Returns the resolved path or the original name if nothing found.
    """
    if os.path.exists(name):
        return name

    # Compute project root from this script's location
    # assets_bsp.py is at: project_root / stuff / dreamcast / tools / python /
    script_dir = Path(__file__).resolve().parent
    project_root = script_dir.parent.parent.parent.parent  # 4 levels up
    maps_dir = project_root / "gamedata" / "assets" / "maps"

    if maps_dir.is_dir():
        base = os.path.basename(name)
        if not base.lower().endswith('.bsp'):
            base += '.bsp'
        candidate = str(maps_dir / base)
        if os.path.exists(candidate):
            return candidate

    return name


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

def nearest_downsample(rgb24_data, src_w, src_h, factor=2):
    """Downsample RGB24 lightmap by factor using nearest-neighbor (first pixel of each block).
    
    Matches exactly the stride algorithm in the engine (ty / lm_scale, tx / lm_scale).
    """
    dst_w = (src_w + factor - 1) // factor
    dst_h = (src_h + factor - 1) // factor
    result = bytearray(dst_w * dst_h * 3)

    for dy in range(dst_h):
        for dx in range(dst_w):
            iy = dy * factor
            ix = dx * factor
            if iy >= src_h or ix >= src_w:
                continue
            src_i = (iy * src_w + ix) * 3
            o = (dy * dst_w + dx) * 3
            result[o]     = rgb24_data[src_i]
            result[o + 1] = rgb24_data[src_i + 1]
            result[o + 2] = rgb24_data[src_i + 2]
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

    # Pre-read texinfo flags for all faces (used to skip sky/warp/trans)
    texinfo_flags_cache = {}
    def get_texinfo_flags(ti):
        if ti not in texinfo_flags_cache:
            off = lumps[LUMP_TEXINFO]['fileofs'] + ti * SIZE_TEXINFO
            texinfo_flags_cache[ti] = struct.unpack('<i', data[off + 32 : off + 36])[0]
        return texinfo_flags_cache[ti]

    # First pass: group faces by unique lightofs
    # key = lightofs, value = list of face indices
    lightofs_groups = {}

    for face_idx in range(num_faces):
        f = parse_face(faces_raw, face_idx)
        texinfo, styles, lightofs = f[4], f[5:9], f[9]

        # Check texinfo flags
        if get_texinfo_flags(texinfo) & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW):
            continue
        if lightofs < 0 or styles[0] == IMPASSIVE_STYLE:
            continue

        lightofs_groups.setdefault(lightofs, []).append(face_idx)

    # Determine next offset per unique lightofs (actual data bounds)
    unique_lightofs = sorted(lightofs_groups.keys())
    next_lo = {}
    for i, lo in enumerate(unique_lightofs):
        next_lo[lo] = unique_lightofs[i + 1] if i + 1 < len(unique_lightofs) else lumps[LUMP_LIGHTING]['filelen']

    total_original = 0
    total_new = 0
    processed_faces = 0
    skipped_faces = 0
    max_dimen = 0

    new_lighting = bytearray()
    new_lightofs_map = [-1] * num_faces  # default: skipped

    # Process each unique lightofs ONCE
    for lightofs, members in lightofs_groups.items():
        # Collect geometry for all faces in the group. All must have
        # exactly the same smax/tmax, otherwise engine stride won't match.
        smax = None
        tmax = None
        styles = None
        all_match = True
        for idx in members:
            f = parse_face(faces_raw, idx)
            s, t = calc_lightmap_size(data, lumps, f)
            if smax is None:
                smax, tmax = s, t
                styles = f[5:9]
            elif s != smax or t != tmax:
                all_match = False
                break

        if not all_match:
            skipped_faces += len(members)
            continue

        geo_per_style = smax * tmax * 3

        if geo_per_style < 3:
            skipped_faces += len(members)
            continue

        # Count active styles
        num_styles = 0
        for s in styles:
            if s == IMPASSIVE_STYLE:
                break
            num_styles += 1
        if num_styles == 0:
            num_styles = 1

        # Verify actual data size matches geometry
        total_available = next_lo.get(lightofs, lumps[LUMP_LIGHTING]['filelen']) - lightofs
        total_expected = geo_per_style * num_styles

        if total_available != total_expected:
            skipped_faces += len(members)
            continue

        if smax > max_dimen:
            max_dimen = smax
        if tmax > max_dimen:
            max_dimen = tmax

        # Process all styles for this unique lightofs
        new_offset = len(new_lighting)

        for style_idx in range(num_styles):
            old_off = lightofs + style_idx * geo_per_style
            old_lm = lighting_raw[old_off : old_off + geo_per_style]
            new_lm = nearest_downsample(old_lm, smax, tmax, factor)

            new_lighting.extend(new_lm)
            total_original += geo_per_style
            total_new += len(new_lm)

        # All faces in this group point to the same new data
        for idx in members:
            new_lightofs_map[idx] = new_offset

        processed_faces += len(members)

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
    """Entry point for 'mkdc cook --bsp' and 'assets_bsp.py' standalone."""
    if args and args[0] == '--extract':
        cmd_extract_lightmap(args[1:])
        return

    if args and args[0] == '--dump-extents':
        cmd_dump_extents(args[1:])
        return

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

    # Resolve paths: accept short map names (resolve to ASSETS_DIR/maps/)
    if parsed.input:
        parsed.input = resolve_bsp_path(parsed.input)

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


def cmd_extract_lightmap(args):
    """Extract the lightmap data from a .bsp file to a subfolder.

    Usage: python3 assets_bsp.py --extract input.bsp [--output dir]
    
    Creates: <dir>/<mapname>/lightmap.raw (raw RGB24 data)
             <dir>/<mapname>/faces.txt (face offset + size info)
    """
    parser = argparse.ArgumentParser(description='Extract BSP lightmaps')
    parser.add_argument('--input', '-i', required=True, help='Input .bsp file')
    parser.add_argument('--output', '-o', default='lightmaps',
                        help='Output directory (default: lightmaps)')

    parsed = parser.parse_args(args)
    input_path = parsed.input
    out_base = parsed.output

    if not os.path.exists(input_path):
        print(f"Error: {input_path} not found")
        return

    lumps, faces_raw, lighting_raw, data = read_bsp(input_path)
    num_faces = len(faces_raw) // SIZE_FACE
    mapname = os.path.splitext(os.path.basename(input_path))[0]
    out_dir = os.path.join(out_base, mapname)
    os.makedirs(out_dir, exist_ok=True)

    raw_path = os.path.join(out_dir, 'lightmap.raw')
    with open(raw_path, 'wb') as f:
        f.write(lighting_raw)
    print(f"  Extracted {len(lighting_raw)} bytes of lightmap data to {raw_path}")

    info_path = os.path.join(out_dir, 'faces.txt')
    with open(info_path, 'w') as f:
        f.write(f"# BSP: {input_path}\n")
        f.write(f"# MAP: {mapname}\n")
        f.write(f"# LUMP_LIGHTING: {len(lighting_raw)} bytes\n")
        f.write(f"# FACES: {num_faces}\n")
        f.write("# face_idx\tlightofs\ttexinfo\tstyles\tsmax\ttmax\tcolor_bytes\n")
        f.write("#" + "-" * 70 + "\n")

        for face_idx in range(num_faces):
            f_parsed = parse_face(faces_raw, face_idx)
            texinfo = f_parsed[4]
            styles = [f_parsed[5], f_parsed[6], f_parsed[7], f_parsed[8]]
            lightofs = f_parsed[9]
            smax, tmax = calc_lightmap_size(data, lumps, f_parsed)
            num_styles = sum(1 for s in styles if s != 255) or 1
            color_bytes = smax * tmax * 3 * num_styles
            styles_str = ",".join(str(s) for s in styles)
            f.write(f"{face_idx}\t{lightofs}\t{texinfo}\t"
                    f"{styles_str}\t{smax}\t{tmax}\t{color_bytes}\n")

    print(f"  Face info written to {info_path}")
    print(f"  Total faces: {num_faces}")


def cmd_dump_extents(args):
    """Dump per-face smax/tmax/lightofs to a plain text file, for cross-
    referencing against an equivalent dump taken from the C engine at
    BSP load time (e.g. from Mod_LoadFaces / CalcSurfaceExtents).

    Purpose: the factor-1 stride test can look correct even if Python's
    calc_lightmap_size() diverges from the engine's runtime extents
    calculation, because a full-size buffer masks small indexing errors.
    This dump exists to catch that divergence directly, face by face,
    rather than inferring it from visual symptoms in factor-2 output.

    Usage: python3 assets_bsp.py --dump-extents input.bsp [--output file.txt]

    Output format (tab-separated, one line per face with a lightmap):
      face_idx  lightofs  texinfo  smax  tmax

    Faces with no lightmap (lightofs < 0, or a lightmap-less surface
    flag such as sky/warp/trans/nodraw) are omitted, matching the same
    skip logic used by the group formation in process_lightmaps(), so
    the two dumps line up 1:1 against the same set of faces.
    """
    parser = argparse.ArgumentParser(description='Dump per-face lightmap extents for diffing against the engine')
    parser.add_argument('--input', '-i', required=True, help='Input .bsp file')
    parser.add_argument('--output', '-o', default=None,
                        help='Output text file (default: <mapname>_extents.txt next to input)')

    parsed = parser.parse_args(args)
    input_path = resolve_bsp_path(parsed.input)

    if not os.path.exists(input_path):
        print(f"Error: {input_path} not found")
        return
    if input_path.lower().endswith('.xbsp'):
        print("Error: run --dump-extents on the original .bsp, not a generated .xbsp")
        return

    output_path = parsed.output
    if not output_path:
        base, _ = os.path.splitext(input_path)
        output_path = base + '_extents.txt'

    lumps, faces_raw, lighting_raw, data = read_bsp(input_path)
    num_faces = len(faces_raw) // SIZE_FACE

    texinfo_flags_cache = {}

    def get_texinfo_flags(ti):
        if ti not in texinfo_flags_cache:
            off = lumps[LUMP_TEXINFO]['fileofs'] + ti * SIZE_TEXINFO
            texinfo_flags_cache[ti] = struct.unpack('<i', data[off + 32 : off + 36])[0]
        return texinfo_flags_cache[ti]

    written = 0
    skipped = 0

    with open(output_path, 'w') as f:
        f.write(f"# BSP: {input_path}\n")
        f.write(f"# FACES: {num_faces}\n")
        f.write("# face_idx\tlightofs\ttexinfo\tsmax\ttmax\n")
        f.write("#" + "-" * 60 + "\n")

        for face_idx in range(num_faces):
            fparsed = parse_face(faces_raw, face_idx)
            texinfo, styles, lightofs = fparsed[4], fparsed[5:9], fparsed[9]

            if get_texinfo_flags(texinfo) & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW):
                skipped += 1
                continue
            if lightofs < 0 or styles[0] == IMPASSIVE_STYLE:
                skipped += 1
                continue

            smax, tmax = calc_lightmap_size(data, lumps, fparsed)
            f.write(f"{face_idx}\t{lightofs}\t{texinfo}\t{smax}\t{tmax}\n")
            written += 1

    print(f"  Extents dumped: {written} faces written, {skipped} skipped -> {output_path}")
    print(f"  Cross-reference against an equivalent engine-side dump (same columns,")
    print(f"  same skip rules) taken while loading the same .bsp, then diff.")


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--dump-extents':
        cmd_dump_extents(sys.argv[2:])
    else:
        cmd_cook_bsp(sys.argv[1:])