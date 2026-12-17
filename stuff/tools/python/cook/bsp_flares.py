import argparse
import os
import struct
import math
from pathlib import Path

import config
from model.paths import get_resolver
from cook.bsp import read_bsp, parse_face, get_texinfo_flags, SIZE_FACE, SIZE_TEXINFO, SIZE_VERTEX, SIZE_EDGE, LUMP_FACES, LUMP_TEXINFO, LUMP_VERTEXES, LUMP_EDGES, LUMP_SURFEDGES, LUMP_LIGHTING
from lib.palette_ref import load_palette

LUMP_PLANES = 1
LUMP_NODES = 4
LUMP_LEAFS = 8

# Global palette, lazily loaded
GLOBAL_PALETTE = None

# ── .flare format (v2) ──
MK_FLARE_MAGIC = b"MCFL"
MK_FLARE_VERSION = 2
FLARE_HEADER_SIZE = 8
FLARE_ENTRY_SIZE = 16

# BSP surface flags
SURF_LIGHT = 0x1
SURF_SLICK = 0x2
SURF_SKY = 0x4
SURF_WARP = 0x8
SURF_TRANS33 = 0x10
SURF_TRANS66 = 0x20
SURF_FLOWING = 0x40
SURF_NODRAW = 0x80

EXCLUDE_FLAGS = SURF_SKY | SURF_WARP | SURF_TRANS33 | SURF_TRANS66 | SURF_FLOWING | SURF_NODRAW


def calculate_face_centroid_and_normal(data, lumps, face):
    """
    Computes the 3D centroid and averaged normal of the vertices of a BSP surface.
    """
    # dface_t: planenum (H), side (h), firstedge (i), numedges (h), texinfo (h),
    # styles[4] (4B), lightofs (i)  -> 20 bytes.
    planenum, side, firstedge, numedges, texinfo_idx, *_, lightofs = face
    se_lump = lumps[LUMP_SURFEDGES]
    e_lump  = lumps[LUMP_EDGES]
    v_lump  = lumps[LUMP_VERTEXES]

    verts = []
    for i in range(numedges):
        se_off = se_lump['fileofs'] + (firstedge + i) * 4
        se_idx = struct.unpack('<i', data[se_off : se_off + 4])[0]
        e_abs = abs(se_idx)
        e_off = e_lump['fileofs'] + e_abs * SIZE_EDGE
        v0, v1 = struct.unpack('<HH', data[e_off : e_off + SIZE_EDGE])
        vert_idx = v0 if se_idx >= 0 else v1
        v_off = v_lump['fileofs'] + vert_idx * SIZE_VERTEX
        vx, vy, vz = struct.unpack('<fff', data[v_off : v_off + SIZE_VERTEX])
        verts.append((vx, vy, vz))

    if not verts:
        return (0.0, 0.0, 0.0), (0.0, 0.0, 1.0)

    # Centroid
    cx = sum(v[0] for v in verts) / len(verts)
    cy = sum(v[1] for v in verts) / len(verts)
    cz = sum(v[2] for v in verts) / len(verts)

    # Face plane normal from LUMP_PLANES (dplane_t: vec3 + dist + type = 20B)
    plane_off = lumps[LUMP_PLANES]['fileofs'] + planenum * 20
    nx, ny, nz, dist = struct.unpack('<ffff', data[plane_off : plane_off + 16])

    # If the face uses the back side of the plane, flip the normal
    if side != 0:
        nx, ny, nz = -nx, -ny, -nz

    return (cx, cy, cz), (nx, ny, nz)


def find_point_cluster(data, lumps, point):
    """
    Walks the BSP node tree to find the PVS cluster of the given point.
    """
    nodes_lump = lumps[LUMP_NODES]
    planes_lump = lumps[LUMP_PLANES]
    leafs_lump = lumps[LUMP_LEAFS]

    # dnode_t = 28B (planenum int, children[2] int, mins[3] short, maxs[3]
    # short, firstface ushort, numfaces ushort)
    SIZE_NODE = 28
    # dleaf_t = 28B (contents int, cluster short, area short, ...)
    SIZE_LEAF = 28

    px, py, pz = point
    node_idx = 0

    while node_idx >= 0:
        off = nodes_lump['fileofs'] + node_idx * SIZE_NODE
        if off + 12 > len(data):
            break
        planenum, firstchild, secondchild = struct.unpack('<iii', data[off : off + 12])
        
        # Read plane
        poff = planes_lump['fileofs'] + planenum * 20
        if poff + 16 > len(data) or len(data[poff : poff + 16]) < 16:
            break
        nx, ny, nz, dist = struct.unpack('<ffff', data[poff : poff + 16])

        # Distance to the plane
        d = px * nx + py * ny + pz * nz - dist
        if d >= 0:
            node_idx = firstchild
        else:
            node_idx = secondchild

    if node_idx < 0:
        # It's a leaf: the cluster is 4 bytes from the start (after the contents int)
        leaf_idx = -node_idx - 1
        loff = leafs_lump['fileofs'] + leaf_idx * SIZE_LEAF
        if loff + 6 <= len(data):
            cluster = struct.unpack('<h', data[loff + 4 : loff + 6])[0]
            return cluster if cluster >= 0 else 0
    return 0


def get_texinfo_detail(data, lumps, texinfo_idx):
    """
    Returns (texture_name, flags, value) from the texinfo.
    """
    off = lumps[LUMP_TEXINFO]['fileofs'] + texinfo_idx * SIZE_TEXINFO
    flags, value = struct.unpack('<ii', data[off + 32 : off + 40])
    tex_name_bytes = data[off + 40 : off + 72]
    tex_name = tex_name_bytes.split(b'\x00')[0].decode('utf-8', errors='ignore').lower()
    return tex_name, flags, value


def compute_lightmap_size(data, lumps, face):
    """
    Computes the lightmap size of a face (smax, tmax) by projecting the
    vertices onto the texinfo vecs, same as Mod_CalcSurfaceExtents in the
    engine. The style 0 lightmap occupies exactly smax*tmax samples.
    """
    planenum, side, firstedge, numedges, texinfo_idx, *_, lightofs = face
    ti_off = lumps[LUMP_TEXINFO]['fileofs'] + texinfo_idx * SIZE_TEXINFO
    vecs = struct.unpack('<8f', data[ti_off : ti_off + 32])

    se_lump = lumps[LUMP_SURFEDGES]
    e_lump = lumps[LUMP_EDGES]
    v_lump = lumps[LUMP_VERTEXES]

    mins = [1e9, 1e9]
    maxs = [-1e9, -1e9]

    for i in range(numedges):
        se_off = se_lump['fileofs'] + (firstedge + i) * 4
        se_idx = struct.unpack('<i', data[se_off : se_off + 4])[0]
        e_abs = abs(se_idx)
        e_off = e_lump['fileofs'] + e_abs * SIZE_EDGE
        v0, v1 = struct.unpack('<HH', data[e_off : e_off + SIZE_EDGE])
        vert_idx = v0 if se_idx >= 0 else v1
        v_off = v_lump['fileofs'] + vert_idx * SIZE_VERTEX
        vx, vy, vz = struct.unpack('<fff', data[v_off : v_off + SIZE_VERTEX])

        for j in range(2):
            val = vx * vecs[j * 4 + 0] + vy * vecs[j * 4 + 1] + vz * vecs[j * 4 + 2] + vecs[j * 4 + 3]
            if val < mins[j]:
                mins[j] = val
            if val > maxs[j]:
                maxs[j] = val

    smax = tmax = 1
    for i in range(2):
        bmin = math.floor(mins[i] / 16)
        bmax = math.ceil(maxs[i] / 16)
        extents = (bmax - bmin) * 16
        if i == 0:
            smax = (extents >> 4) + 1
        else:
            tmax = (extents >> 4) + 1

    return smax, tmax


def sample_lightmap_color(lighting_raw, lightofs, num_samples):
    """
    Returns the average RGB color of the light samples (LUMP_LIGHTING) of a
    face. The lightmap is the illumination actually emitted by the surface,
    so it is the best source for the flare color. Reads exactly
    num_samples (smax*tmax of style 0) to avoid invading the next face's
    lightmap. Returns None if the face has no lightmap (lightofs == -1) or the
    average is too dark.
    """
    if lightofs < 0 or lightofs >= len(lighting_raw):
        return None

    available = (len(lighting_raw) - lightofs) // 3
    n = min(num_samples, available)
    if n <= 0:
        return None

    r_sum = g_sum = b_sum = 0
    for i in range(n):
        off = lightofs + i * 3
        r_sum += lighting_raw[off]
        g_sum += lighting_raw[off + 1]
        b_sum += lighting_raw[off + 2]

    r_avg = int(r_sum / n)
    g_avg = int(g_sum / n)
    b_avg = int(b_sum / n)

    if r_avg + g_avg + b_avg < 30:
        return None

    return (min(255, r_avg), min(255, g_avg), min(255, b_avg))


def dedupe_flares(flares, threshold=16.0):
    """
    Merges co-located flares (the same light emitted by several faces of the
    brush). Keeps the brightest (largest 'value') of each group; the rest are
    discarded to avoid double flares saturating the additive brightness.
    """
    kept = []
    for fl in sorted(flares, key=lambda f: -f['value']):
        dup = False
        for k in kept:
            d2 = sum((a - b) ** 2 for a, b in zip(fl['origin'], k['origin']))
            nd = fl['normal'][0] * k['normal'][0] + fl['normal'][1] * k['normal'][1] + fl['normal'][2] * k['normal'][2]
            if d2 < threshold * threshold and nd > 0.8:
                dup = True
                break
        if not dup:
            kept.append(fl)
    return kept


def sample_texture_average_color(tex_name, staging_dir):
    """
    Tries to find the texture (.wal/.pcx/.png) in staging and get its average RGB color.
    Returns (r, g, b).
    """
    global GLOBAL_PALETTE
    default_color = (255, 240, 200)
    
    maps_base = Path(staging_dir)
    staging_base = maps_base.parent if maps_base.name == 'maps' else maps_base

    if GLOBAL_PALETTE is None:
        colormap_path = staging_base / "pics" / "colormap.pcx"
        if colormap_path.exists():
            GLOBAL_PALETTE = load_palette(str(colormap_path))
        else:
            GLOBAL_PALETTE = [(i, i, i) for i in range(256)]

    possible_paths = [
        staging_base / "textures" / f"{tex_name}.wal",
        staging_base / "textures" / f"{tex_name}.pcx",
        staging_base / "textures" / f"{tex_name}.png",
        staging_base / f"{tex_name}.wal",
        staging_base / f"{tex_name}.pcx"
    ]

    wal_path = None
    for p in possible_paths:
        if p.exists():
            wal_path = p
            break

    if not wal_path or not wal_path.name.endswith('.wal'):
        return default_color

    try:
        with open(wal_path, 'rb') as f:
            wal_data = f.read()
        if len(wal_data) < 100:
            return default_color
        
        width, height, offset0 = struct.unpack('<IIII', wal_data[32:48])[0:4]
        pix_data = wal_data[offset0 : offset0 + width * height]
        if not pix_data:
            return default_color

        r_sum, g_sum, b_sum, count = 0, 0, 0, 0
        for idx_byte in pix_data[::4]:
            r, g, b = GLOBAL_PALETTE[idx_byte]
            if r > 10 or g > 10 or b > 10:
                r_sum += r
                g_sum += g
                b_sum += b
                count += 1

        if count == 0:
            return default_color

        r_avg = int(r_sum / count)
        g_avg = int(g_sum / count)
        b_avg = int(b_sum / count)

        r_avg = min(255, int(r_avg * 1.2))
        g_avg = min(255, int(g_avg * 1.2))
        b_avg = min(255, int(b_avg * 1.2))

        return (r_avg, g_avg, b_avg)

    except Exception:
        return default_color


# ── JSON curation (source of truth) + binary compile ───────────────────
#
# Flow:  BSP --import--> stuff/q2stuff/flares/maps/<map>.json (tracked,
#          ordered, formatted) --compile--> staging maps/<map>.flare (binary)
# No SQLite: the JSON files are the database. Sorted by origin + fixed
# float rounding so diffs are minimal and stable.

import json as _json

FLARE_JSON_VERSION = 1


def analyze_bsp_flares(bsp_path):
    """
    Analyzes a BSP file and returns the deduped flare list (dicts).
    Returns None if the file does not exist. Shared by the legacy
    one-step path and the JSON import path.
    """
    if not os.path.exists(bsp_path):
        print(f"Error: {bsp_path} does not exist.")
        return None

    lumps, faces_raw, lighting_raw, data = read_bsp(bsp_path)

    num_faces = len(faces_raw) // SIZE_FACE
    flares = []

    for face_idx in range(num_faces):
        face = parse_face(faces_raw, face_idx)
        texinfo_idx = face[4]
        lightofs = face[9]

        tex_name, flags, value = get_texinfo_detail(data, lumps, texinfo_idx)

        # Filter criterion: the face must emit light via the SURF_LIGHT flag
        # from the texinfo (the texture-name heuristic produced false
        # positives on faces that do not emit light).
        is_light = (flags & SURF_LIGHT) and value > 0

        if not is_light or (flags & EXCLUDE_FLAGS):
            continue

        # Compute centroid and normal
        (cx, cy, cz), (nx, ny, nz) = calculate_face_centroid_and_normal(data, lumps, face)

        # Offset the origin 2.0 units along the normal to avoid z-fighting with the wall
        ox = cx + nx * 2.0
        oy = cy + ny * 2.0
        oz = cz + nz * 2.0

        # Get the PVS cluster of the offset origin
        cluster = find_point_cluster(data, lumps, (ox, oy, oz))

        # Average color of the texture (fallback) and of the lightmap (preferred:
        # it is the color the surface actually emits). Reads exactly
        # smax*tmax samples to avoid invading another face's lightmap.
        staging_dir = os.path.dirname(bsp_path)
        color_r, color_g, color_b = sample_texture_average_color(tex_name, staging_dir)
        smax, tmax = compute_lightmap_size(data, lumps, face)
        lightmap_color = sample_lightmap_color(lighting_raw, lightofs, smax * tmax)
        if lightmap_color:
            # Scale so the brightness does not saturate with the engine
            # multiplier (r_flare_intens): the intensity comes from the light
            # data, not the texture.
            color_r = min(255, int(lightmap_color[0] * 0.8))
            color_g = min(255, int(lightmap_color[1] * 0.8))
            color_b = min(255, int(lightmap_color[2] * 0.8))

        # Billboard size (mapped from 15 to 30)
        size = 20
        if value > 500: size = 30
        elif value > 300: size = 25

        flares.append({
            'origin': (ox, oy, oz),
            'color': (color_r, color_g, color_b),
            'size': size,
            'normal': (nx, ny, nz),
            'cluster': cluster,
            'value': value,
            # flags = glow/lens texture variant index (sprites/f_flareN,
            # sprites/f_lensN). 0 = default variant; the engine selects
            # variant % loaded count, so future variants need no format change.
            'flags': 0
        })

    # Remove duplicate flares (one light emitted by several faces of the brush)
    return dedupe_flares(flares)


def sort_flares(flares):
    """Deterministic order: by rounded origin, so JSON diffs are stable."""
    return sorted(flares,
                  key=lambda f: (round(f['origin'][0], 2),
                                 round(f['origin'][1], 2),
                                 round(f['origin'][2], 2)))


def _flare_json_entry(fl):
    """Canonical JSON entry: rounded floats, sorted keys on dump."""
    ox, oy, oz = fl['origin']
    nx, ny, nz = fl['normal']
    cr, cg, cb = fl['color']
    return {
        'origin': [round(float(ox), 2), round(float(oy), 2), round(float(oz), 2)],
        'normal': [round(float(nx), 4), round(float(ny), 4), round(float(nz), 4)],
        'color': [int(cr), int(cg), int(cb)],
        'size': int(fl['size']),
        'cluster': int(fl['cluster']),
        # variant == binary flags field (glow/lens texture index)
        'variant': int(fl.get('flags', 0)),
        # light value metadata (drives default size; not in the binary)
        'value': int(fl.get('value', 0)),
    }


def flare_json_dir():
    """Tracked curation dir: stuff/q2stuff/flares/maps/."""
    import config
    d = config.cfg.STUFF_DIR / "q2stuff" / "flares" / "maps"
    d.mkdir(parents=True, exist_ok=True)
    return d


def write_flare_json(mapname, flares):
    """Writes the curated JSON (ordered, indent=2, trailing newline)."""
    doc = {
        'map': mapname,
        'version': FLARE_JSON_VERSION,
        'count': len(flares),
        'flares': [_flare_json_entry(fl) for fl in sort_flares(flares)],
    }
    path = flare_json_dir() / f"{mapname}.json"
    with open(path, 'w') as f:
        _json.dump(doc, f, indent=2, sort_keys=True)
        f.write('\n')
    return path


def read_flare_json(mapname):
    """Reads a curated JSON; returns the flare list or None if missing."""
    path = flare_json_dir() / f"{mapname}.json"
    if not path.is_file():
        return None
    with open(path) as f:
        doc = _json.load(f)
    flares = []
    for e in doc.get('flares', []):
        flares.append({
            'origin': tuple(e['origin']),
            'normal': tuple(e['normal']),
            'color': tuple(e['color']),
            'size': e['size'],
            'cluster': e['cluster'],
            'value': e.get('value', 0),
            'flags': e.get('variant', 0),
        })
    return flares


def list_flare_jsons(name_filter=None):
    """Sorted map names having a curated JSON, optionally substring-filtered."""
    d = flare_json_dir()
    names = [p.stem for p in sorted(d.glob('*.json'))]
    if name_filter:
        nf = name_filter.lower()
        names = [n for n in names if nf in n.lower()]
    return names


def _clamp_int(value, lo, hi):
    v = int(round(value))
    if v < lo:
        return lo
    if v > hi:
        return hi
    return v


def _q_origin(value):
    """Fixed point 1/4 unit: range +-8192, max error +-0.125."""
    return _clamp_int(float(value) * 4.0, -32768, 32767)


def _q_normal(value):
    """Signed int8 scale x127."""
    return _clamp_int(float(value) * 127.0, -127, 127)


def _flare_file_is_v2(path):
    """True when the existing binary is a valid-shaped v2 file."""
    try:
        with open(path, 'rb') as f:
            head = f.read(FLARE_HEADER_SIZE)
    except OSError:
        return False
    if len(head) < FLARE_HEADER_SIZE:
        return False
    version = head[4]
    reserved = head[5]
    return (head[:4] == MK_FLARE_MAGIC and
            version == MK_FLARE_VERSION and reserved == 0)


def write_flare_bin_file(flare_path, flares):
    """Writes the v2 binary .flare (8B header + N * 16B); removes stale file
    when the map has no flares."""
    if not flares:
        try:
            os.remove(flare_path)
        except FileNotFoundError:
            pass
        return

    if len(flares) > 0xFFFF:
        raise ValueError("too many flares for v2 header")

    with open(flare_path, 'wb') as f:
        f.write(struct.pack('<4sBBH', MK_FLARE_MAGIC, MK_FLARE_VERSION, 0,
                            len(flares)))

        for fl in flares:
            ox, oy, oz = fl['origin']
            cr, cg, cb = fl['color']
            sz = fl['size']
            nx, ny, nz = fl['normal']
            cl = fl['cluster']
            flg = fl.get('flags', 0)

            entry = struct.pack('<3hH4B3bB',
                                _q_origin(ox), _q_origin(oy), _q_origin(oz),
                                _clamp_int(cl, 0, 65535),
                                _clamp_int(cr, 0, 255),
                                _clamp_int(cg, 0, 255),
                                _clamp_int(cb, 0, 255),
                                _clamp_int(sz, 0, 255),
                                _q_normal(nx), _q_normal(ny), _q_normal(nz),
                                _clamp_int(flg, 0, 255))
            f.write(entry)


def _matches(name_filter, mapname):
    return not name_filter or name_filter.lower() in mapname.lower()


def cmd_import_flares(name_filter=None, force=False):
    """BSP -> JSON: analyzes staging BSPs and (re)writes curated JSONs."""
    from model.paths import get_resolver
    maps_dir = get_resolver().staging_maps()
    if not maps_dir.is_dir():
        print("[FLARE] No staging maps dir; run unpack first.")
        return
    for entry in sorted(os.listdir(str(maps_dir))):
        if not entry.lower().endswith('.bsp'):
            continue
        mapname = os.path.splitext(entry)[0]
        if not _matches(name_filter, mapname):
            continue
        bsp_path = str(maps_dir / entry)
        json_path = flare_json_dir() / f"{mapname}.json"
        if (not force and json_path.is_file()
                and json_path.stat().st_mtime >= os.path.getmtime(bsp_path)):
            print(f"[FLARE] Skip {mapname}.json (up to date, --force to redo)")
            continue
        flares = analyze_bsp_flares(bsp_path)
        if flares is None:
            continue
        out = write_flare_json(mapname, flares)
        print(f"[FLARE] Import {mapname}: {len(flares)} flares -> {out}")


def cmd_compile_flares(name_filter=None, force=False):
    """JSON -> binary: stage curated JSONs then compile to maps/*.flare.

    Mirrors the standard asset flow (q2stuff -> staging -> cook ->
    mirror): the curated JSON is copied stuff -> staging/assets first,
    then compiled there, so staging always holds what sync ships.
    """
    import shutil
    from model.paths import get_resolver
    maps_dir = get_resolver().staging_maps()
    if not maps_dir.is_dir():
        print("[FLARE] No staging maps dir; run unpack first.")
        return
    names = list_flare_jsons()
    if name_filter:
        names = [n for n in names if _matches(name_filter, n)]
    if not names:
        print("[FLARE] No curated JSONs; run `cook --flares --import` first.")
        return
    for mapname in names:
        src = flare_json_dir() / f"{mapname}.json"
        staged = maps_dir / f"{mapname}.json"
        if (force or not staged.is_file() or
                src.stat().st_mtime > staged.stat().st_mtime):
            shutil.copy2(str(src), str(staged))
        flare_path = os.path.join(str(maps_dir), f"{mapname}.flare")
        if (not force and os.path.isfile(flare_path)
                and _flare_file_is_v2(flare_path)
                and os.path.getmtime(flare_path) >= staged.stat().st_mtime):
            print(f"[FLARE] Skip {mapname}.flare (up to date, --force to redo)")
            continue
        flares = read_flare_json(mapname)
        if flares is None:
            continue
        if not flares:
            if os.path.isfile(flare_path):
                os.remove(flare_path)
            print(f"[FLARE] Skip {mapname}.flare (0 flares, no file)")
            continue
        write_flare_bin_file(flare_path, flares)
        print(f"[FLARE] Compiled {mapname}.flare: {len(flares)} flares "
              f"({os.path.getsize(flare_path)} bytes)")


def process_bsp_flares(bsp_path, output_dir=None):
    """
    Legacy entry: analyzes a BSP and writes the binary .flare directly.
    New flow prefers analyze -> JSON (curated) -> binary; this wrapper
    keeps the old one-step behavior for compatibility.
    """
    flares = analyze_bsp_flares(bsp_path)
    if flares is None:
        return False

    if not os.path.exists(bsp_path):
        print(f"Error: {bsp_path} does not exist.")
        return False

    mapname = os.path.splitext(os.path.basename(bsp_path))[0]
    out_dir = output_dir or os.path.dirname(bsp_path)
    flare_path = os.path.join(out_dir, f"{mapname}.flare")
    if not flares:
        if os.path.isfile(flare_path):
            os.remove(flare_path)
        print(f"[FLARE] Skip {mapname}.flare (0 flares, no file)")
        return True
    write_flare_bin_file(flare_path, flares)

    print(f"[FLARE] Generated {mapname}.flare: {len(flares)} flares ({os.path.getsize(flare_path)} bytes)")
    return True


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description='.flare light flare generator (BSP -> JSON -> binary)')
    parser.add_argument('--input', '-i', help='Input BSP file (legacy one-step .flare, or import source)')
    parser.add_argument('--output-dir', '-o', default=None, help='Output directory for the binary')
    parser.add_argument('--import-only', action='store_true', help='BSP -> curated JSON only (no binary)')
    parser.add_argument('--compile', action='store_true', help='Curated JSON -> binary only (needs --input as map name or path)')
    parser.add_argument('--name', default=None, help='Map name filter (compile mode lists JSONs)')
    args = parser.parse_args()

    if args.compile:
        from model.paths import get_resolver
        if args.input:
            base = os.path.splitext(os.path.basename(args.input))[0]
            flares = read_flare_json(base)
            if flares is None:
                print(f"Error: no curated JSON for '{base}'; run --import-only first.")
            else:
                out_dir = args.output_dir or str(get_resolver().staging_maps())
                os.makedirs(out_dir, exist_ok=True)
                fp = os.path.join(out_dir, f"{base}.flare")
                if not flares:
                    if os.path.isfile(fp):
                        os.remove(fp)
                    print(f"[FLARE] Skip {base}.flare (0 flares, no file)")
                else:
                    write_flare_bin_file(fp, flares)
                    print(f"[FLARE] Compiled {base}.flare: {len(flares)} flares")
        else:
            cmd_compile_flares(args.name)
    elif args.import_only and args.input:
        mapname = os.path.splitext(os.path.basename(args.input))[0]
        flares = analyze_bsp_flares(args.input)
        if flares is not None:
            out = write_flare_json(mapname, flares)
            print(f"[FLARE] Import {mapname}: {len(flares)} flares -> {out}")
    elif args.input:
        process_bsp_flares(args.input, args.output_dir)
    else:
        parser.error('--input is required (or use --compile --name)')
