# PLAN: Glow Optimization — Makroncast

**Status**: P3 authorized 2026-11-25 — P3 in progress (engine + baker done,
awaiting HW measurement); rest planning-only
**Target**: PVR DC primary (GL/GLdc inherit the asset-side parts)
**Author**: Analysis phase (this document for implementation handoff)
**Date**: 2026-11-25

---

## 1. Executive Summary

Glow (additive `ONE/ONE` overlays from `<name>_glow` twin textures, `r_glow`
default 1) costs **~6.3 ms of a ~20.4 ms frame in base1** and **~5 ms of a
~23.2 ms frame in security** (debug build, Flycast). It was the second-largest
cost after the world lightmap multiply. The cost IS vertex-bound: per-draw
CPU work (record + re-walk + re-transform + emit). State changes measured
~free (P2: binds 84→2, time unchanged).

## 1. Task List (ordered by priority — reviewed 2026-11-25)

P0 = diagnostics, do first (cheap, zero risk, de-risk everything below).
P1+ = implementation, in order. Each reports `metrics_dump` A/B on the
same viewpoint before/after.

- [x] **P0-D1. Split record timers** (`PVR_RecordAliasGlow`,
  `pvr_alias.c:146`): `R_GlowSnapAlloc` around `Z_TagMalloc`,
  `R_GlowSnapCopy` around `CPU_Memcpy32`. DONE 2026-11-25, awaiting HW run.
- [x] **P0-D2. Distinct-`glow_image` counter** in `PVR_DrawWorldGlow`
  (`pvr_surf.c`, `R_GlowImgs` = distinct images bound per frame, both
  loops; reset per call). DONE 2026-11-25, awaiting HW run.
- [x] **P0-D3. Coverage script (offline)**:
  `stuff/tools/python/model/glow_coverage.py` (stdlib only; parses MCMD2
  AND legacy MD2 geometry — cook keeps MD2 when MCMD2 would expand, e.g.
  `minelite/light1`). DONE 2026-11-25, run over staging:

  D3 results (threshold 8, staging PNGs): **4314/37578 tris with glow
  (11.5%) ⇒ mask would skip ~88.5% of flush prims.** Highlights:
  barrels 4.3%, soldier 1–7% across 6 skins, v_bfg 46% (worst offender),
  flash/explode/black 100% (tiny additive models, correct). Incidental:
  `minelite/light1/base.pcx` has NO `base_glow` twin at runtime (its
  `skin_glow.png` is orphaned) — those lights are flares, not glow skins;
  orphan `_glow.png`s are disc-only waste, never uploaded.

  D1 results (security, 7 glows): `R_GlowSnapAlloc 1.834 (7)` = 0.26 ms
  per `Z_TagMalloc`, `R_GlowSnapCopy 0.112 (7)` = 0.016 ms per memcpy.
  **malloc dominates the record 16:1** (debug ramcast canaries). Decision:
  frame-local linear pool kills the whole 1.83 ms regardless of mask; mask
  additionally shrinks copy + flush. (Note: with `r_glow 0` both timers go
  stale — inner timers, same one-level-down effect; counters at 0 prove
  nothing ran.)
  D2 results (security): **`R_GlowImgs 2`** — 84 world glow polys share
  just 2 distinct images. Grouping by `glow_image` (P2) removes ~80
  bind+flush per frame. P2 CONFIRMED, no longer conditional.
- [ ] **P1. LOD + per-frame cap on entity glows** (distance/screen-area
  cull, cap 4-6, largest first). Return now ~0.15-0.2 ms per capped glow
  (post-mask/pool; was 0.5-0.7). Still the only item that deletes whole
  draws and bounds the worst case. Keep hysteresis; viewmodel out of the
  cap.
- [x] **P2. World glow grouping — RE-IMPLEMENTED 2026-11-25 for user
  testing** (collect-then-submit, one bind+flush per image; `R_GlowImgs`
  counts the groups). NOTE: HW measured 0.635 → 0.635 ms with binds
  84 → 2 — state changes cost nothing (FlushState cache absorbs runs);
  the 0.6 ms is per-vert re-transform + emit. Reverted once for that
  reason; restored verbatim at user request. If the new tests confirm
  no gain, revert again and treat world glow as vertex-bound (only
  LOD/distance cull would move it).
- [x] **P3-engine. Masked glow walk (PVR)** DONE 2026-11-25, compiles:
  sidecar format `GLMS v1` (`./mkdc cook --glowmask`; per skin: count +
  `(u,v float, xyz u16)` tri soup in glcmd winding order), `glowmask_t` in
  `model_t` (`r_shared.h`), `Mod_LoadGlowMask`/`Mod_GlowMaskTris`
  (`models.c`, validated, hunk-resident), call sites in `r_model.c` (both
  MCMD + MD2 paths), record-skip + `PVR_WalkAliasGlowMasked` + fast-path
  dispatch (`pvr_alias.c`), `.glowmask` rides `sync --mcmd2/--md2` + CDI.
  GLdc keeps the legacy redraw (PVR first).
  Bake 2026-11-25: 62 sidecars, 4304 glow tris, **152 KB total staging**
  (worst: boss1 26.5, black 22.8, hover 21.2 KB); per-map residency is the
  loaded-models subset (tens of KB vs ~10 MB HunkPool). `modellist` shows
  per-model `+NB mask` and a MASK totals line (grand total included).
  HW 2026-11-25 (security, same viewpoint): `R_GlowEmit` 3.25 → 1.08 ms,
  flush prims 558 → 132 (`R_AliasPrims` 1194 → 744 = 612 base + 132 glow,
  exact), glow bill on/off 5.98 → 3.86 ms (**−2.1 ms**). Record untouched
  (`R_GlowSnapAlloc` 1.88 still there — pool is P4).
- [x] **P4-pool. Frame-local snapshot pool** DONE 2026-11-25, compiles
  (HW: StaticPool too small → moved to HunkPool, see below): named buffer
  `pvr_glow_pool` (TAG_RENDERER, `Mem_BufferCreate`, no raw statics),
  worst case precalculated per map (`S_max` = max `num_xyz`*16 over loaded
  glow-capable alias models, walk once per `registration_sequence`;
  pool = 16 slots × S_max, 16B-aligned bump, rewind in
  `PVR_AliasGlowsReset`). Hunk island is transient (wiped per map), so
  recreate is find-then-destroy (never touch a dead handle). Overflow
  records and pool-creation failure fall back to `Z_TagMalloc` (flag
  `pooled` in the queue entry; frees filtered accordingly). New counters
  `R_GlowPool` (pooled) / `R_GlowPoolMiss` (fallback). Static untouched;
  hunk typical +~230 KB of ~10 MB.
  HW 2026-11-25: pool creado (`16 slots x 936 verts`, 234 KB), `R_GlowPool`
  7/7, `R_GlowPoolMiss` ausente (= 0), `R_GlowSnapAlloc` desaparece del dump
  (cero llamadas), `R_AliasEmit` 5.78 → 3.87 ms (**−1.9 ms**, exacto).
  Render con glow 20.92 → 18.92 ms. Bill restante ~2.0 ms = flush 1.07 +
  mundo 0.63 + copy 0.11 + xform.
- [x] **P5. Prefetch en masked walk — REVERTED 2026-11-25.** Medido en
  security: `R_AliasXform` 0.246 → 0.348 ms (+40%), `R_GlowEmit` +0.1 ms.
  El transform no estaba limitado por caché (snapshot en L1); el prefetch
  solo añadió instrucciones al loop. Hipótesis falsada, código retirado.
- [x] **REJECTED. PT-list glow** (2026-11-25, structural, no texture work
  needed to decide). Three independent kills:
  1. List discipline: each TA list opens once per scene in HW order
     (`PVR_ListBegin`, `pvr_backend.c:152`); reopening is silently dropped.
     PT glow mid-frame would close TR and **erase every later TR pass**
     (flash, blob shadows, water, particles, flares).
  2. HW order is OP → TR → PT (`pvr_main.c:242`): the only legal PT slot
     (end of frame) overdraws all translucents — flares sit exactly on
     glow fixtures (19 in security), water stops occluding lamps.
  3. The alternative slot (before any TR) lets the `DST_COLOR` lightmap
     multiply darken the glow → kills the fullbright invariant.
  Plus: PT cannot beat TR on measured costs anyway (vertex-bound flush,
  ~free state changes). Do not revisit without a full frame redesign.
- [ ] **D4. Split `PVR_SubmitGlowPoly` timers** (UV gather vs transform vs
  clip+emit). Decide whether open problem #4 (share the lightmap
  multiply's transformed verts — same TR pass, new header, white color)
  is viable: only if transform dominates. Lesson applied: instrument
  before implementing.
- [ ] **Stripify baked soup (optional, small)**. Verified in code: the
  masked walk emits 3 verts/tri and transforms once per unique xyz
  (`s_maskseen` guard — already optimal, no index cache needed). Baker
  could chain adjacent tris into strips (~30% fewer emitted verts), but a
  fixed ~0.04 ms/draw overhead (7 draws ≈ 0.28 of 1.08 ms) caps the gain
  at ~0.2 ms. Low priority vs P1/D4.
- [ ] **PARKED. Fullbright baking**: valid only for high-coverage fixtures
  (>60% glow texels); destroys the door-strip effect in dark halls; saves
  little lightmap (few polys excluded). `g_v` vertex-weight mode likewise
  deprioritized: at ~0.15 ms/glow the bleed risk isn't worth it.

---

## 2. Measured Baseline (do not lose)

Debug build, Flycast, console open (~0.6 ms of `SCR_2D` is the console itself;
close it for final numbers). `SV_Frame ~0.01 ms` idle (godmode/notarget).

### 2.1 base1 (Outer Base)

| Dump | CL | Render | AliasEmit | GlowEmit | WorldGlow | Shadows |
|---|---|---|---|---|---|---|
| base (`glow 1`) | 22.01 | 20.45 | 7.59 (14) | 4.33 (9 / 5620v) | 0.04–0.08 | 0.46 |
| `glow 0` | 18.03 | 14.14 | 5.67 (14) | 0.00 | 0.04 | 0.46 |
| `shadows 0` | 21.49 | 19.96 | 7.57 (11*) | 4.26 | 0.08 | 0.00 |
| `drawent 0` | 8.40 | 6.83 | — (stale) | 0.00 | 0.09 | 0.00 |
| restore | 22.01 | 20.43 | 7.59 (14) | 4.34 | 0.08 | 0.46 |

(*) 11 entities in that dump vs 14 elsewhere — something left the PVS.
Clean comparisons are base ↔ glow0 ↔ restore.

Key derivation: **glow total ≈ 6.3 ms** = `GlowEmit 4.33` direct + `~1.9 ms`
hidden inside the base pass (`AliasEmit` 7.59 → 5.67 with glow off =
`PVR_RecordAliasGlow` + snapshot `Z_TagMalloc`/`memcpy` + per-glow MVP setup
overhead). Per glowing entity ≈ 0.47–0.48 ms.

World floor with entities off: `DrawWorld 2.9` + `WorldLightmap 2.75` +
`Flares 0.75` + `ViewModel 0.7` ≈ 6.8 ms render.

### 2.2 security (Grid Control — glow-heavy)

| Timer | security | base1 |
|---|---|---|
| `R_RenderFrame` | 23.21 | 20.45 |
| `R_AliasEmit` (17) | 5.49 | 7.59 (14) |
| `R_GlowEmit` (7 / 4376v) | 3.27 | 4.33 (9 / 5620v) |
| `R_WorldGlow` (80 polys / 448v) | **0.60** | 0.04–0.08 |
| `R_WorldLightmap` (252 surfs) | **6.07** | 2.75 (274 surfs) |
| `R_BrushEmit` (10) | 1.01 | 0.40 (2) |
| `R_Flares` (19 quads) | 1.67 | 0.77 (4) |
| `R_EntLightmap` (5 setup, 8 dyn) | 0.36 | 0.00 |

Per-glow-entity cost was stable across maps (~0.47 ms pre-mask).
`R_WorldGlow` 0.60 ms for 448 verts ⇒ measured **vertex-bound, not
state-change dominated** (P2: binds 84→2 with zero time change; the
`FlushState` cache already absorbs runs). ~1.3 µs/vert including
re-transform + emit. Note `R_WorldLightmap` 6.07 ms
for 252 surfs vs 2.75 ms for 274 in base1 — adjacent suspect (per-page state
changes / dynamic entries), out of scope here but shares the TR budget.

### 2.3 security A/B, glow on vs off (same viewpoint, relayed 2026-11-25)

`R_RenderFrame` 23.21 → 17.48 ms (**−5.73 ms, 25% of the frame**).
17 entities / 19 flares / 252–254 world surfs both sides.

| Componente | on | off | Δ |
|---|---|---|---|
| `R_GlowEmit` (7 draws) | 3.268 | 0.001 | **+3.27** |
| `R_AliasEmit` (record + snapshot) | 5.485 | 3.804 | **+1.68** |
| `R_WorldGlow` | 0.604 | 0.046 | **+0.56** |
| `R_AliasXform` | 0.245 | 0.137 | +0.11 |
| `R_Flares` (same 19 quads) | 1.674 | 1.398 | +0.28 (single-sample noise, not attributed) |

Derived, both maps combined:

- Snapshot+record ≈ 0.21–0.24 ms/entity, map-independent (1.92/9 base1,
  1.68/7 security) ⇒ fixed per-entity cost (`Z_TagMalloc` + `memcpy`),
  candidate for split timers (malloc vs memcpy) and for a frame-local
  linear pool.
- `R_AliasXform` call counts confirm the re-transform: 23 = 14 + 9 with
  glow, 14 without (base1). Re-transform ≈ 0.15 ms, small.
- `R_AliasPrims` 1194 (on) vs 636 (off); Δ 558 = `R_GlowVertsA`
  parenthetical (558). Metric semantics (verified in code): per-prim
  counters report sum in the value and call count in parentheses
  (`metrics.c` persistent counters; `pvr_alias.c:376–380` counts per prim
  in the SHARED walk, so `R_AliasPrims` includes glow prims). Glow
  re-emits 88% of base prims here (76% in base1, 753 of 985) ⇒ mask gain
  ≈ uncovered fraction, must be measured per model first.
- `R_WorldLightmap` 6.07 (on) vs 6.16 (off) ⇒ independent of glow; owns
  35% of the no-glow frame; needs its own investigation (not this plan).
- `R_WorldGlow` floor 0.046 ms with `r_glow 0` is the chain-consumption
  walk (see §6.7) — not free to delete.

### 2.3 Fixes already landed (verified in these dumps)

- Stale-timer bug: `Metrics_Begin` was *after* the `if (!r_drawentities)
  return` early-out, so `r_drawentities 0` showed frozen values
  (`R_DrawEntities 6–8 ms` ghost). Fixed by moving `Begin` before the
  early-out + `End` on the exit path: `pvr/pvr_alias.c:1062–1077`
  (`PVR_DrawEntitiesOnList`), `:1088–1102` (`PVR_DrawViewModel`),
  `gl/gl_main.c` (`R_DrawEntitiesOnList`).
- Blob shadows bypassed `r_drawentities` (direct `PVR_DrawAliasModel` call
  from the shared dispatcher). Gated in `refresh/r_shadows.c`
  (`R_DrawBlobShadows` returns early when `!r_drawentities`).
- Shadows measured 0.46–0.58 ms — **not** the hog. Verified: with
  `drawentities 0`, 5 shadow emits total 0.09 ms.

---

## 3. How Glow Works Today

### 3.1 Effect definition (must be preserved or knowingly approximated)

Re-draw of the SAME geometry with ONLY the glow texture, blend `ONE/ONE`,
full-bright white vertex colors (no lighting, no lightmap), depth-tested
against opaque depth (GEQUAL on PVR, coplanar redraw must pass). Scope:
opaque entities + world only — translucent, warp/liquid (`SURF_DRAWTURB`),
and custom player skins (`skin != NULL`) excluded (GL parity).

### 3.2 Asset convention

- `GetGlowImage()` (`textures/loader.c:610`): strips extension, appends
  `_glow.wal` pseudo-name, loads via normal `find_image` (DDS on PC, PVR on
  DC). Returns NULL when absent — **most surfaces/skins have no glow twin**.
- Entities: `model_t.glowskins[MAX_MD2SKINS]` (`refresh/r_shared.h:451`),
  per skin at load (`models/models.c:748 Mod_ResolveGlowSkins`).
- Brush: `mtexinfo_t.glow_image` per texinfo at load (`models/models.c:1017`,
  also `refresh/r_model.c:599`, `refresh/r_mcbsp.c:438`).

### 3.3 PVR entity glow (`pvr/pvr_alias.c`) — the expensive path

TA constraint: hardware renders OP (depth-write) → TR (no depth write,
autosorted) → PT. Opening TR early poisons later opaque submits, so entity
glow cannot submit inline; it records in OP, flushes in TR
(`R_RenderFrame`, `pvr/pvr_main.c:181–309`; flush order: world lightmap →
entity lightmaps → dlights → `PVR_DrawWorldGlow` → `PVR_DrawAliasGlows`
(`:270`) → flash → shadows → water → particles → flares → polyblend).

- Record (`:645–664`): only if `r_glow` on, entity opaque, `skin == NULL`,
  `glowskins[skinnum]` resident in VRAM. `PVR_RecordAliasGlow()` (`:146`)
  copies the entity + heap-snapshots lerped verts (`s_lerp`, `num_xyz*4`
  floats, `Z_TagMalloc(TAG_RENDER_TEMP)` + `CPU_Memcpy32` — MCMD slots 0/1
  are clobbered by later entities). Queue cap 256 (`PVR_ALIAS_GLOW_MAX`),
  overflow keeps base only.
- Flush (`PVR_DrawAliasGlows` `:833`, per item `PVR_DrawAliasGlowOne`
  `:691`): per glow re-does full entity MVP setup (incl. weapon path),
  `ListBegin(TR)`, ONE/ONE, MODULATE, bind glow, `FlushState()`, then fast
  path swaps `s_lerp` to the snapshot and re-walks the FULL glcmd list
  (`PVR_WalkAliasGlcmds(hdr, NULL, 0, white=1)` — re-transform + re-emit
  everything, `R_GlowSnap == R_GlowDraw` in practice); OOM fallback re-decodes
  (~4 ms/glow, never observed). Restores world matrix + culling per item.

### 3.4 PVR world + brush-entity glow (`pvr/pvr_surf.c:1505`)

Walks the per-image `texturechain` (rebuilt every frame by the shared walk)
plus deferred entity list `s_lm_ent_*`; per surface with resident
`glow_image` (animated frame aware): bind + `FlushState` + `PVR_SubmitGlowPoly`
(`:1335`: per-poly UV gather, white pack, `PVR_EmitPoly`). TR opens lazily.

### 3.5 GL reference (no TA constraint, second draw inline)

Entities `gl/gl_mesh.c:582–646`, world `gl/gl_surf.c:1084,1232`:
`glBlendFunc(GL_ONE, GL_ONE)` + white + no lightmap, immediately after base.

---

## 4. Cost Breakdown (where the ~6 ms goes)

1. TR flush re-walk: full glcmd walk + FTRV per unique vert + prim emit,
   per glowing entity (~4.3 ms / 9 in base1).
2. Hidden base-pass overhead (~1.9 ms): snapshot malloc + `memcpy` of
   ~620 verts/entity, second MVP setup. (Derived, not directly timed.)
3. Per-glow state: `SetupEntityMatrices` + `ListBegin(TR)` + bind + full
   `FlushState()` per draw.
4. World: per-surface bind + flush dominates (~7.5 µs/poly in security).

NOT costs: MCMD decode (pool hits, <1 ms), snapshot OOM fallback (never
fires), shadows (0.5 ms), `R_WorldGlow` in low-glow maps.

---

## 5. Proposals (from Claude consultation 2026-11-25, reviewed)

### 5.1 Entity triangle mask — biggest gain, safe by construction [STEP 3]

At skin-glow resolve (`Mod_ResolveGlowSkins`) or via offline `.glowmask`
tool: per triangle, test whether its UV bbox in the glow texture contains
texels above threshold; store passing triangles + unique verts used. Glow
covers eyes/lamps/screens (typically 10–25% of tris) ⇒ 4–10x flush saving.
BBox may over-include (perf only), never wrongly excludes with a conservative
threshold. Empty mask ⇒ skip record entirely (also implements "no twin, no
work"). Needs decoded glow pixels at load.

### 5.2 Transformed-vert replay pool [STEP 4, most invasive]

View matrix is identical between OP and TR of one frame, so the repeated
`SetupEntityMatrices` + FTRV is 100% redundant. Record post-transform
(clip-space x, y, 1/w) or already-packed TA verts for mask verts into a
frame-reset linear pool in the base pass; TR flush becomes header + replay
via SQ with white color. Caveats: hook the post-clip output (or drop glow
for near-clipped prims — rare, invisible on eyes/lamps); pool sizing vs
16 KB D-cache; TA EOL discipline preserved.

### 5.3 Budget + LOD [STEP 1 — do first]

Distance/screen-area cull per glow + cap (e.g. 4–6/frame, largest first).
Few lines, bounds the worst case immediately.

### 5.4 Cheap vertex-weight mode (optional, visual check required)

Precompute per-vert glow weight `g_v`; base pass emits
`lerp(light, white, g_v)`. No second pass. Loses additive overbright, may
bleed on low-poly meshes. Candidate "cheap mode" for small/distant models.

### 5.5 World: pre-filtered list + one bind per glow_image [STEP 2]

World glow surfaces are a STATIC set: mark them during the world walk into a
visible-only glow list (PVS-filtered), iterate only that in TR (kills the
full texturechain scan), grouped by `glow_image` (chain per glow image built
at map load) with one bind/flush per group. Unify the brush-entity loop
(`s_lm_ent_*`) into the same grouping so doors don't pay separate binds.
Also: skip `FlushState` when the header didn't change; cache compiled PVR
header per glow image; precompute UV gather + white pack at load (per frame
only xyz transform remains).

### 5.6 Fullbright baking for high-coverage fixtures [PARKED]

Offline `base+glow` texture, drawn fullbright in OP, excluded from lightmap
multiply. Valid ONLY for high-coverage surfaces (light panels). REJECTED as
general solution: destroys the effect on doors with light strips in dark
hallways (glow decorativo + dark base contrast). If ever pursued: offline
coverage measurement per `<name>_glow` (>~60% ⇒ bake, else additive path),
plus prefix/list overrides. Side benefit would be small lightmap-multiply
savings, not the goal.

### 5.7 PT-list glow [REJECTED 2026-11-25 — structural, see §1]

Superseded: no correct slot exists in this frame design (list discipline +
HW order + multiply interaction), and PT cannot beat TR on the measured
(vertex-bound) costs anyway.

---

## 6. Constraints Any Implementation Must Respect

1. ONE/ONE over lit base, depth-tested (GEQUAL, coplanar must pass);
   opaque-only scope (translucent / warp / custom skins excluded).
2. PVR: never open TR before all OP submitted; every strip EOL-terminated;
   TR writes no depth; avoid per-frame heap churn (current snapshot
   malloc+memcpy is part of the 1.9 ms).
3. Do all cheap rejection BEFORE expensive work (most models/surfaces have
   no glow twin — residency check first).
4. SH-4: float-only math in render paths (FPSCR.PR=1 + FTRV/FIPR hazard),
   stream working sets (D-cache 16 KB), FTRV already hoisted to one per
   unique vert (`PVR_WalkAliasGlcmds`, `pvr_alias.c:333`).
5. Metrics to beat (debug Flycast): `R_GlowEmit 4.33 (9)`, `+1.9 ms` hidden
   in `R_AliasEmit`, `R_GlowVertsA 5620`; per-glow-entity ~0.5 ms.
6. Absolute numbers are debug-build-on-emulator; RATIOS transfer to real HW,
   `memcpy`/SQ/cache behavior may differ — validate final changes on real
   Dreamcast hardware.
7. `image->texturechain` chains are built (append-only) by the shared world
   walk (`refresh/r_world.c:249-250`) and the ONLY place cleared on PVR is
   the world-glow pass (`pvr/pvr_surf.c:1551`, which runs even with
   `r_glow 0` — that is the 0.046 ms floor). Naively skipping the whole
   walk when glow is off would leave stale surfaces appended frame after
   frame (multiply re-submits them; depth masks most of it but TA budget is
   wasted). Any walk-skip must preserve or relocate the NULL-sweep — for
   0.046 ms, leave it alone.

---

## 7. Diagnostics Backlog (cheap, do before implementing)

1. **Split record timers** in `PVR_RecordAliasGlow` (`pvr_alias.c:146`):
   one timer around `Z_TagMalloc`, one around the `CPU_Memcpy32`. Decides
   between mask-limited snapshot (helps both) vs frame-local linear pool
   (kills malloc entirely, snapshots stay full-size).
2. **Distinct-`glow_image` counter** in `PVR_DrawWorldGlow`: count binds
   (== surfaces today) vs distinct images. Few distinct (5-10) ⇒ sort/group
   by image (5.5) wins big; ~80 distinct ⇒ skip 5.5, the per-poly emit is
   the cost.
3. **Coverage script (offline, zero engine risk)**: for each model with a
   `_glow` twin, % of glcmd triangles whose UV bbox hits a non-black texel.
   Inputs: plain MD2s (glcmd + UV + skin names — do NOT parse `.mcmd2`,
   use the unpack sources) + staging PNG glows (pre-VQ, `ASSETS_DIR`;
   decoding VQ codebooks is unnecessary work). Output predicts mask gain
   per model; implement the mask only where coverage is low. Same scan
   yields per-vert `g_v` weights for the far-LOD mode for free.

## 8. Verification Protocol

Same map + same viewpoint (paused, `notarget`/`godmode` where applicable),
console dumps compared pairwise:

1. `r_glow 1` → `metrics_dump` (baseline)
2. `r_glow 0` → `metrics_dump` (total glow bill)
3. Change under test → `metrics_dump`
4. Restore + `metrics_dump` (symmetry check against 1)

Watch `R_GlowEmit`, `R_AliasEmit` delta, `R_WorldGlow`, `R_GlowVertsA/W`,
`R_GlowDraw/Snap`. Keep `r_shadows`/`r_flare` constant; note entity counts
(`R_AliasEmit (N)`) — PVS changes invalidate the comparison.

---

## 10. Bench Log (before/after, same-viewpoint pairs only)

Intra-session on/off deltas are the clean comparisons (entity counts drift
15–17 between sessions as monsters wander). All debug Flycast, console open.

### base1 (Outer Base)

| # | Condición | CL | Render | AliasEmit (N) | GlowEmit | WorldGlow |
|---|---|---|---|---|---|---|
| 1 | base `glow 1` | 22.01 | 20.45 | 7.59 (14) | 4.33 | 0.04–0.08 |
| 2 | `r_glow 0` | 18.03 | 14.14 | 5.67 (14) | 0.00 | 0.04 |
| 3 | `r_shadows 0` (+glow on) | 21.49 | 19.96 | 7.57 (11*) | 4.26 | 0.08 |
| 4 | `r_drawentities 0` | 8.40 | 6.83 | — (stale) | 0.00 | 0.09 |
| 5 | restore | 22.01 | 20.43 | 7.59 (14) | 4.34 | 0.08 |

(*) 11 entities — something left the PVS; 1↔2↔5 is the clean A/B.
**Glow bill base1: 20.45 − 14.14 = 6.3 ms** (4.33 flush + ~1.9 record).

### security (Grid Control)

| # | Condición | Render | AliasEmit (N) | GlowEmit | WorldGlow | Prims (base+glow) |
|---|---|---|---|---|---|---|
| 6 | pre-mask, glow on | ~23.2 | 5.49–7.59 (14–17) | 3.27 | 0.60 | 1194 = 636+558 |
| 7 | pre-mask, glow off | ~17.3–17.5 | 3.80 | 0.00 | 0.05 | 636 |
| 8 | **P3 mask**, glow on | 20.63 | 5.65 (15) | **1.08** | 0.63 | **744 = 612+132** |
| 9 | **P3 mask**, glow off | 16.77 | 3.52 | 0.00 | 0.04 | 612 |
| 10 | **P4 pool**, glow on | **18.92** | **3.87** (17) | 1.07 | 0.63 | 768 |
| 11 | P2 grouped test | — | — | — | 0.635 → **0.635** | (binds 84→2) |
| 12 | P5 prefetch test | — | Xform 0.246 → **0.348** | 1.07 → 1.17 | — | — |

Bill del glow en security: **5.98 (#6−#7) → 3.86 (#8−#9, máscara, −2.1)**.
#10 no tiene pareja glow-off en su sesión (17 entidades vs 15 en #9), así
que 18.92 − 16.77 mezcla dos efectos; el ~2.0 ms por componentes (flush
1.1 + mundo 0.6 + copy 0.1 + xform tras pool) es la cifra fiable.
P2: sin cambio (revertido). P5: peor (revertido).

---

## 9. Fresh-Eyes Handoff (state of the hunt + open problems)

For whoever picks this up next (human or Claude). Read §1 first — this is
the "what's left to invent" companion.

### Where the glow bill stands (security, debug Flycast, all verified A/B)

Started at ~6.0 ms/frame: flush 3.3 + record 1.9 (1.8 malloc) + world 0.6.
Now at ~2.0 ms/frame: flush 1.1 (P3 mask) + record 0.1 (P4 pool kills the
malloc) + world 0.6 + xform 0.1. Remaining is almost entirely *unavoidable
per-vertex emission of tris that genuinely glow* — every idea below must
remove WORK (fewer tris/verts/entities), not reorganize it.

### Proven dead (with evidence, do not re-propose without new data)

- **World-glow grouping** (P2): binds 84→2, time 0.635→0.635. Cost is
  per-vert re-transform + emit, not state (`FlushState` cache already
  absorbs runs). Reverted.
- **Prefetch in masked walk** (P5): Xform 0.246→0.348 ms. Snapshots live
  in L1; extra instructions only. Reverted.
- **PT-list glow**: no legal slot (list discipline + HW order + multiply
  interaction — §1). Rejected, not parked.
- **Palette-bank sharing**: DC assets are truecolor (rgb565/VQ); banks
  serve only UI/procedurals, 3 custom slots. Rejected.
- **Fullbright baking as a general solution**: destroys door-strip glow in
  dark halls (the effect's whole point).

### Open problems (ranked by expected return)

1. **P1 LOD + cap** (not implemented): distance/screen-area cull + cap
   4–6, largest first. Only remaining idea that deletes whole draws
   (~0.15–0.2 ms per capped glow at current costs).
2. **Adjacent, bigger than glow: `R_WorldLightmap` 6.1 ms** in security
   (252 surfs vs 2.75 ms for 274 in base1 — per-surface cost 2.4x).
   Independent of glow (6.07 on vs 6.16 off). Proposed next step, mirroring
   D1: a diagnostic plan with internal multiply timers (lightmap UV,
   per-page binds, style updates, dynamic uploads) before touching anything.
   Solving it frees more than the entire remaining glow bill.
3. **Vertex-weight far mode** (§5.4, untested): DEPRIORITIZED 2026-11-25 —
   at ~0.15 ms/glow the bleed risk on low-poly meshes isn't worth it.
4. Share the multiply's transformed verts with the world-glow pass (same
   TR pass, new header, white color — no blend fusion, just shared geometry
   work). Conditional on **D4**: only viable if transform dominates
   `PVR_SubmitGlowPoly`. Marked hard, high value (~0.5 ms if cracked).

### Hard constraints cheat-sheet (violating any of these broke a past attempt)

- TA lists open once per scene, HW order OP → TR → PT; reopening is
  silently dropped (`PVR_ListBegin`, `pvr_backend.c:152`).
- TR writes no depth, autosorts; multiply is a framebuffer DST_COLOR
  product (anything drawn before it gets darkened, including PT).
- FlushState caches on (texture, list, VRAM) — repeated binds are ~free;
  don't "optimize" state without measuring (see P2).
- Snapshot verts fit L1; access is streaming — cache tricks need proof
  of misses first (see P5).
- SH-4: float-only in render paths (FPSCR.PR=1 + FTRV/FIPR hazard),
  no `1u << i` for i ≥ 32, D-cache 16 KB (streaming ok, caching working
  sets past it is not — measured net-zero).
- Metrics timers go stale with zero calls (display keeps last value);
  persistent counters show true per-frame zeros — trust counters.
- Debug Flycast ratios transfer to HW; absolutes don't. Validate on
  real Dreamcast before calling anything done.
