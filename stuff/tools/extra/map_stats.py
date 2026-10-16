import os
import struct
import sqlite3
from collections import Counter
from glob import glob

# BSP Quake II
NUM_LUMPS_Q2 = 15
BSP_IDENT = b'IBSP'
BSP_VERSION_Q2 = 38
LUMP_TEXINFO = 6
LUMP_FACES = 7

def read_header_and_lumps(f):
    ident = f.read(4)
    version = struct.unpack("<i", f.read(4))[0]
    lumps = [struct.unpack("<ii", f.read(8)) for _ in range(NUM_LUMPS_Q2)]
    return ident, version, lumps

def read_faces(f, lump):
    offset, length = lump
    f.seek(offset)
    face_size = 20
    num_faces = length // face_size
    texinfo_indices = []
    for _ in range(num_faces):
        data = f.read(face_size)
        if len(data) < face_size:
            break
        _, _, _, _, texinfo, _ = struct.unpack("<HHIHHI", data[:16])
        texinfo_indices.append(texinfo)
    return texinfo_indices

def read_texinfo(f, lump):
    offset, length = lump
    f.seek(offset)
    texinfo_size = 44
    num_texinfo = length // texinfo_size
    texinfos = []
    for _ in range(num_texinfo):
        data = f.read(texinfo_size)
        if len(data) < texinfo_size:
            break
        miptex_index, flags, contents = struct.unpack("<iii", data[32:44])
        texinfos.append((miptex_index, flags, contents))
    return texinfos

def read_wal(path):
    with open(path, "rb") as f:
        name = f.read(32).split(b'\x00', 1)[0].decode("ascii", errors="ignore")
        width, height = struct.unpack("<ii", f.read(8))
        return name, width, height

def build_wal_inventory(wal_root):
    inventory = []
    for wal_path in glob(os.path.join(wal_root, "**", "*.wal"), recursive=True):
        try:
            name, w, h = read_wal(wal_path)
            rel_path = os.path.relpath(wal_path, wal_root).replace("\\", "/")
            base_name = os.path.basename(wal_path)
            inventory.append((name, base_name, rel_path, w, h))
        except Exception:
            continue
    return inventory

def ensure_schema(cursor):
    cursor.execute("""
        CREATE TABLE IF NOT EXISTS textures (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            map_name TEXT NOT NULL,
            texture_name TEXT NOT NULL,
            texture_path TEXT,
            usage_count INTEGER NOT NULL,
            width INTEGER,
            height INTEGER,
            surface_flags INTEGER,
            contents_flags INTEGER
        )
    """)
    cursor.execute("CREATE INDEX IF NOT EXISTS idx_tex_map ON textures(map_name)")
    cursor.execute("CREATE INDEX IF NOT EXISTS idx_tex_name ON textures(texture_name)")

def process_bsp(bsp_path, wal_inventory, cursor):
    with open(bsp_path, "rb") as f:
        ident, version, lumps = read_header_and_lumps(f)
        if ident != BSP_IDENT or version != BSP_VERSION_Q2:
            print(f"[WARN] {os.path.basename(bsp_path)}: non-Q2 format")
            return

        texinfos = read_texinfo(f, lumps[LUMP_TEXINFO])
        faces_texinfo_indices = read_faces(f, lumps[LUMP_FACES])

        print(f"[DEBUG] {os.path.basename(bsp_path)}: texinfos={len(texinfos)}, faces={len(faces_texinfo_indices)}")

        if not texinfos or not faces_texinfo_indices:
            print(f"[INFO] {os.path.basename(bsp_path)}: missing data")
            return

        counts_by_texinfo = Counter(faces_texinfo_indices)
        map_name = os.path.splitext(os.path.basename(bsp_path))[0]

        for texinfo_idx, usage in counts_by_texinfo.items():
            if texinfo_idx < 0 or texinfo_idx >= len(texinfos):
                continue
            miptex_index, flags, contents = texinfos[texinfo_idx]
            if miptex_index < 0 or miptex_index >= len(wal_inventory):
                continue
            name, base_name, rel_path, w, h = wal_inventory[miptex_index]
            cursor.execute("""
                INSERT INTO textures (map_name, texture_name, texture_path, usage_count, width, height, surface_flags, contents_flags)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?)
            """, (map_name, base_name, rel_path, usage, w, h, flags, contents))

def main(bsp_root, wal_root, db_path="textures.db"):
    conn = sqlite3.connect(db_path)
    cursor = conn.cursor()
    ensure_schema(cursor)

    print("[INFO] Scanning .wal...")
    wal_inventory = build_wal_inventory(wal_root)
    print(f"[INFO] {len(wal_inventory)} .wal found")

    total_maps = 0
    total_rows = 0

    for root, _, files in os.walk(bsp_root):
        for file in files:
            if file.lower().endswith(".bsp"):
                before = conn.total_changes
                process_bsp(os.path.join(root, file), wal_inventory, cursor)
                conn.commit()
                after = conn.total_changes
                inserted = after - before
                total_rows += inserted
                total_maps += 1
                print(f"[OK] {file}: +{inserted} rows")

    conn.close()
    print(f"\nSummary: {total_maps} BSP processed, {total_rows} rows inserted into {db_path}")

if __name__ == "__main__":
    gamedata = "/home/daniel/Documents/projects/makroncast/gamedata"
    main(gamedata + "/assets/maps", gamedata + "/assets/textures", "textures.db")
