#!/usr/bin/env python3
"""bsplab asset packer (host side).

Builds a single .pak bundle with the selected MCBSP maps and only the
textures / glow / sky / font files they reference.  The lab binary is
asset-free; it reads this file from SD (or a configurable path).

Bundle format (all little-endian):
    header 16 B : "BSPL", u32 version=1, u32 nentries, u32 reserved
    entries     : nentries * 72 B
                  { char name[64]; u32 offset; u32 size; }
    payload     : entry data, each offset 32-byte aligned

Special entry "manifest.txt" lists the maps, sky prefixes and reference
views; map entries are "maps/<name>.mcbsp", texture entries keep their
mirror-relative paths ("textures/...", "env/...", "pics/conchars.pvr").

Usage:
  python3 pack_bundle.py --maps base1 power2 security --output build/bsplab.pak
"""
import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
DEFAULT_MIRROR = REPO / "gamedata" / "quake2" / "baseq2"

MAGIC = b"BSPL"
VERSION = 1
ENTRY_FMT = struct.Struct("<64sII")
HEADER_FMT = struct.Struct("<4sIII")
ALIGN = 32

# Reference viewpoints: the two log views from MKMETR00/01; security
# falls back to info_player_start (or a fly default) unless --view is used.
KNOWN_VIEWS = {
    "base1": (-379.0, -460.0, -82.0, 76.0, 0.0),
    "power2": (544.0, 899.0, 46.0, 156.0, 0.0),
}

SEC_ENTSTRING = 12
SEC_RTEXINFO = 17
SEC_RTEXNAME = 18


def rd32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def parse_mcbsp(path):
    d = Path(path).read_bytes()
    if len(d) < 32 or d[:4] != b"MCB1" or rd32(d, 4) not in (2, 3):
        raise ValueError("bad MCB1 header: %s" % path)
    nsec = rd32(d, 20)
    if nsec > 64:
        raise ValueError("bad MCB1 directory: %s" % path)
    sec = {}
    for i in range(nsec):
        sid, ofs, sz = struct.unpack_from("<III", d, 32 + i * 12)
        if ofs + sz > len(d):
            raise ValueError("MCB1 section %d out of range: %s" % (sid, path))
        sec[sid] = d[ofs:ofs + sz]
    if SEC_RTEXINFO not in sec or SEC_RTEXNAME not in sec:
        raise ValueError("MCB1 missing render texinfo sections: %s" % path)
    ntex = len(sec[SEC_RTEXINFO]) // 44
    if len(sec[SEC_RTEXNAME]) < ntex * 32:
        raise ValueError("MCB1 texname table mismatch: %s" % path)
    names = []
    for i in range(ntex):
        raw = sec[SEC_RTEXNAME][i * 32:(i + 1) * 32]
        name = raw.split(b"\0", 1)[0].decode("latin1")
        names.append(name)
    ent = sec.get(SEC_ENTSTRING, b"").decode("latin1", "replace")
    return {
        "raw": d,
        "sections": sec,
        "names": names,
        "entstring": ent,
    }


def parse_entities(ent):
    """Very small entity-string parser: returns list of dicts."""
    out = []
    i = 0
    n = len(ent)
    while i < n:
        if ent[i] == "{":
            i += 1
            kv = {}
            while i < n and ent[i] != "}":
                if ent[i] == '"':
                    j = ent.find('"', i + 1)
                    if j < 0:
                        break
                    key = ent[i + 1:j]
                    i = j + 1
                    while i < n and ent[i] in " \t\r\n":
                        i += 1
                    if i < n and ent[i] == '"':
                        k = ent.find('"', i + 1)
                        if k < 0:
                            break
                        val = ent[i + 1:k]
                        kv[key] = val
                        i = k + 1
                    else:
                        i += 1
                else:
                    i += 1
            out.append(kv)
            i += 1
        else:
            i += 1
    return out


def map_meta(info):
    ents = parse_entities(info["entstring"])
    sky = ""
    view = None
    for e in ents:
        cn = e.get("classname", "")
        if cn == "worldspawn" and "sky" in e:
            sky = e["sky"]
        if view is None and cn in ("info_player_start", "info_player_deathmatch",
                                   "info_player_coop"):
            try:
                parts = [float(x) for x in e.get("origin", "").split()]
                if len(parts) == 3:
                    ang = 0.0
                    if "angle" in e:
                        ang = float(e["angle"])
                    view = (parts[0], parts[1], parts[2], ang, 0.0)
            except ValueError:
                pass
    return sky, view


def find_pvr(mirror, rel_no_ext):
    """Find textures/<name>.pvr or common fallback."""
    q = rel_no_ext.lower().lstrip("/")
    base = mirror / "textures" / (q + ".pvr")
    if base.is_file():
        return base
    if "/" in q:
        base2 = mirror / "textures" / "common" / (q.rsplit("/", 1)[-1] + ".pvr")
        if base2.is_file():
            return base2
    return None


def find_glow(mirror, rel_no_ext):
    q = rel_no_ext.lower().lstrip("/")
    g = mirror / "textures" / (q + "_glow.pvr")
    if g.is_file():
        return g
    if "/" in q:
        g2 = mirror / "textures" / "common" / (q.rsplit("/", 1)[-1] + "_glow.pvr")
        if g2.is_file():
            return g2
    return None


def find_sky(mirror, prefix):
    if not prefix:
        return []
    base = prefix[:-1] if prefix.endswith("_") else prefix
    out = []
    for side in ("rt", "bk", "lf", "ft", "up", "dn"):
        found = None
        for cand in (f"env/{base}_{side}.pvr", f"env/{base}{side}.pvr"):
            p = mirror / cand
            if p.is_file():
                found = p
                break
        if found:
            out.append(found)
    return out


def add_asset(assets, mirror, path):
    rel = path.relative_to(mirror).as_posix()
    if rel not in assets:
        assets[rel] = path.read_bytes()
    return rel




# ---------------------------------------------------------------------------
# Optional small-texture variant generation (docs: VQ small codebook improves
# fillrate / tiny VQ wastes codebook; raw twiddled removes VQ index+codebook
# cache pressure and is lossless relative to the decoded VQ texels).
# Uses the host pvrtex (can read .pvr inputs) as an offline converter.
# ---------------------------------------------------------------------------

_PVR_FMT_NAME = {0: "ARGB1555", 1: "RGB565", 2: "ARGB4444"}


def pvr_info(data):
    pos = 0
    if len(data) >= 8 and data[:4] == b"GBIX":
        (glen,) = struct.unpack_from("<I", data, 4)
        pos = glen + 8
    if len(data) < pos + 16 or data[pos:pos + 4] != b"PVRT":
        return None
    typ, w, h = struct.unpack_from("<IHH", data, pos + 8)
    code = (typ >> 8) & 0xff
    fmt = typ & 0xff
    mk = None
    if len(data) >= pos + 16 + 12 and data[-12:-8] == b"MKOO":
        ml, ow, oh = struct.unpack_from("<IHH", data, len(data) - 8)
        if ml == 12 and ow > 0 and oh > 0:
            mk = (ow, oh)
    return {"code": code, "fmt": fmt, "w": w, "h": h, "mk": mk}


def convert_small_pvr(data, mode, limit, pvrtex, tmpdir):
    """Return (bytes, converted). mode='vqsmall' or 'raw'."""
    info = pvr_info(data)
    if not info:
        return data, False
    code, w, h = info["code"], info["w"], info["h"]
    if code not in (3, 4, 16, 17):
        return data, False
    if max(w, h) > limit:
        return data, False
    if mode == "vqsmall" and code in (16, 17):
        return data, False
    fmt = _PVR_FMT_NAME.get(info["fmt"])
    if not fmt:
        return data, False
    src = tmpdir / "in.pvr"
    dst = tmpdir / "out.pvr"
    src.write_bytes(data)
    if dst.exists():
        dst.unlink()
    cmd = [pvrtex, "-i", str(src), "-o", str(dst), "-f", fmt]
    if mode == "vqsmall":
        cmd += ["-c", "small"]
    # raw mode: no -c and no -s -> uncompressed twiddled 16bpp PVR
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0 or not dst.is_file():
        raise RuntimeError(
            f"pvrtex failed for {mode} conversion: {(r.stderr or r.stdout).strip()}")
    out = dst.read_bytes()
    if info["mk"]:
        ow, oh = info["mk"]
        b = bytearray(out)
        if len(b) >= 8 and b[:4] == b"PVRT":
            (flen,) = struct.unpack_from("<I", b, 4)
            struct.pack_into("<I", b, 4, flen + 12)
        out = bytes(b) + b"MKOO" + struct.pack("<IHH", 12, ow, oh)
    return out, True


def build_bundle(mirror, maps, output, extra_view=None, convert_mode=None,
                 convert_limit=0, pvrtex="pvrtex"):
    assets = {}
    manifest = ["BSPLAB %d" % VERSION]

    for name in maps:
        map_path = mirror / "maps" / f"{name}.mcbsp"
        if not map_path.is_file():
            raise FileNotFoundError(map_path)
        info = parse_mcbsp(map_path)
        sky, auto_view = map_meta(info)
        view = extra_view if (extra_view and name in extra_view) else KNOWN_VIEWS.get(name, auto_view)
        if view is None:
            view = (0.0, 0.0, 0.0, 0.0, 0.0)
        manifest.append(
            "MAP %s maps/%s.mcbsp %s %.3f %.3f %.3f %.3f %.3f" %
            (name, name, sky if sky else "-",
             view[0], view[1], view[2], view[3], view[4]))
        rel_map = f"maps/{name}.mcbsp"
        assets[rel_map] = mirror / "maps" / f"{name}.mcbsp"
        # map raw bytes will be read from disk into assets below
        assets[rel_map] = map_path.read_bytes()

        uniq = sorted({n for n in info["names"] if n})
        missing = []
        glow_n = 0
        for tex in uniq:
            p = find_pvr(mirror, tex)
            if p:
                add_asset(assets, mirror, p)
            else:
                missing.append(tex)
            g = find_glow(mirror, tex)
            if g:
                add_asset(assets, mirror, g)
                glow_n += 1
        for p in find_sky(mirror, sky):
            add_asset(assets, mirror, p)
        print(f"  {name}: {len(uniq)} texnames, {glow_n} glow, "
              f"{len(missing)} missing, sky={sky or '-'} view={view[:3]}")

    # HUD font
    font = mirror / "pics" / "conchars.pvr"
    if font.is_file():
        add_asset(assets, mirror, font)
    else:
        print("warning: pics/conchars.pvr not found; HUD disabled", file=sys.stderr)

    # Optional small-texture format conversion (A/B variants).
    if convert_mode:
        converted = 0
        total_before = 0
        total_after = 0
        with tempfile.TemporaryDirectory(prefix="bsplab_pvr_") as td:
            tmpdir = Path(td)
            for rel in sorted(assets):
                if not (rel.startswith("textures/") and rel.endswith(".pvr")):
                    continue
                old = assets[rel]
                if isinstance(old, Path):
                    old = old.read_bytes()
                new, did = convert_small_pvr(old, convert_mode, convert_limit,
                                             pvrtex, tmpdir)
                if did:
                    converted += 1
                    total_before += len(old)
                    total_after += len(new)
                    assets[rel] = new
        print(f"  converted {converted} PVR textures ({convert_mode}, "
              f"max {convert_limit}px): {total_before} -> {total_after} bytes")

    # Resolve bytes for all entries (map bytes already bytes; paths read now)
    entries = []
    for rel in sorted(assets):
        data = assets[rel]
        if isinstance(data, Path):
            data = data.read_bytes()
        entries.append((rel, data))
    manifest_data = ("\n".join(manifest) + "\n").encode("ascii")
    entries.insert(0, ("manifest.txt", manifest_data))

    # Layout: header + entries + aligned payloads
    n = len(entries)
    payload_off = HEADER_FMT.size + n * ENTRY_FMT.size
    payload_off = (payload_off + ALIGN - 1) & ~(ALIGN - 1)
    table = b""
    payload = bytearray()
    cur = payload_off
    for rel, data in entries:
        pad = (ALIGN - (cur & (ALIGN - 1))) & (ALIGN - 1)
        payload += b"\0" * pad
        cur += pad
        name = rel.encode("ascii")[:63]
        table += ENTRY_FMT.pack(name, cur, len(data))
        payload += data
        cur += len(data)

    out = bytearray()
    out += HEADER_FMT.pack(MAGIC, VERSION, n, 0)
    out += table
    out += b"\0" * (payload_off - len(out))
    out += payload
    output = Path(output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(out)
    print(f"wrote {output} ({len(out)} bytes, {n} entries)")
    return output


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mirror", default=str(DEFAULT_MIRROR))
    ap.add_argument("--maps", nargs="+", default=["base1", "power2", "security"])
    ap.add_argument("--output", default=str(HERE / "build" / "bsplab.pak"))
    ap.add_argument("--print-manifest", action="store_true")
    ap.add_argument("--vq-small-max", type=int, default=0, metavar="PX",
                    help="re-encode VQ textures with max dim <= PX using the "
                         "small VQ codebook (pvrtex -c small)")
    ap.add_argument("--raw-small-max", type=int, default=0, metavar="PX",
                    help="convert VQ textures with max dim <= PX to raw "
                         "twiddled RGB (uncompressed) to cut VQ cache pressure")
    ap.add_argument("--pvrtex", default="pvrtex",
                    help="host pvrtex binary for small-texture conversion")
    args = ap.parse_args()
    if args.vq_small_max and args.raw_small_max:
        ap.error("--vq-small-max and --raw-small-max are mutually exclusive")
    convert_mode = None
    convert_limit = 0
    if args.vq_small_max:
        convert_mode = "vqsmall"
        convert_limit = args.vq_small_max
    elif args.raw_small_max:
        convert_mode = "raw"
        convert_limit = args.raw_small_max
    if convert_mode:
        if not (shutil.which(args.pvrtex) or Path(args.pvrtex).is_file()):
            ap.error(f"pvrtex not found: {args.pvrtex}")
    mirror = Path(args.mirror)
    if not mirror.is_dir():
        ap.error(f"mirror not found: {mirror}")
    out = build_bundle(mirror, args.maps, args.output,
                       convert_mode=convert_mode,
                       convert_limit=convert_limit,
                       pvrtex=args.pvrtex)
    if args.print_manifest:
        d = Path(out).read_bytes()
        ver = struct.unpack_from("<I", d, 4)[0]
        ne = struct.unpack_from("<I", d, 8)[0]
        for i in range(ne):
            name, ofs, sz = ENTRY_FMT.unpack_from(d, HEADER_FMT.size + i * ENTRY_FMT.size)
            name = name.split(b"\0", 1)[0].decode("ascii")
            if name == "manifest.txt":
                sys.stdout.write(d[ofs:ofs + sz].decode("ascii"))


if __name__ == "__main__":
    main()
