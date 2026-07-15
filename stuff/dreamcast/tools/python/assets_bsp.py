"""
Makroncast BSP Analysis Tool (assets_bsp.py)
Provides BSP parsing, inspection, and lightmap extraction utilities.

Usage:
  python3 assets_bsp.py --info input.bsp              Show BSP statistics
  python3 assets_bsp.py --extract input.bsp            Extract lightmaps
  python3 assets_bsp.py --dump-extents input.bsp       Dump per-face extents
"""

import argparse
import os
import struct
import sys
from math import ceil, floor
from pathlib import Path


# ── Path resolution ──────────────────────────────────────────────────

def resolve_bsp_path(name: str) -> str:
    """Resolve a short map name to a .bsp file path."""
    if os.path.exists(name):
        return name
    script_dir = Path(__file__).resolve().parent
    project_root = script_dir.parent.parent.parent.parent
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
LUMP_LIGHTING = 7
LUMP_FACES = 6
LUMP_TEXINFO = 5
LUMP_VERTEXES = 2
LUMP_EDGES = 11
LUMP_SURFEDGES = 12

SIZE_BSP_HEADER = 160
SIZE_FACE = 20
SIZE_TEXINFO = 76
SIZE_VERTEX = 12
SIZE_EDGE = 4

IBSP_MAGIC = 0x50534249
BSP_VERSION = 38
MAXLIGHTMAPS = 4
IMPASSIVE_STYLE = 255

SURF_DRAWSKY = 0x4
SURF_DRAWTURB = 0x8
SURF_TRANS33 = 0x10
SURF_TRANS66 = 0x20
SURF_NODRAW = 0x80

SKIP_FLAGS = SURF_DRAWSKY | SURF_DRAWTURB | SURF_TRANS33 | SURF_TRANS66 | SURF_NODRAW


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
    off = idx * SIZE_FACE
    return struct.unpack('<Hhihh4Bi', raw[off : off + SIZE_FACE])


def calc_lightmap_size(data, lumps, face):
    """Calculate smax, tmax for a face using UV projection onto texinfo axes."""
    _, _, firstedge, numedges, texinfo_idx, *_, lightofs = face
    if lightofs < 0:
        return 0, 0
    ti_off = lumps[LUMP_TEXINFO]['fileofs'] + texinfo_idx * SIZE_TEXINFO
    ux, uy, uz, uo, vx, vy, vz, vo = struct.unpack('<8f', data[ti_off : ti_off + 32])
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
        vert_idx = v0 if se_idx >= 0 else v1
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


def get_texinfo_flags(data, lumps, texinfo_idx):
    """Read texinfo flags for a face."""
    off = lumps[LUMP_TEXINFO]['fileofs'] + texinfo_idx * SIZE_TEXINFO
    return struct.unpack('<i', data[off + 32 : off + 36])[0]


# ── CLI ───────────────────────────────────────────────────────────────

def cmd_info(args):
    """Show BSP statistics (--info)."""
    parser = argparse.ArgumentParser(description='Show BSP info')
    parser.add_argument('--input', '-i', required=True, help='Input .bsp file')
    parsed = parser.parse_args(args)
    input_path = resolve_bsp_path(parsed.input)
    if not os.path.exists(input_path):
        print(f"Error: {input_path} not found")
        return
    lumps, faces_raw, lighting_raw, data = read_bsp(input_path)
    num_faces = len(faces_raw) // SIZE_FACE
    light_size = lumps[LUMP_LIGHTING]['filelen']
    total_size = lumps[LUMP_LIGHTING]['fileofs'] + light_size
    pct = light_size * 100.0 / total_size if total_size > 0 else 0
    print(f"File:            {input_path}")
    print(f"Faces:           {num_faces}")
    print(f"LUMP_LIGHTING:   {light_size:,} bytes ({pct:.0f}% of file)")


def cmd_extract_lightmap(args):
    """Extract lightmaps to a subfolder."""
    parser = argparse.ArgumentParser(description='Extract BSP lightmaps')
    parser.add_argument('--input', '-i', required=True, help='Input .bsp file')
    parser.add_argument('--output', '-o', default='lightmaps',
                        help='Output directory (default: lightmaps)')
    parsed = parser.parse_args(args)
    input_path = resolve_bsp_path(parsed.input)
    if not os.path.exists(input_path):
        print(f"Error: {input_path} not found")
        return
    lumps, faces_raw, lighting_raw, data = read_bsp(input_path)
    num_faces = len(faces_raw) // SIZE_FACE
    mapname = os.path.splitext(os.path.basename(input_path))[0]
    out_dir = os.path.join(parsed.output, mapname)
    os.makedirs(out_dir, exist_ok=True)
    raw_path = os.path.join(out_dir, 'lightmap.raw')
    with open(raw_path, 'wb') as f:
        f.write(lighting_raw)
    print(f"  Extracted {len(lighting_raw)} bytes to {raw_path}")
    info_path = os.path.join(out_dir, 'faces.txt')
    with open(info_path, 'w') as f:
        f.write(f"# BSP: {input_path}\n# MAP: {mapname}\n")
        f.write(f"# LUMP_LIGHTING: {len(lighting_raw)} bytes\n")
        f.write(f"# FACES: {num_faces}\n")
        for face_idx in range(num_faces):
            fp = parse_face(faces_raw, face_idx)
            s = ",".join(str(x) for x in [fp[5], fp[6], fp[7], fp[8]])
            smax, tmax = calc_lightmap_size(data, lumps, fp)
            f.write(f"{face_idx}\t{fp[9]}\t{fp[4]}\t{s}\t{smax}\t{tmax}\n")
    print(f"  Face info -> {info_path}")


def cmd_dump_extents(args):
    """Dump per-face smax/tmax for diffing against the engine."""
    parser = argparse.ArgumentParser(description='Dump per-face lightmap extents')
    parser.add_argument('--input', '-i', required=True, help='Input .bsp file')
    parser.add_argument('--output', '-o', default=None,
                        help='Output file (default: <name>_extents.txt)')
    parsed = parser.parse_args(args)
    input_path = resolve_bsp_path(parsed.input)
    if not os.path.exists(input_path):
        print(f"Error: {input_path} not found")
        return
    output_path = parsed.output
    if not output_path:
        base, _ = os.path.splitext(input_path)
        output_path = base + '_extents.txt'
    lumps, faces_raw, _, data = read_bsp(input_path)
    num_faces = len(faces_raw) // SIZE_FACE
    written = skipped = 0
    with open(output_path, 'w') as f:
        f.write(f"# BSP: {input_path}\n# FACES: {num_faces}\n")
        f.write("# face_idx\tlightofs\ttexinfo\tsmax\ttmax\n")
        for face_idx in range(num_faces):
            fp = parse_face(faces_raw, face_idx)
            texinfo, styles, lightofs = fp[4], fp[5:9], fp[9]
            if get_texinfo_flags(data, lumps, texinfo) & SKIP_FLAGS:
                skipped += 1; continue
            if lightofs < 0 or styles[0] == IMPASSIVE_STYLE:
                skipped += 1; continue
            smax, tmax = calc_lightmap_size(data, lumps, fp)
            f.write(f"{face_idx}\t{lightofs}\t{texinfo}\t{smax}\t{tmax}\n")
            written += 1
    print(f"  Dumped {written} faces, {skipped} skipped -> {output_path}")


def rebuild_bsplite(orig_data, lumps):
    """Reconstruct a BSP with LUMP_LIGHTING emptied (filelen=0)."""
    result = bytearray()
    result.extend(orig_data[:SIZE_BSP_HEADER])

    for lump_idx in range(HEADER_LUMPS):
        if lump_idx == LUMP_LIGHTING:
            lumps[LUMP_LIGHTING]['fileofs'] = 0
            lumps[LUMP_LIGHTING]['filelen'] = 0
            continue
        lump_data = orig_data[lumps[lump_idx]['fileofs'] :
                              lumps[lump_idx]['fileofs'] + lumps[lump_idx]['filelen']]
        lumps[lump_idx]['fileofs'] = len(result)
        result.extend(lump_data)

    for i in range(HEADER_LUMPS):
        struct.pack_into('<ii', result, 8 + i * 8,
                         lumps[i]['fileofs'], lumps[i]['filelen'])
    return result


def cmd_bsplite(args):
    """Generate .bsplite + .light from .bsp files.
    
    If --input is given, process that single file.
    If --dir is given, process all .bsp in that directory.
    If neither, process all .bsp in ASSETS_DIR/maps/.
    """
    parser = argparse.ArgumentParser(description='Generate BSPLite + .light')
    parser.add_argument('--input', '-i', default=None, help='Input .bsp file')
    parser.add_argument('--dir', default=None, help='Directory with .bsp files')
    parser.add_argument('--output-dir', '-o', default=None,
                        help='Output directory (default: same as input/dir)')
    parsed = parser.parse_args(args)

    total_maps = 0
    total_light = 0
    total_bsplite = 0
    total_saved = 0

    def accum(path, outd):
        nonlocal total_maps, total_light, total_bsplite, total_saved
        r = _process_bsplite(path, outd)
        if r:
            total_maps += 1
            total_light += r[0]
            total_bsplite += r[1]
            total_saved += r[2]

    if parsed.input:
        accum(parsed.input, parsed.output_dir)
    elif parsed.dir:
        for entry in sorted(os.listdir(parsed.dir)):
            if entry.lower().endswith('.bsp'):
                accum(os.path.join(parsed.dir, entry), parsed.output_dir)
    else:
        maps_dir = Path(__file__).resolve().parent.parent.parent.parent.parent / "gamedata" / "assets" / "maps"
        if maps_dir.is_dir():
            for entry in sorted(os.listdir(str(maps_dir))):
                if entry.lower().endswith('.bsp'):
                    accum(str(maps_dir / entry), None)
        else:
            print("Error: no input file specified and default maps dir not found.")
            print("  Use: python3 assets_bsp.py --bsplite -i input.bsp")
            return

    if total_maps > 1:
        orig_total = total_bsplite + total_saved
        pct = total_saved * 100.0 / orig_total if orig_total > 0 else 0
        print(f"\n  Total: {total_maps} maps, "
              f"{total_light / 1048576:.1f} MB of lightmaps extracted, "
              f"{total_saved / 1048576:.1f} MB saved ({pct:.0f}%)")


def _process_bsplite(input_path, output_dir):
    """Process a single .bsp file: generate .bsplite + .light.
    Returns (light_size, bsplite_size, saved) or None if skipped.
    """
    input_path = resolve_bsp_path(input_path)
    if not os.path.exists(input_path):
        print(f"  SKIP: {input_path} not found")
        return None
    if not input_path.lower().endswith('.bsp'):
        print(f"  SKIP: {input_path} is not a .bsp file")
        return None

    base_no_ext, _ = os.path.splitext(input_path)
    out_dir = output_dir or os.path.dirname(input_path)
    mapname = os.path.basename(base_no_ext)

    lumps, _, lighting_raw, data = read_bsp(input_path)
    os.makedirs(out_dir, exist_ok=True)

    # Write .light (raw copy of LUMP_LIGHTING)
    light_size = len(lighting_raw)
    light_path = os.path.join(out_dir, mapname + '.light')
    with open(light_path, 'wb') as f:
        f.write(lighting_raw)
    print(f"  {mapname}: {light_size:,} bytes of light -> {mapname}.light")

    # Write .bsplite (BSP with LUMP_LIGHTING emptied)
    bsplite_data = rebuild_bsplite(data, lumps)
    bsplite_path = os.path.join(out_dir, mapname + '.bsplite')
    with open(bsplite_path, 'wb') as f:
        f.write(bsplite_data)
    print(f"         {len(bsplite_data):,} bytes total -> {mapname}.bsplite (without light)")

    return (light_size, len(bsplite_data), light_size)


def cmd_cook_bsp(args):
    """Entry point for 'mkdc cook --bsp'."""
    if not args:
        print("Usage: python3 assets_bsp.py --info|--extract|--dump-extents|--bsplite -i input.bsp")
        return
    if args[0] == '--info':
        cmd_info(args[1:])
    elif args[0] == '--extract':
        cmd_extract_lightmap(args[1:])
    elif args[0] == '--dump-extents':
        cmd_dump_extents(args[1:])
    elif args[0] == '--bsplite':
        cmd_bsplite(args[1:])
    else:
        print(f"Unknown command: {args[0]}")
        print("Usage: python3 assets_bsp.py --info|--extract|--dump-extents|--bsplite -i input.bsp")


if __name__ == '__main__':
    cmd_cook_bsp(sys.argv[1:])
