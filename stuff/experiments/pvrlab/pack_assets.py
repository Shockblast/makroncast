#!/usr/bin/env python3
"""pvrlab asset packer.

Builds a single raw blob containing the selected models (both MD2 and MCMD2),
glow masks, base/glow/combined PVR textures and vertex glow weights, plus a
generated C manifest that points into the blob.  The blob is linked into the
lab ELF with an .incbin assembly file.

Usage:
  ./pack_assets.py --assets ../../../gamedata/assets --build build
"""
import argparse
import math
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    print("error: pillow (PIL) is required", file=sys.stderr)
    raise

ROSTER = [
    ("boss1", "models/monsters/boss1"),
    ("hover", "models/monsters/hover"),
    ("black", "models/objects/black"),
    ("boss2", "models/monsters/boss2"),
    ("v_bfg", "models/weapons/v_bfg"),
    ("soldier", "models/monsters/soldier"),
]
MAX_SKINS = 6

MD2_MAGIC = 0x32504449
MCMD_MAGIC = 0x444D434D
ALIGN = 32


def rd32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def rdf32(d, o):
    return struct.unpack_from("<f", d, o)[0]


def parse_md2(d):
    if len(d) < 68 or rd32(d, 0) != MD2_MAGIC:
        raise ValueError("bad MD2")
    (skinw, skinh, framesize, nskins, nxyz, nst, ntris, ngl,
     nframes, ofs_skins, ofs_st, ofs_tris, ofs_frames, ofs_glcmds,
     ofs_end) = struct.unpack_from("<15i", d, 8)
    return {
        "skinw": skinw, "skinh": skinh, "framesize": framesize,
        "nskins": nskins, "nxyz": nxyz, "nst": nst, "ntris": ntris,
        "ngl": ngl, "nframes": nframes, "ofs_skins": ofs_skins,
        "ofs_st": ofs_st, "ofs_tris": ofs_tris,
        "ofs_frames": ofs_frames, "ofs_glcmds": ofs_glcmds,
        "ofs_end": ofs_end,
    }


def parse_mcmd2(d):
    if len(d) < 68 or rd32(d, 0) != MCMD_MAGIC:
        raise ValueError("bad MCMD2")
    fields = struct.unpack_from("<17I", d, 0)
    return {
        "version": fields[1], "nxyz": fields[2], "nst": fields[3],
        "ntris": fields[4], "ngl": fields[5], "nframes": fields[6],
        "ngroups": fields[7], "nskins": fields[8], "skinw": fields[9],
        "skinh": fields[10], "ofs_skins": fields[11],
        "ofs_groups": fields[12], "ofs_framedir": fields[13],
        "ofs_st": fields[14], "ofs_tris": fields[15],
        "ofs_glcmds": fields[16],
    }


def md2_skins(d, m):
    out = []
    for i in range(m["nskins"]):
        o = m["ofs_skins"] + i * 64
        raw = d[o:o + 64].split(b"\0", 1)[0]
        out.append(raw.decode("ascii", "replace"))
    return out


def md2_groups(d, m):
    groups = []
    cur = None
    for fr in range(m["nframes"]):
        o = m["ofs_frames"] + fr * m["framesize"] + 24
        name = d[o:o + 16].split(b"\0", 1)[0].decode("ascii", "replace")
        base = name.rstrip("0123456789")
        if not groups or groups[-1][0] != base:
            groups.append([base, fr, 1])
        else:
            groups[-1][2] += 1
    return groups


def md2_bbox(d, m):
    mn = [1e30, 1e30, 1e30]
    mx = [-1e30, -1e30, -1e30]
    nxyz = m["nxyz"]
    for fr in range(m["nframes"]):
        fo = m["ofs_frames"] + fr * m["framesize"]
        scale = [rdf32(d, fo + 4 * k) for k in range(3)]
        trans = [rdf32(d, fo + 12 + 4 * k) for k in range(3)]
        vo = fo + 40
        for v in range(nxyz):
            p = vo + v * 4
            for k in range(3):
                val = trans[k] + d[p + k] * scale[k]
                if val < mn[k]:
                    mn[k] = val
                if val > mx[k]:
                    mx[k] = val
    return mn, mx


# ---- PVRT parsing ---------------------------------------------------------

def parse_pvr_file(path):
    d = Path(path).read_bytes()
    pos = 0
    if d[0:4] == b"GBIX":
        glen = struct.unpack_from("<I", d, 4)[0]
        pos += glen + 8
    if d[pos:pos + 4] != b"PVRT":
        raise ValueError("not a PVRT file: %s" % path)
    ln, typ, w, h = struct.unpack_from("<IIHH", d, pos + 4)
    code = (typ >> 8) & 0xff
    fmt = typ & 0xff
    payload = bytearray(d[pos + 16:])
    if len(payload) >= 12 and payload[-12:-8] == b"MKOO":
        mklen = struct.unpack_from("<I", payload, -8)[0]
        if mklen == 12:
            del payload[-12:]
    return {
        "data": bytes(payload), "w": w, "h": h, "fmt": fmt, "code": code,
    }


# ---- glow helpers ---------------------------------------------------------

def load_mask_rgb(path, size):
    """Binary glow mask sampled at size x size (0/1 bytes)."""
    im = Image.open(path).convert("RGB").resize((size, size), Image.LANCZOS)
    px = im.load()
    out = bytearray(size * size)
    for y in range(size):
        row = y * size
        for x in range(size):
            r, g, b = px[x, y]
            out[row + x] = 1 if max(r, g, b) > 8 else 0
    return out


def make_integral(mask, w, h):
    integ = [0] * ((w + 1) * (h + 1))
    for y in range(h):
        row = 0
        for x in range(w):
            row += mask[y * w + x]
            integ[(y + 1) * (w + 1) + x + 1] = integ[y * (w + 1) + x + 1] + row
    return integ


def bbox_hit(integ, w, h, x0, y0, x1, y1):
    x0 = max(0, min(w - 1, x0))
    y0 = max(0, min(h - 1, y0))
    x1 = max(0, min(w - 1, x1))
    y1 = max(0, min(h - 1, y1))
    if x1 < x0 or y1 < y0:
        return False
    s = (integ[(y1 + 1) * (w + 1) + x1 + 1]
         - integ[y0 * (w + 1) + x1 + 1]
         - integ[(y1 + 1) * (w + 1) + x0]
         + integ[y0 * (w + 1) + x0])
    return s > 0


def decompose_glcmds(glcmds, limit=64):
    out = []
    p = 0
    n = len(glcmds)
    while p < n:
        count = glcmds[p]
        p += 1
        if count == 0:
            break
        fan = count < 0
        c = abs(count)
        if c < 3 or c > limit or p + c * 3 > n:
            p += c * 3
            continue
        verts = []
        for _ in range(c):
            u = struct.unpack("<f", struct.pack("<i", glcmds[p]))[0]
            v = struct.unpack("<f", struct.pack("<i", glcmds[p + 1]))[0]
            x = glcmds[p + 2]
            p += 3
            verts.append((u, v, x))
        if fan:
            idxs = [(0, i, i + 1) for i in range(1, c - 1)]
        else:
            idxs = []
            for i in range(c - 2):
                idxs.append((i, i + 2, i + 1) if (i & 1) else (i, i + 1, i + 2))
        for a, b, cc in idxs:
            out.append((verts[a], verts[b], verts[cc]))
    return out


def make_vertex_weights(md2, m, glow_png, size=128):
    """Naive per-vertex glow weights: a vertex gets 255 if any incident
    triangle's UV bbox touches a glow texel.  Deliberately simple; the
    vertex-weight method is a visual/bleed comparison in the lab."""
    glcmds = struct.unpack_from("<%di" % m["ngl"], md2, m["ofs_glcmds"])
    mask = load_mask_rgb(glow_png, size)
    integ = make_integral(mask, size, size)
    weights = bytearray(m["nxyz"])
    for tri in decompose_glcmds(glcmds):
        (u0, v0, x0), (u1, v1, x1), (u2, v2, x2) = tri
        if min(x0, x1, x2) < 0 or max(x0, x1, x2) >= m["nxyz"]:
            continue
        xa = int(min(u0, u1, u2) * size)
        xb = int(max(u0, u1, u2) * size)
        ya = int(min(v0, v1, v2) * size)
        yb = int(max(v0, v1, v2) * size)
        if bbox_hit(integ, size, size, xa, ya, xb, yb):
            weights[x0] = 255
            weights[x1] = 255
            weights[x2] = 255
    return bytes(weights)


def make_combined_pvr(base_png, glow_png, ref_pvr, pvrtex, tmpdir, tag):
    w, h = ref_pvr["w"], ref_pvr["h"]
    bi = Image.open(base_png).convert("RGB").resize((w, h), Image.LANCZOS)
    gi = Image.open(glow_png).convert("RGB").resize((w, h), Image.LANCZOS)
    out = Image.new("RGBA", (w, h))
    bp = bi.load()
    gp = gi.load()
    op = out.load()
    for y in range(h):
        for x in range(w):
            r, g, b = bp[x, y]
            gr, gg, gb = gp[x, y]
            a = 255 if max(gr, gg, gb) > 8 else 0
            op[x, y] = (r, g, b, a)
    src = tmpdir / (tag + ".png")
    dst = tmpdir / (tag + ".pvr")
    out.save(src)
    cmd = [pvrtex, "-i", str(src), "-o", str(dst),
           "-f", "argb1555", "-c", "256"]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0 or not dst.is_file():
        raise RuntimeError("pvrtex failed for %s: %s %s" %
                           (tag, res.stdout, res.stderr))
    return parse_pvr_file(dst)


class Blob:
    def __init__(self):
        self.data = bytearray()

    def add(self, b):
        while len(self.data) % ALIGN:
            self.data.append(0)
        off = len(self.data)
        self.data += b
        return off


def pack(assets_root, build_dir, pvrtex):
    build_dir.mkdir(parents=True, exist_ok=True)
    blob = Blob()
    models_src = []

    with tempfile.TemporaryDirectory(prefix="pvrlab_pack_") as td:
        tmp = Path(td)
        for name, rel in ROSTER:
            mdir = assets_root / rel
            md2_path = mdir / "tris.md2"
            mc_path = mdir / "tris.mcmd2"
            gm_path = mdir / "tris.glowmask"
            if not md2_path.is_file() or not mc_path.is_file():
                raise FileNotFoundError("missing md2/mcmd2 in %s" % mdir)
            md2 = md2_path.read_bytes()
            mcmd2 = mc_path.read_bytes()
            m = parse_md2(md2)
            mm = parse_mcmd2(mcmd2)
            if m["nxyz"] != mm["nxyz"] or m["nframes"] != mm["nframes"]:
                raise ValueError("md2/mcmd2 mismatch in %s" % mdir)
            mn, mx = md2_bbox(md2, m)
            skins = md2_skins(md2, m)
            if len(skins) > MAX_SKINS:
                raise ValueError("too many skins for %s" % mdir)
            skin_entries = []
            for si, skin in enumerate(skins):
                skin_norm = skin.replace("\\", "/")
                stem = skin_norm.rsplit(".", 1)[0]
                base_png = assets_root / (stem + ".png")
                glow_png = assets_root / (stem + "_glow.png")
                base_pvr_path = assets_root / (stem + ".pvr")
                glow_pvr_path = assets_root / (stem + "_glow.pvr")
                if not base_png.is_file() or not glow_png.is_file():
                    raise FileNotFoundError("missing PNGs for %s" % stem)
                if not base_pvr_path.is_file() or not glow_pvr_path.is_file():
                    raise FileNotFoundError("missing PVRs for %s" % stem)
                base_pvr = parse_pvr_file(base_pvr_path)
                glow_pvr = parse_pvr_file(glow_pvr_path)
                comb_pvr = make_combined_pvr(
                    base_png, glow_png, base_pvr, pvrtex, tmp,
                    "%s_%d_comb" % (name, si))
                weights = make_vertex_weights(md2, m, glow_png)
                skin_entries.append({
                    "name": "%s/%d" % (name, si),
                    "base": base_pvr, "glow": glow_pvr, "comb": comb_pvr,
                    "weights": weights,
                })

            gm = gm_path.read_bytes() if gm_path.is_file() else b"GLMS\x01\x00\x00\x00\x00\x00\x00\x00"
            models_src.append({
                "name": name, "rel": rel, "md2": md2, "mcmd2": mcmd2,
                "glowmask": gm, "bbox_min": mn, "bbox_max": mx,
                "skins": skin_entries,
            })

    font_pvr_path = assets_root / "pics" / "conchars.pvr"
    font_pvr = parse_pvr_file(font_pvr_path)

    # Add all blobs, collecting offsets.
    out_models = []
    for ms in models_src:
        e = {
            "name": ms["name"],
            "md2": blob.add(ms["md2"]),
            "md2_size": len(ms["md2"]),
            "mcmd2": blob.add(ms["mcmd2"]),
            "mcmd2_size": len(ms["mcmd2"]),
            "glowmask": blob.add(ms["glowmask"]),
            "glowmask_size": len(ms["glowmask"]),
            "bbox_min": ms["bbox_min"], "bbox_max": ms["bbox_max"],
            "skins": [],
        }
        for sk in ms["skins"]:
            tex = {}
            for key in ("base", "glow", "comb"):
                p = sk[key]
                off = blob.add(p["data"])
                tex[key] = (off, len(p["data"]), p["w"], p["h"],
                            p["fmt"], p["code"])
            woff = blob.add(sk["weights"])
            e["skins"].append({
                "name": sk["name"], "base": tex["base"],
                "glow": tex["glow"], "comb": tex["comb"],
                "weights": (woff, len(sk["weights"])),
            })
        out_models.append(e)

    font_off = blob.add(font_pvr["data"])
    font_entry = (font_off, len(font_pvr["data"]), font_pvr["w"],
                  font_pvr["h"], font_pvr["fmt"], font_pvr["code"])

    bin_path = build_dir / "lab_assets.bin"
    bin_path.write_bytes(bytes(blob.data))

    # Relative path: works on host and inside the KOSAIO container (the
    # Makefile invokes sh-elf-gcc from this directory).
    incbin = str(bin_path.as_posix())
    asm = (
        "\t.section .rodata,\"a\"\n"
        "\t.global lab_assets_blob\n"
        "\t.global _lab_assets_blob\n"
        "\t.type lab_assets_blob, @object\n"
        "\t.type _lab_assets_blob, @object\n"
        "\t.align 5\n"
        "lab_assets_blob:\n"
        "_lab_assets_blob:\n"
        "\t.incbin \"%s\"\n"
        "\t.global lab_assets_blob_end\n"
        "\t.global _lab_assets_blob_end\n"
        "lab_assets_blob_end:\n"
        "_lab_assets_blob_end:\n"
    ) % incbin
    (build_dir / "lab_assets.S").write_text(asm)

    def tex_expr(t):
        off, sz, w, h, fmt, code = t
        return "{\n\t\t(const uint8_t *)(lab_assets_blob + %d), %d, %d, %d, %d, %d\n\t}" % (
            off, sz, w, h, fmt, code)

    lines = []
    lines.append('#include "lab.h"\n')
    lines.append('extern const uint8_t lab_assets_blob[];\n')
    lines.append('const int lab_num_models = %d;\n' % len(out_models))
    lines.append('const lab_tex_t lab_font_tex = %s;\n' % tex_expr(font_entry))
    lines.append('const lab_model_asset_t lab_models[LAB_MAX_MODELS] = {\n')
    for i, e in enumerate(out_models):
        lines.append('\t{\n')
        lines.append('\t\t"%s",\n' % e["name"])
        lines.append('\t\t(const uint8_t *)(lab_assets_blob + %d), %d,\n' %
                     (e["md2"], e["md2_size"]))
        lines.append('\t\t(const uint8_t *)(lab_assets_blob + %d), %d,\n' %
                     (e["mcmd2"], e["mcmd2_size"]))
        lines.append('\t\t(const uint8_t *)(lab_assets_blob + %d), %d,\n' %
                     (e["glowmask"], e["glowmask_size"]))
        lines.append('\t\t{ %.6ff, %.6ff, %.6ff },\n' % tuple(e["bbox_min"]))
        lines.append('\t\t{ %.6ff, %.6ff, %.6ff },\n' % tuple(e["bbox_max"]))
        lines.append('\t\t%d,\n' % len(e["skins"]))
        lines.append('\t\t{\n')
        for sk in e["skins"]:
            lines.append('\t\t\t{\n')
            lines.append('\t\t\t\t"%s",\n' % sk["name"])
            lines.append('\t\t\t\t%s,\n' % tex_expr(sk["base"]))
            lines.append('\t\t\t\t%s,\n' % tex_expr(sk["glow"]))
            lines.append('\t\t\t\t%s,\n' % tex_expr(sk["comb"]))
            woff, wsz = sk["weights"]
            lines.append('\t\t\t\t(const uint8_t *)(lab_assets_blob + %d), %d\n' %
                         (woff, wsz))
            lines.append('\t\t\t},\n')
        lines.append('\t\t},\n')
        lines.append('\t},\n')
    lines.append('};\n')
    (build_dir / "lab_manifest.c").write_text("".join(lines))

    print("pvrlab: packed %d models, blob %d bytes (%.2f MiB)" %
          (len(out_models), len(blob.data), len(blob.data) / 1048576.0))
    for e in out_models:
        total = e["md2_size"] + e["mcmd2_size"] + e["glowmask_size"]
        for sk in e["skins"]:
            total += sk["base"][1] + sk["glow"][1] + sk["comb"][1] + sk["weights"][1]
        print("  %-8s %7d bytes (%d skins)" % (e["name"], total, len(e["skins"])))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--assets", required=True)
    ap.add_argument("--build", default="build")
    ap.add_argument("--pvrtex", default=os.environ.get("PVRTEX", "pvrtex"))
    args = ap.parse_args()
    pack(Path(args.assets), Path(args.build), args.pvrtex)


if __name__ == "__main__":
    main()
