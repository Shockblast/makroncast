# PLAN: Lightmap Pipeline Optimization — Makroncast

**Status**: Planning only — **DO NOT IMPLEMENT**  
**Target**: Cross-platform (OpenGL PC, OpenGL DC, PVR DC)  
**Author**: Analysis phase (this document for implementation handoff)  
**Date**: 2026-10-24

---

## 1. Executive Summary

Makroncast's lightmap system is already the most advanced among Quake 2 ports analyzed (OG Q2, Bruceleeto, Q2P, Q2DOS, Radquake). It features:
- Unified `R_BuildLightMap` for GL + PVR
- Backface culling in `R_MarkSurfaceLights`
- Full 2D projection AABB culling for dynamic lights
- SH-4 `CPU_Prefetch` in BSP traversal
- Per-frame dynamic light budget (`r_dlights_atlasmax`)
- TBR lightmap copies for tile-based rendering
- Single-shot atlas sealing on PVR (RAM-efficient)
- 16-bit (RGB565) atlas support via `r_lightmap_format`

**Gaps identified** vs. other ports + modern techniques:
1. ❌ **Rotated entity support** for dynamic lights (func_door, func_rotating) — Q2P/Q2DOS have this
2. ❌ **Dirty-rect tracking** for `glTexSubImage2D` / `pvr_txr_load_ex` partial updates
3. ❌ **Split store loop** by byte width (eliminates per-texel branch)
4. ❌ **SH-4 fast reciprocal** (`shz_invf_fsrra`) for overbright rescale
5. ❌ **Lightmap saturation (jitlight)** cvar — artistic control, reduces oversaturation
6. ❌ **PVR vertex lighting fallback** (`PVR_LightVertex`) for OOM maps
5. ❌ **Surface sort by area** before atlas allocation (better packing)
6. ❌ **Fast-path dlight cull** option (Q2P squared-distance test)

---

## 2. Cross-Platform Impact Matrix

| Optimization | OpenGL PC | OpenGL DC (GLdc) | PVR DC | Files Touched |
|--------------|-----------|------------------|--------|---------------|
| Rotated entity dlights | ✅ | ✅ | ✅ | `r_light.c` |
| Dirty-rect upload | ✅ | ✅ | ✅ | `gl_lightmap.c`, `pvr_lightmap.c` |
| Split store loop (bytes=2/4) | ✅ | ✅ | ✅ | `r_light.c` |
| SH-4 fast reciprocal | ❌ | ✅ | ✅ | `r_light.c` (guarded) |
| Lightmap saturation (jitlight) | ✅ | ✅ | ✅ | `r_light.c`, cvar |
| PVR vertex fallback | ❌ | ❌ | ✅ | `pvr_surf.c`, `pvr_lightmap.c` |
| Surface area sort (atlas) | ✅ | ✅ | ✅ | `r_lmatlas.c` / `LM_BeginBuildingLightmaps` |
| Fast-path dlight cull cvar | ✅ | ✅ | ✅ | `r_light.c` |
| SH-4 vectorized RGB565 pack | ❌ | ❌ | ✅ | `pvr_lightmap.c` |
| GPU blit for TBR copies | ✅ | ✅ | ❌ | `gl_lightmap.c` |

**Key**: 
- ✅ = Applicable, implement
- ❌ = Not applicable (arch-specific)
- Files listed are primary; headers/cvars may need updates

---

## 3. Detailed Work Items

### 3.1 🔴 CRITICAL: Rotated Entity Support for Dynamic Lights
**Problem**: `R_AddDynamicLights` uses `currententity->origin` directly. On rotating brush entities (func_door, func_rotating, func_train), dynamic lights appear in wrong position.

**Reference**: Q2DOS `gl_light.c:371-420`, Q2P `gl_light.c:621-642`

**Implementation**:
```c
// In R_AddDynamicLights (r_light.c:409)
qboolean rotated = false;
vec3_t forward, right, up, entOrigin, entAngles, temp, dlorigin;

if (currententity->angles[0] || currententity->angles[1] || currententity->angles[2]) {
    rotated = true;
    VectorCopy(currententity->origin, entOrigin);
    VectorCopy(currententity->angles, entAngles);
    AngleVectors(entAngles, forward, right, up);
}

for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++) {
    // ...
    VectorCopy(dl->origin, dlorigin);
    VectorSubtract(dlorigin, entOrigin, dlorigin);
    if (rotated) {
        VectorCopy(dlorigin, temp);
        dlorigin[0] = DotProduct(temp, forward);
        dlorigin[1] = -DotProduct(temp, right);
        dlorigin[2] = DotProduct(temp, up);
    }
    // Use dlorigin for fdist, impact calculations
}
```

**Platforms**: All (GL PC, GL DC, PVR DC) — shared `r_light.c`  
**Risk**: Low — isolated to one function, well-tested pattern in other ports

---

### 3.2 🔴 CRITICAL: Split Store Loop by Byte Width
**Problem**: `R_BuildLightMap` store loop (lines 667-762) branches on `bytes == 2` per texel. Prevents SIMD, hurts SH-4.

**Reference**: Bruceleeto `gl_light.c:664-695` (direct RGB565 loop)

**Implementation**: Split into two separate loops:
```c
// r_light.c:R_BuildLightMap — after dynamic lights added (line ~665)
if (bytes == 2) {
    // === 16-bit path: direct RGB565 pack, NO gamma LUT (matches Bruceleeto) ===
    uint16_t *dest16 = (uint16_t *)dest;
    stride -= smax;  // 16-bit stride adjustment
    bl = s_blocklights;
    for (i = 0; i < tmax; i++, dest16 += stride) {
        for (j = 0; j < smax; j++) {
            r = Q_ftol(bl[0]); g = Q_ftol(bl[1]); b = Q_ftol(bl[2]);
            CLAMP(r, 0, 255); CLAMP(g, 0, 255); CLAMP(b, 0, 255);
            *dest16++ = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
            bl += 3;
        }
    }
} else {
    // === 32-bit path: existing gamma LUT + minlight + RGBA8 ===
    stride -= (smax << 2);
    bl = s_blocklights;
    for (i = 0; i < tmax; i++, dest += stride) {
        for (j = 0; j < smax; j++) {
            r = Q_ftol(bl[0]); g = Q_ftol(bl[1]); b = Q_ftol(bl[2]);
            // ... existing clamping, max-channel, rescale, minlight LUT, gamma LUT
            dest[0] = pal_gammatable[r];
            dest[1] = pal_gammatable[g];
            dest[2] = pal_gammatable[b];
            dest[3] = (byte)a;
            dest += 4;
            bl += 3;
        }
    }
}
```

**Note**: PVR always calls with `bytes=4` (packs to RGB565 at upload), so PVR uses 32-bit path. GL 16-bit mode (`r_lightmap_format 1`) uses 16-bit path.

**Platforms**: All — shared `r_light.c`  
**Risk**: Medium — verify 16-bit visual parity (no gamma in 16-bit matches Bruceleeto/GLdc behavior)

---

### 3.3 🔴 CRITICAL: SH-4 Fast Reciprocal for Overbright Rescale
**Problem**: Division `255.0F / max` in overbright rescale (lines 719-727) is ~30 cycles on SH-4.

**Reference**: Bruceleeto `gl_light.c:728` uses `shz_invf_fsrra`

**Implementation**:
```c
// r_light.c:R_BuildLightMap — in 32-bit store loop
if (max > 255) {
#ifdef __sh__
    float t = 255.0f * shz_invf_fsrra((float)max);  // ~7 cycles
#else
    float t = 255.0f / max;
#endif
    r = (int)(r * t);
    g = (int)(g * t);
    b = (int)(b * t);
    a = (int)(a * t);
}
```

**Guard**: Wrap in `#ifdef __sh__` or runtime CPU feature check.  
**Platforms**: GL DC, PVR DC (SH-4 only)  
**Risk**: Low — guarded, numerically equivalent

---

### 3.4 🟠 HIGH: Dirty-Rect Tracking for Dynamic Lightmap Uploads
**Problem**: `LM_UploadBlock(true)` uploads full height = max allocated row (line 117-127). Most frames only a few surfaces have dlights.

**Reference**: Standard GL optimization; Makroncast already tracks per-surface `light_s`, `light_t`, `smax`, `tmax`.

**Implementation**:

**GL Path** (`gl_lightmap.c`):
```c
// Add to gllightmapstate_t (gl_lightmap.c or header):
int dirty_min_s, dirty_min_t, dirty_max_s, dirty_max_t;
qboolean dirty_valid;

// In LM_InitBlock: reset
gl_lms.dirty_valid = false;
gl_lms.dirty_min_s = BLOCK_WIDTH; gl_lms.dirty_min_t = BLOCK_HEIGHT;
gl_lms.dirty_max_s = 0; gl_lms.dirty_max_t = 0;

// In LM_CreateSurfaceLightmap (when surf->dlightframe == r_framecount):
if (surf->dlightframe == r_framecount) {
    if (!gl_lms.dirty_valid) {
        gl_lms.dirty_min_s = surf->light_s;
        gl_lms.dirty_min_t = surf->light_t;
        gl_lms.dirty_max_s = surf->light_s + smax;
        gl_lms.dirty_max_t = surf->light_t + tmax;
        gl_lms.dirty_valid = true;
    } else {
        gl_lms.dirty_min_s = MIN(gl_lms.dirty_min_s, surf->light_s);
        gl_lms.dirty_min_t = MIN(gl_lms.dirty_min_t, surf->light_t);
        gl_lms.dirty_max_s = MAX(gl_lms.dirty_max_s, surf->light_s + smax);
        gl_lms.dirty_max_t = MAX(gl_lms.dirty_max_t, surf->light_t + tmax);
    }
}

// In LM_UploadBlock(true):
if (dynamic && gl_lms.dirty_valid) {
    int w = gl_lms.dirty_max_s - gl_lms.dirty_min_s;
    int h = gl_lms.dirty_max_t - gl_lms.dirty_min_t;
    if (w > 0 && h > 0) {
        glTexSubImage2D(GL_TEXTURE_2D, 0,
            gl_lms.dirty_min_s, gl_lms.dirty_min_t,
            w, h, data_fmt, data_type,
            gl_lms.lightmap_buffer[buffer] + 
            (gl_lms.dirty_min_t * BLOCK_WIDTH + gl_lms.dirty_min_s) * gl_lightmap_bytes);
    }
} else if (dynamic) {
    // Fallback: current full-height upload
}
```

**PVR Path** (`pvr_lightmap.c`):
```c
// In PVR_LM_AllocDynamic: track dirty rect per dynamic atlas
// In PVR_LM_UploadDynamic: partial pvr_txr_load_ex with sub-rect
// Note: pvr_txr_load_ex supports sub-rect via src pointer + stride?
// If not, may need to pack only dirty region to temp buffer.
```

**Platforms**: GL PC, GL DC, PVR DC  
**Risk**: Medium — PVR `pvr_txr_load_ex` sub-rect support needs verification

---

### 3.5 🟠 HIGH: Surface Area Sort Before Atlas Allocation
**Problem**: Current allocation order = BSP surface order. Large surfaces fragmented across atlases → more atlases → more VRAM/state changes.

**Implementation**:
```c
// In LM_BeginBuildingLightmaps (gl_lightmap.c:224) / PVR equivalent:
// Collect surfaces first, sort by area descending, then allocate

typedef struct { msurface_t *surf; int area; } surf_sort_t;

surf_sort_t *sorted = Mem_AllocTagged(numsurfaces * sizeof(surf_sort_t), TAG_TEMP);
int count = 0;
for (i = 0; i < mod->numsurfaces; i++) {
    msurface_t *surf = mod->surfaces + i;
    if (surf->texinfo->flags & (SURF_SKY|SURF_TRANS33|SURF_TRANS66|SURF_WARP)) continue;
    sorted[count].surf = surf;
    sorted[count].area = surf->extents[0] * surf->extents[1];
    count++;
}
qsort(sorted, count, sizeof(surf_sort_t), 
    [](const void* a, const void* b) { return ((surf_sort_t*)b)->area - ((surf_sort_t*)a)->area; });

for (i = 0; i < count; i++) {
    LM_CreateSurfaceLightmap(sorted[i].surf);
}
Mem_Free(sorted);
```

**Platforms**: All — both `LM_BeginBuildingLightmaps` (GL + PVR)  
**Risk**: Low — allocation order doesn't affect correctness, only packing efficiency

---

### 3.6 🟠 HIGH: SH-4 Prefetch in R_AddDynamicLights Inner Loop
**Problem**: Inner loop over `smax × tmax` luxels has poor cache behavior.

**Reference**: Bruceleeto `gl_light.c:495` uses `SHZ_PREFETCH(pfBL + 3)`

**Implementation**:
```c
// r_light.c:R_AddDynamicLights — inner loop (line ~487)
for (t = 0, ftacc = 0; t < tmax; t++, ftacc += 16) {
    td = (int)(local[1] - ftacc);
    if (td < 0) td = -td;

    // Prefetch next row's blocklights
    CPU_Prefetch(pfBL + 3 * smax);  

    for (s = 0, fsacc = 0; s < smax; s++, fsacc += 16, pfBL += 3) {
        // ... existing
    }
}
```

**Platforms**: GL DC, PVR DC (SH-4 only) — guard with `#ifdef __sh__`  
**Risk**: Low — hint only, no behavior change

---

### 3.7 🟢 MEDIUM: Lightmap Saturation (jitlight) Cvar
**Problem**: Over-saturated lightmaps on high `gl_modulate` / overbright. No artistic control.

**Reference**: Q2P `gl_light.c:743-750, 896-900` — `gl_lightmap_saturation` cvar

**Implementation**:
```c
// New cvar in gl_cvar.c:
cvar_t *gl_lightmap_saturation;

// In R_BuildLightMap (32-bit store loop):
float sat = gl_lightmap_saturation->value;
if (sat < 0.0f) sat = 0.0f;
if (sat > 1.0f) sat = 1.0f;

// After clamping r,g,b to 0-255, before max-channel detect:
float lum = r * 0.33f + g * 0.34f + b * 0.33f;
r = r * sat + lum * (1.0f - sat);
g = g * sat + lum * (1.0f - sat);
b = b * sat + lum * (1.0f - sat);
// Then continue with max-channel, rescale, minlight, gamma
```

**Default**: `1.0` (no change). `0.0` = grayscale lightmaps. `0.5` = desaturated.

**Platforms**: All — shared `r_light.c`, cvar in GL module  
**Risk**: Low — purely artistic, backward compatible

---

### 3.8 🟢 MEDIUM: Fast-Path Dynamic Light Culling Cvar
**Problem**: Full 2D AABB projection cull (current) is precise but expensive (sqrtf, minlight radius). Low-budget frames need faster cull.

**Reference**: Q2P `R_MarkLights:286-332` — squared distance to clamped center

**Implementation**:
```c
// New cvar: r_dlight_fastcull (default 0)
// In R_MarkSurfaceLights (r_light.c:41):
if (r_dlight_fastcull && r_dlight_fastcull->value) {
    // Q2P fast path: project light center, clamp to surface extents, squared dist
    vec3_t impact;
    float local[2], s, t, dist2;
    float maxdist = (light->intensity - DLIGHT_CUTOFF) * (light->intensity - DLIGHT_CUTOFF);
    
    impact[0] = light->origin[0] - surf->plane->normal[0] * dist;
    impact[1] = light->origin[1] - surf->plane->normal[1] * dist;
    impact[2] = light->origin[2] - surf->plane->normal[2] * dist;
    
    local[0] = DotProduct(impact, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
    local[1] = DotProduct(impact, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];
    
    s = local[0]; if (s < 0) s = 0; else if (s > surf->extents[0]) s = surf->extents[0];
    s = local[0] - s;
    t = local[1]; if (t < 0) t = 0; else if (t > surf->extents[1]) t = surf->extents[1];
    t = local[1] - t;
    
    dist2 = s*s + t*t + dist*dist;
    if (dist2 >= maxdist) continue;
} else {
    // Existing full AABB projection cull (lines 62-94)
}
```

**Platforms**: All — shared `r_light.c`  
**Risk**: Low — cvar-gated, fallback to precise cull

---

### 3.9 🟢 MEDIUM: PVR Vertex Lighting Fallback (PVR_LightVertex)
**Problem**: When lightmap atlases OOM (heavy maps like `power2`), PVR falls back to unlit/white vertices. Looks broken.

**Reference**: QuakeSpasm DC `PVR_LightVertex()` — samples static lightmap at vertices, accumulates lightstyles + dlights

**Implementation** (new file `pvr_lightvertex.c` or in `pvr_surf.c`):
```c
// Called per surface in vertex path (when pvr_lm_resident == 0 || pvr_lightmaps->value == 0)
void PVR_LightVertex(msurface_t *surf, pvr_vertex_t *verts, int numverts) {
    if (!surf->samples) return;  // Fullbright
    
    int smax = (surf->extents[0] >> 4) + 1;
    int tmax = (surf->extents[1] >> 4) + 1;
    int stride = smax * 3;
    byte *lightmap = surf->samples;
    
    // Accumulate lightstyles
    vec3_t lightsum = {0, 0, 0};
    for (int maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != 255; maps++) {
        lightstyle_t *ls = &r_newrefdef.lightstyles[surf->styles[maps]];
        lightsum[0] += ls->rgb[0] * ls->white;
        lightsum[1] += ls->rgb[1] * ls->white;
        lightsum[2] += ls->rgb[2] * ls->white;
    }
    
    for (int v = 0; v < numverts; v++) {
        // Compute lightmap UV for this vertex
        float s = DotProduct(verts[v].xyz, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3];
        float t = DotProduct(verts[v].xyz, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3];
        
        int ds = (int)(s - surf->texturemins[0]) >> 4;
        int dt = (int)(t - surf->texturemins[1]) >> 4;
        ds = CLAMP(ds, 0, smax - 1);
        dt = CLAMP(dt, 0, tmax - 1);
        
        byte *lm = lightmap + (dt * stride + ds * 3);
        float r = lm[0] * lightsum[0] * (1.0f/255.0f);
        float g = lm[1] * lightsum[1] * (1.0f/255.0f);
        float b = lm[2] * lightsum[2] * (1.0f/255.0f);
        
        // Add dynamic lights (reuse R_AddDynamicLightsVertex logic if exists)
        // ...
        
        // Apply to vertex color (modulate with texture)
        verts[v].argb = PACK_COLOR(r, g, b);
    }
}
```

**Platforms**: PVR DC only  
**Risk**: Medium — new code path, needs integration with `pvr_surf.c` draw paths

---

### 3.10 🟢 MEDIUM: SH-4 Vectorized RGB565 Pack (PVR Upload)
**Problem**: `PVR_LM_UploadAtlas` scalar pack loop (lines 262-265) — 16K pixels × 2 = 32K iterations per atlas.

**Implementation**: Use SH-4 FTRV or SIMD to pack 2 pixels per iteration:
```c
// pvr_lightmap.c:PVR_LM_UploadAtlas
// Option A: FTRV matrix multiply (pack 4 pixels at once?)
// Option B: Unrolled loop with 2 pixels per iteration
for (k = 0; k < pixels; k += 2) {
    uint32_t p1 = *(uint32_t*)(rgba + k * 4);
    uint32_t p2 = *(uint32_t*)(rgba + k * 4 + 4);
    // Extract RGB, pack to RGB565 via shifts
    // Store as uint32_t to packed buffer (2x uint16_t)
}
```

**Platforms**: PVR DC only  
**Risk**: Medium — verify packed output matches scalar exactly

---

### 3.11 🔵 NICE: GPU Blit for TBR Lightmap Copies
**Problem**: `LM_UploadBlock(false)` re-uploads same buffer to `MAX_LIGHTMAP_COPIES` textures (lines 144-157). CPU→GPU bandwidth waste.

**Implementation**: If `GL_EXT_copy_texture` or core `glCopyTexSubImage2D`:
```c
if (gl_config.tilerendering && buffer != 0 && GLAD_GL_EXT_copy_texture) {
    for (i = 1; i < MAX_LIGHTMAP_COPIES; i++) {
        R_Bind(gl_state.lightmap_textures + (MAX_LIGHTMAPS * i) + texture);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, BLOCK_WIDTH, BLOCK_HEIGHT);
    }
    return;  // Skip CPU upload
}
```

**Platforms**: GL PC, GL DC  
**Risk**: Low — extension check, fallback to current path

---

### 3.12 🔵 NICE: Partial Dynamic Atlas Update (PVR)
**Problem**: `PVR_LM_UploadDynamic` re-packs + re-uploads entire 128×128 atlas every frame.

**Implementation**: Track dirty rect in dynamic atlas (like GL dirty-rect), only pack/upload changed blocks.

**Platforms**: PVR DC  
**Risk**: Medium — `pvr_txr_load_ex` sub-rect support uncertain

---

## 4. File Modification Summary

| File | Work Items | Platform |
|------|------------|----------|
| `src/backends/video/refresh/r_light.c` | 3.1, 3.2, 3.3, 3.6, 3.7, 3.8 | All |
| `src/backends/video/gl/gl_lightmap.c` | 3.4, 3.5, 3.11 | GL PC, GL DC |
| `src/backends/video/pvr/pvr_lightmap.c` | 3.4, 3.5, 3.10, 3.12 | PVR DC |
| `src/backends/video/pvr/pvr_surf.c` | 3.9 | PVR DC |
| `src/backends/video/refresh/r_lmatlas.c` | 3.5 (helper) | All |
| `src/backends/video/gl/gl_cvar.c` | 3.7 (cvar), 3.8 (cvar) | GL PC, GL DC |
| `src/backends/video/pvr/pvr_cvar.c` | 3.8 (cvar mirror) | PVR DC |

---

## 5. Testing Checklist (for Implementer)

### Functional Correctness
- [ ] Rotated func_door + dynamic light → light moves with door
- [ ] Rotated func_rotating + dynamic light → light rotates with entity
- [ ] `r_lightmap_format 0` (32-bit) → visual parity with current
- [ ] `r_lightmap_format 1` (16-bit) → no gamma, matches Bruceleeto
- [ ] `gl_lightmap_saturation 0.0` → grayscale lightmaps
- [ ] `gl_lightmap_saturation 1.0` → current behavior
- [ ] `r_dlight_fastcull 1` → fewer surfaces marked, no visual artifacts
- [ ] PVR vertex fallback (`pvr_lightmaps 0`) → static shadows visible on vertices
- [ ] TBR lightmap copies (`gl_tilerendering 1`) → no flickering
- [ ] Dynamic light upload → only dirty region updated (check with `r_speeds`)

### Performance (Measure on Target HW)
- [ ] `R_BuildLightMap` cycles (SH-4) — target: -15% vs baseline
- [ ] Dynamic lightmap upload bandwidth — target: -80% vs full upload
- [ ] Atlas count on `base1.bsp`, `power2.bsp` — target: -1 to -2 atlases
- [ ] PVR atlas pack time — target: -50% vs scalar
- [ ] Frame time with 4 dynamic lights — target: -10% vs baseline

### Regression Tests
- [ ] Map load: `base1`, `base2`, `power2`, `fact1`, `biggun`
- [ ] `vid_restart` → `R_RebuildWorldLightmaps` works
- [ ] Map change → no lightmap leaks/corruption
- [ ] `r_lightmap_format` change + `vid_restart` → correct format
- [ ] Multitexture on/off → correct rendering

---

## 6. Implementation Order (Suggested)

| Phase | Items | Rationale |
|-------|-------|-----------|
| **1** | 3.1, 3.2, 3.3 | Critical correctness + core perf, shared code |
| **2** | 3.4, 3.5 | High impact upload/packing, both renderers |
| **3** | 3.6, 3.7, 3.8 | SH-4 hints + artist cvars + fast-path option |
| **4** | 3.9, 3.10 | PVR-specific quality + perf |
| **5** | 3.11, 3.12 | Nice-to-have GPU optimizations |

---

## 7. Notes for Implementer

### SH-4 Guards
Use `#ifdef __sh__` or `#if defined(__sh__) && defined(RENDERER_PVR)` for SH-4-specific code.  
Makroncast already has `arch_sh4.h` with `CPU_Prefetch`, `shz_invf_fsrra`, etc.

### Cvar Registration
- GL cvars → `gl_cvar.c` (registered in `GL_RegisterCVars`)
- PVR cvars → `pvr_cvar.c` or shared in `r_cvar.c` if renderer-agnostic
- `r_dlight_fastcull`, `gl_lightmap_saturation` → shared (in `r_light.c`)

### Memory Allocation
- Dirty-rect tracking: add to existing state structs (`gllightmapstate_t`, PVR statics)
- Surface sort: temporary allocation in `LM_BeginBuildingLightmaps` (freed before return)

### PVR `pvr_txr_load_ex` Sub-Rect
Verify KOS docs: `pvr_txr_load_ex` takes `src_ptr`, `dst_ptr`, `w`, `h`, `stride`?  
If stride supported → dirty-rect upload trivial. If not → pack dirty region to temp buffer first.

### TBR Lightmap Copies
`gl_config.tilerendering` is set in `gl_cvar.c` via `gl_tilerendering` cvar.  
Current code uploads to `MAX_LIGHTMAP_COPIES` textures (indices `MAX_LIGHTMAPS * i + texture`).  
GPU blit only works if source texture is bound — bind atlas 0, copy to copies.

---

## 8. References

- **Makroncast source**: `src/backends/video/refresh/r_light.c`, `gl_lightmap.c`, `pvr_lightmap.c`
- **Q2P**: `/home/daniel/Documents/projects/q2_sourceports/quake2-q2p/ref_gl/gl_light.c`
- **Bruceleeto**: `/home/daniel/Documents/projects/q2_sourceports/quake2-bruceleeto/ref_gl/gl_light.c`
- **Q2DOS**: `/home/daniel/Documents/projects/q2_sourceports/q2dos/ref_gl/gl_light.c`
- **Radquake**: `/home/daniel/Documents/projects/q2_sourceports/Radquake5.0/r_light.c` (Quake 1, reference only)
- **Analysis docs**: `IA/analisis-rendimiento-gl.md`, `IA/analisis-comparativo-quakespasm-dc.md`, `IA/inventario-buffers-makroncast.md`

---

## 9. Sign-Off

**Reviewed by**: [Next chat / implementer]  
**Approved**: [ ] Yes  [ ] No — see comments  
**Priority adjustments**: _______________

---

> **REMINDER**: This is a **planning document only**. Do not modify any source files.  
> Implementation should be done in a separate session with this plan as reference.