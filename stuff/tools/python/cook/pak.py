"""PAK packer: bundle cooked DC runtime assets into Quake II .pak archive(s).

Reads the runtime baseq2 tree (mirror by default) and writes pak0.pak (and
pak1.pak... only if the file-count cap forces a split). Excluded from the
pack:

  music/, players/, video/, save/, demos/, scrnshot/  (remain loose)
  *.cfg / maps.lst / *.pak / other non-runtime files  (stay loose)

Included extensions are the cooked DC runtime products: .pvr, .mcmd2/.md2/
.sp2, .glowmask, .adpcm (sound only; music dir excluded), .mcbsp maps,
.flare, textures/glow.list, UI atlas metadata and the two core .pcx files.

This is a measurement/packaging helper for the cooked mirror; it does not
touch staging. Use `./mkdc cook --pak`, `./mkdc cook --pak --remove` to
delete the generated paks, or run this file directly with --src/--out for
a trial archive.
"""

from __future__ import annotations

import argparse
import os
import re
import struct
import shutil
import sys

MAX_FILES_IN_PACK = 4096
PAK_NAME_MAX = 56          # dpackfile_t.name is char[56] (55 + NUL)
PAK_HEADER_SIZE = 12       # "PACK" + dirofs + dirlen
PAK_ENTRY_SIZE = 64        # name[56] + filepos + filelen

# Runtime directories that stay loose (streaming, config, user state,
# menu directory scans, save files).
EXCLUDED_TOP_DIRS = {
    "music",
    "players",
    "video",
    "save",
    "demos",
    "scrnshot",
}

ALLOWED_EXTS = {
    ".pvr",
    ".mcmd2",
    ".md2",
    ".sp2",
    ".glowmask",
    ".adpcm",
    ".mcbsp",
    ".flare",
    ".list",
    ".def",
    ".dat",
    ".lmp",
    ".pcx",
}

# Physical order inside the pack. Small hot assets first, maps last: the
# 32 KiB FAT keeps only an 8-block FAT-sector cache, and libkosfat's
# advance_cluster() walks the file's FAT chain from cluster 0 on every fresh
# open. Putting the ~130 MiB maps before textures/models made every open pay
# ~35 FAT-sector reads (~45 ms). Hot assets (~27 MiB) fit in the first
# ~900 clusters -> the whole FAT region fits the 8-sector cache.
TOP_ORDER = ("sound", "models", "textures", "sprites", "pics", "env", "maps")


def _order_key(rel: str):
    top = rel.split("/", 1)[0]
    try:
        rank = TOP_ORDER.index(top)
    except ValueError:
        rank = len(TOP_ORDER)
    return (rank, rel)


def _packable(rel: str) -> bool:
    parts = rel.split("/")
    if parts[0] in EXCLUDED_TOP_DIRS:
        return False
    ext = os.path.splitext(rel)[1].lower()
    if ext not in ALLOWED_EXTS:
        return False
    # Only the two core PCX files are runtime assets on DC; loose per-pic
    # PCX leftovers (if any) must not bloat the pack.
    if ext == ".pcx" and rel not in ("pics/colormap.pcx", "pics/conchars.pcx"):
        return False
    return True


def _collect(src_root: str):
    entries = []
    for dirpath, dirnames, files in os.walk(src_root):
        rel_dir = os.path.relpath(dirpath, src_root)
        if rel_dir == ".":
            rel_dir = ""
            dirnames[:] = [d for d in dirnames if d not in EXCLUDED_TOP_DIRS]
        dirnames.sort()
        for fname in sorted(files):
            rel = f"{rel_dir}/{fname}" if rel_dir else fname
            rel = rel.replace(os.sep, "/")
            if not _packable(rel):
                continue
            full = os.path.join(dirpath, fname)
            if not os.path.isfile(full):
                continue
            entries.append((rel, full, os.path.getsize(full)))
    entries.sort(key=lambda e: _order_key(e[0]))
    return entries



def _order_candidates(kind: str, name: str):
    """Map an MLOAD asset name back to candidate loose/PAK relative paths."""
    name = name.strip()
    if name.endswith(":sniff"):
        name = name[:-6]
    if not name:
        return []
    if kind == "SND":
        stem, ext = os.path.splitext(name)
        if ext.lower() == ".wav":
            return [f"sound/{stem}.adpcm", f"sound/{name}"]
        return [f"sound/{stem}.adpcm", f"sound/{name}"]
    if kind == "TEX":
        stem, ext = os.path.splitext(name)
        return [name, stem + ".pvr", stem + ".pcx", stem + ".pvr"]
    if kind == "MODEL":
        if name.startswith("maps/") and name.lower().endswith(".bsp"):
            return [name[:-4] + ".mcbsp", name]
        if name.lower().endswith(".md2"):
            return [name[:-4] + ".mcmd2", name]
        return [name]
    return []


def _load_order(path: str, entries):
    """Parse MLOAD rows and return {rel_path: rank} ordered by t0."""
    records = []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for seq, line in enumerate(f):
            parts = line.rstrip("\n").split()
            if len(parts) < 6 or parts[0] != "MLOAD":
                continue
            kind = parts[1]
            if kind not in ("SND", "TEX", "MODEL"):
                continue
            try:
                t0 = int(parts[2])
                ms = int(parts[3])
            except ValueError:
                continue
            # "MLOAD KIND t0 ms bytes name..." -> name is rest after 5 cols
            name = " ".join(parts[5:])
            records.append((t0, seq, kind, name))
    records.sort(key=lambda r: (r[0], r[1]))

    known = {rel.lower(): rel for rel, _full, _size in entries}
    rank = {}
    for _t0, _seq, kind, name in records:
        for cand in _order_candidates(kind, name):
            rel = known.get(cand.lower())
            if rel is not None and rel not in rank:
                rank[rel] = len(rank)
                break
    return rank

def _validate_entries(entries):
    seen = {}
    for rel, full, size in entries:
        raw = rel.encode("ascii")
        if len(raw) >= PAK_NAME_MAX:
            raise ValueError(
                f"PAK entry name too long ({len(raw)} >= {PAK_NAME_MAX}): {rel}")
        key = rel.lower()
        if key in seen:
            raise ValueError(
                f"Duplicate PAK entry (case-insensitive): {seen[key]} vs {rel}")
        seen[key] = rel
        if size < 0 or size >= (1 << 31):
            raise ValueError(f"Unsupported PAK entry size {size}: {rel}")


def _write_pak(out_path: str, entries):
    tmp_path = out_path + ".tmp"
    written = []
    offset = PAK_HEADER_SIZE
    try:
        with open(tmp_path, "wb") as out:
            out.write(b"\0" * PAK_HEADER_SIZE)
            for rel, full, size in entries:
                pos = out.tell()
                if pos != offset:
                    out.seek(offset)
                with open(full, "rb") as src:
                    remaining = size
                    while remaining > 0:
                        chunk = src.read(min(1024 * 1024, remaining))
                        if not chunk:
                            raise OSError(f"short read while packing {rel}")
                        out.write(chunk)
                        remaining -= len(chunk)
                written.append((rel, pos, size))
                offset = out.tell()

            dirofs = out.tell()
            for rel, pos, size in written:
                name = rel.encode("ascii")
                out.write(struct.pack("<56sii", name, pos, size))
            dirlen = len(written) * PAK_ENTRY_SIZE

            out.seek(0)
            out.write(struct.pack("<4sii", b"PACK", dirofs, dirlen))
        os.replace(tmp_path, out_path)
    finally:
        if os.path.exists(tmp_path):
            try:
                os.remove(tmp_path)
            except OSError:
                pass
    return dirofs, dirlen


def _remove_generated_paks(out_dir: str):
    removed = 0
    for name in sorted(os.listdir(out_dir)):
        if re.fullmatch(r"pak\d+\.pak", name):
            try:
                os.remove(os.path.join(out_dir, name))
                removed += 1
                print(f"  [PAK] Removed {name}")
            except OSError as exc:
                print(f"  [PAK] WARN: could not remove {name}: {exc}")
    if not removed:
        print("  [PAK] Nothing to remove.")


def cmd_cook_pak(flags: dict):
    import config

    remove = bool(flags.get("remove", False))
    dry_run = bool(flags.get("dry_run", False))
    src_root = str(flags.get("src") or (config.cfg.QUAKE2_DIR / "baseq2"))
    out_dir = str(flags.get("out") or src_root)

    if not os.path.isdir(src_root):
        print(f"Error: PAK source dir not found: {src_root}")
        sys.exit(1)
    if not os.path.isdir(out_dir):
        os.makedirs(out_dir, exist_ok=True)

    if remove:
        _remove_generated_paks(out_dir)
        return

    entries = _collect(src_root)
    if not entries:
        print(f"Error: no packable assets found in {src_root}")
        sys.exit(1)

    order_path = flags.get("order")
    if order_path:
        if not os.path.isfile(order_path):
            print(f"Error: PAK order file not found: {order_path}")
            sys.exit(1)
        rank = _load_order(order_path, entries)
        entries.sort(key=lambda e: (
            0, rank[e[0]], _order_key(e[0])) if e[0] in rank
            else (1, 0, _order_key(e[0])))
        print(f"  [PAK] Load order: {len(rank)}/{len(entries)} files "
              f"from {order_path}")
    _validate_entries(entries)

    total_bytes = sum(s for _, _, s in entries)
    chunks = [entries[i:i + MAX_FILES_IN_PACK]
              for i in range(0, len(entries), MAX_FILES_IN_PACK)]
    if len(entries) > MAX_FILES_IN_PACK:
        print(f"  [PAK] {len(entries)} entries > {MAX_FILES_IN_PACK}; "
              f"splitting into {len(chunks)} paks")

    if dry_run:
        for idx, chunk in enumerate(chunks):
            size = sum(s for _, _, s in chunk)
            dst = os.path.join(out_dir, f"pak{idx}.pak")
            print(f"  [PAK] would write {os.path.relpath(dst)}: "
                  f"{len(chunk)} files, {size / 1048576:.1f} MB")
        print(f"  [PAK] would pack {len(entries)} files, "
              f"{total_bytes / 1048576:.1f} MB total")
        return

    # Remove stale generated paks so a previous multi-pak split cannot
    # shadow the new archive(s).
    for name in sorted(os.listdir(out_dir)):
        if re.fullmatch(r"pak\d+\.pak", name):
            try:
                os.remove(os.path.join(out_dir, name))
            except OSError:
                pass

    for idx, chunk in enumerate(chunks):
        dst = os.path.join(out_dir, f"pak{idx}.pak")
        dirofs, dirlen = _write_pak(dst, chunk)
        size = sum(s for _, _, s in chunk)
        print(f"  [PAK] {os.path.relpath(dst)}: {len(chunk)} files, "
              f"{size / 1048576:.1f} MB (dir@{dirofs} len={dirlen})")
    print(f"[PAK] Packed {len(entries)} files, "
          f"{total_bytes / 1048576:.1f} MB into {len(chunks)} pak(s).")


def main():
    ap = argparse.ArgumentParser(description="Pack baseq2 runtime assets into PAK")
    ap.add_argument("--src", default=None, help="baseq2 source dir")
    ap.add_argument("--out", default=None, help="output dir (default: src)")
    ap.add_argument("--remove", action="store_true", help="remove pakN.pak files")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--order", default=None,
                    help="MLOAD load report used to order entries")
    args = ap.parse_args()
    cmd_cook_pak({
        "src": args.src,
        "out": args.out,
        "remove": args.remove,
        "dry_run": args.dry_run,
        "order": args.order,
    })


if __name__ == "__main__":
    main()
