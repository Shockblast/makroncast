# MCMD2 — Makroncast Compressed MD2 · Spec v1

Lossless container for MD2 animation frames (id Tech 2, Quake II).
Goal: −30/−40% RAM/disk on animated models with bit-exact
reconstruction. All little-endian. No entropy compression: only
sequential intra-group DPCM + variable-width VLC.

## Idea

MD2 frames are grouped by name (`walk01..walk06` → group `walk`).
Within each group, the first frame is stored absolute and the rest as
**deltas against the previous frame of the group** (sequential DPCM, like
ADPCM but over vertex bytes). Each delta component carries a
variable-length code by magnitude. `lightnormalindex` is stored with
1 bit if it repeats the reference frame's, 1+8 bits if it changes.

Measured over 124 animated Quake II MD2s: 15.91 → 10.41 MB (−34.6%).

## Layout

```
Header (fixed, 68 B = 17 u32):
  u32 magic      = 'MCMD' (0x444D434D)
  u32 version    = 1
  u32 num_xyz, num_st, num_tris, num_glcmds, num_frames, num_groups
  u32 num_skins, skinwidth, skinheight
  u32 ofs_skins, ofs_groups, ofs_framedir
  u32 ofs_st, ofs_tris, ofs_glcmds, ofs_end

Skins:      num_skins × 64 B (names, copied from the MD2)
Groups:     num_groups × { char name[16]; u32 first; u32 count; }
              first/count = indices in original frame order.
              Frames [first, first+count) belong to the group.
              Each group is ONE contiguous run: if a name reappears
              later on (e.g. `attak1xx` … `attak3xx` in boss3/rider),
              it opens another group with the same name. The decoder
              integrates over a contiguous range from first.
Framedir:   num_frames × u32 (absolute offset of the frame record)
Geometry:   st (num_st × 4 B), tris (num_tris × 12 B),
            glcmds (num_glcmds × 4 B) — verbatim copies of the MD2.
Frames:     variable records (see below).
```

## Frame record

```
u8  kind              0 = ABS (group head), 1 = SEQ (delta)
float scale[3]        (12 B)
float translate[3]    (12 B)
if ABS: u8 raw[num_xyz*4]      (v0,v1,v2,lni per vertex, like MD2)
if SEQ: u32 nbits
        u8  bits[ceil(nbits/8)] (MSB-first packed)
```

SEQ stream, per vertex `v` in order (reference = previous
already-decoded frame of the group):

```
dx = vlc(), dy = vlc(), dz = vlc()
vert[v] = ref[v] + (dx,dy,dz)   (arithmetic over bytes 0..255)
flag = bit()
lni[v] = (flag == 0) ? ref_lni[v] : u8()
```

VLC codes (two's complement, inclusive ranges):

```
delta == 0        : `0`
-8..7             : `10`  + 4 bits
-32..31           : `110` + 6 bits
rest (-255..255) : `111` + 9 bits
```

## Version 3 / aligned SH-4 layout

`version = 3` keeps all v1/v2 compression/layout semantics but makes every
frame record readable directly by a 16-bit aligned load on SH-4 (no scratch
copy, no unaligned access):

- Header: same 17 u32 (68 B) + one u32 `flags` at offset 68
  (`bit0 = QGRID`: group-unified grid like v2; `0` = per-frame grids like
  v1). `ofs_skins` and the rest of the section offsets therefore start at
  offset 72. `flags` must not carry other bits.
- Groups: 48 B if `QGRID` (same as v2), else 24 B (same as v1).
- Records: all frame record offsets in `framedir` are even, each record
  starts with:
  `u8 kind`, `u8 pad = 0`;
  - `QGRID`: `kind==0` raw verts at `+2`; `kind==1` `u32 nbits` at `+2`,
    bits at `+6`.
  - non-QGRID: `6 * float scale/translate` (24 B) at `+2`; raw verts (ABS)
    at `+26`; for SEQ `u32 nbits` at `+26`, bits at `+30`.
- Bitstream: packed MSB-first exactly like v1/v2, zero-padded to an even
  number of bytes, then stored as byte-swapped 16-bit words: a little-endian
  `uint16_t` load yields `(stream_byte0 << 8) | stream_byte1`. The record
  length includes that padding (always even).
- `nbits` is still the exact useful bit count; padding bits are zero.
  Decoders read at most `ceil(nbits / 16)` words; overread is an error.

## Version 2 / Q profile (bounded lossy)

`version = 2` = the whole file uses unified per-group quantization:

- The group entry becomes 48 B:
  `{ char name[16]; u32 first; u32 count; float qscale[3]; float qtrans[3]; }`
  `qscale = (max-min)/255` per axis over the group's union box in
  world units (if an axis is degenerate, `qscale = 1.0`, exact).
  `qtrans` = box minimum.
- The frame record carries NO own `scale/translate`:
  `u8 kind` + (ABS: `raw[num_xyz*4]` | SEQ: `u32 nbits + bits`).
  Deltas are computed on the unified grid (requantized with
  `round` + clamp 0..255). The decoder returns the group's
  `qscale/qtrans`.
- Extra measured saving: ~24 B × num_frames + better VLC fit (~+5–8%,
  ~40% total). Worst measured error: 0.8 world u (typical ~0.1 u).
- `verify` in v2 does no memcmp: it reports max world error and fails if
  it exceeds the cap (`--maxerr`, default 1.0 u).
- The encoder `--q` does NOT force Q: it builds v1 and v2 and keeps the
  best **per file** (no format changes). Q loses when there is
  large motion with changing bboxes (weapons, rider): the v1 grid
  adapts per frame and the coarse union inflates the deltas. Measured:
  32 files pick Q, 166 v1; total 34.9% (v1 alone: 32.7%).
- Parked micro-opt: `scale/translate` in float16 (−12 B/frame, ~2%
  catalog). Not worth the conversion code; revisit if RAM demands it.

## Rules

- Frame order is the MD2 original. Each group's `first`
  points at an ABS; every non-head is SEQ.
- `nbits` counts useful bits; byte padding is zero.
- Decoding frame N requires integrating from its group head
  (O(distance) cost). Sequential playback = 1 step per frame.
- If the resulting MCMD2 ≥ the original MD2, cook must keep the MD2
  (there are 4–5 tiny models where VLC expands, e.g. `deadbods/dude`).
- v1 does not touch geometry, skins or glcmds: the saving comes only
  from frames (~92–97% of the file in practice).
- Grids are bounds: the engine reads per-frame (v1) / per-group (v2)
  scale/translate as the model bbox without decoding verts. World is
  `tr + byte*sc` with byte in [0,255], so every frame is contained in
  its grid by construction. Encoders must preserve this: v1 grids stay
  the tight MD2 ones (exact except degenerate tool-quirk frames, which
  only cull marginally less), v2 grids stay the group union box.
  Gate: `make boundcheck-check` (160/160 shipped files contained).
