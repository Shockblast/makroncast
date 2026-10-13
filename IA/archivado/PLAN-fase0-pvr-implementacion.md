# Plan de Implementación: Fase 0 - Render PVR Nativo (POC)

## Objetivo

Un build `BUILD_TYPE=pvr` que dibuje el **mundo brush** (mayor coste de fill + lightmap) con PVR puro,
suficiente para validar viabilidad, rendimiento y el pipeline cámara/clipping/store-queues antes de
comprometer el resto del renderer. El POC incorpora desde el día 1 los dos elementos que convierten el
port en una ruta probada (no un experimento arriesgado): **near-plane clipping** y **iluminación
por-vértice** (ambos tomados de QuakeSpasm-DC, que funciona end-to-end).

**Resultado**: un binario `makroncast_dc_pvr_debug.bin` que renderiza el BSP del mundo con PVR puro,
sin GLdc ni SDL2 video, usando sh4zam para la cámara (FTRV) y store-queues para la geometría.

---

## Arquitectura del POC

```
ref.h (R_Init, R_RenderFrame, R_EndFrame, etc.)
  │
  ├── gl_main.c  →  GLdc → PVR  (BUILD_TYPE=gl)
  │
  └── pvr_main.c →  PVR directo  (BUILD_TYPE=pvr)  ← NUEVO
       ├── pvr_backend.c  (PVR/display init, frame lifecycle, list ordering)
       ├── pvr_rmath.c    (matrices GL → XMTRX, transform + 1/w)
       ├── pvr_context.c  (poly-header cache: blend/env/txr/list → pvr_poly_hdr)
       ├── pvr_alloc.c    (allocator VRAM, OOM fallback)
       ├── pvr_image.c    (upload VQ + paletted 8bpp via pvr_txr_load)
       ├── pvr_clip.c     (near-plane clipping — OBLIGATORIO)
       └── pvr_surf.c     (world brush: per-vertex lighting + PVR_EmitPoly)
```

**Clave**: `ref.h` declara funciones directas (sin vtable), así que solo UN renderer puede enlazarse
a la vez. El build PVR **reemplaza** los archivos GL con equivalentes PVR. No hay switch runtime:
`makroncast_dc_gldc.bin` (fallback) y `makroncast_dc_pvr.bin` coexisten en el mirror (build-time).

**Referencia implementada**: cada módulo tiene su homólogo probado en
`q2_sourceports/quakespasm-dc/Quake/pvr_*.c`. Úsalo como fuente de verdad antes de escribir el nuestro.

---

## Decisiones técnicas del POC (derivadas de QuakeSpasm-DC)

| Decisión | Valor | Por qué |
|---|---|---|
| `pvr_init_params` | `{BINSIZE_8, 0, BINSIZE_8, 0, BINSIZE_8}`, `vertex_buf_size=4096*256` (1MB), `dma_enabled=0`, `fsaa=0`, `autosort_disabled=0`, `opb_overflow=2` | Store-queues validados (no DMA); autosort del HW; bins 8-palabra + 2 sets OPB para que las texturas full-res quepan en 8MB VRAM retail. |
| Init display | `vid_init(vid_check_cable(), PM_RGB565)` | Cable-aware 640x480; `vid_init` moderno, no `vid_set_mode`. |
| Cámara | MVP desde `R_SetPerspective`/`R_SetupGL` existentes → XMTRX | Evita el bug frustum-render ≠ frustum-cull (bordes pop). |
| Geometría | `pvr_dr_target`/`pvr_dr_commit` (store queues) | Sin listas de vértices en RAM principal (a diferencia de GLdc). |
| Near-plane | `pvr_clip.c`: test `w>=z+eps`, strip all-visible, clip de aristas | Sin esto un vértice tras la cámara cuelga el TA (hard reboot). |
| Lightmaps | Iluminación por-vértice desde `surf->samples` (1 solo pase `MODULATE`) | Elimina texturas de lightmap, segunda pasada y multitexture. |
| Depth | `PVR_DEPTHCMP_GEQUAL`; write en OP/PT, disable en TR | La PVR ordena por `1/w` (más cerca = mayor). |
| Culling | `PVR_CULLING_NONE` | Winding de Quake y PVR no normalizados; no confiar en back-face. |
| VRAM | `pvr_alloc.c` (bitmask 2KB-blocks) + OOM → color-only | GLdc asigna internamente; el renderer nativo necesita su propio pool. |
| Texturas | VQ blobs → `pvr_txr_load` directo; WAL M8 → 8bpp paletted opcional | VQ: el `vq_data` del `.pvr` es el blob exacto; M8: mitad de VRAM. |

---

## Rescate de código OpenGL específico de Dreamcast (no descartar)

Parte del código GL actual está escrito para GLdc/PVR y se adapta directamente; no es código muerto.
Inventario para el port (path actual → adaptación PVR):

| Código GL-DC | Dónde | Adaptación a PVR |
|---|---|---|
| Paleta (`R_SetTexturePalette`, `R_SetTexturePaletteInternal`) | gl_image.c:232, 246 | `glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_EXT)` → `pvr_set_pal_format(PVR_PAL_ARGB1555)` + `pvr_set_pal_entry()` en 4 bancos. El pipeline `pal_current_rgba` ya existe en `r_palette.c`. |
| Texturas 8bpp indexed (`GL_COLOR_INDEX8_EXT`) | gl_image.c R_Upload8 path paletted (:1115) | → `pvr_txr_load_ex(indices, vram, w, h, PVR_TXRLOAD_8BPP)` + `PVR_TXRFMT_PAL8BPP` (mitad VRAM). Reutilizar la lógica paletted-vs-16bpp. |
| VQ (`glCompressedTexImage2DARB`/`SubImage2DARB` two-step) | textures/pvr.c LoadPVR/LoadDT | → `pvr_txr_load(vq_data, ...)` directo. **El parser PVRT/DcTx se reutiliza; solo cambia el sink de upload.** |
| Raw RGB stride / NPOT (`glTexImage2D` + `GL_TEXTURE_TWIDDLE_KOS`) | textures/pvr.c LoadDT no-VQ | → `pvr_txr_load` + `PVR_TXRFMT_RGB565/ARGB1555/ARGB4444` + `PVR_TXRFMT_NONTWIDDLED`. |
| 2D video raw (`gl_raw_texnum`, `vid_buffer_indexed/rgb`) | gl_draw.c R_DrawStretchRaw (:437) | → scratch VRAM + quad en lista PT; `bits==8` mapea a paletted. |
| Dither 8x8 POT | gl_draw.c R_DrawDitherScreen (:380) | Constante rescatada; upload + quad PT. |
| `DC_MIN_TEX_SIZE 8` y `NextPOT` | gl_image.c:147, 159 | **Rescatar tal cual**: la PVR exige POT ≥ 8x8. |
| 9 stubs GL (`glPolygonMode`, `glAlphaFunc`, `glPixelStorei`, `glPointSize`, `glHint`, `glPointParameterf/v`, `glClearStencil`, `glStencilMask`) | display/header/qgl.h:34-41 | `glAlphaFunc` → lista PT (punch-through). Puntos → quads. Stencil → drop. PolygonMode/pixelstore/hint → no-op. |
| `gl_config.multitexture = false` en DC | gl_main.c:1577 | Desaparece: iluminación por-vértice (un solo pase `MODULATE`). |
| `gl_tex_solid_format = GL_RGBA` en DC | gl_image.c:170 | Muere: formato explícito por textura en PVR. |
| Registro `qGL_TextureID` | textures/pvr.c extern | Muere: `image_t` lleva `pvr_vram`/`pvr_fmt`. |
| Capture 1024x1024 | gl1_draw.c | Descarte (3MB VRAM, causa de crash). |
| `GL_ZERO/GL_SRC_COLOR` modulate | gl_draw.c dither, gl_surf.c | = `PVR_BLEND_DESTCOLOR` src + `PVR_BLEND_ZERO` dst (solo si se usan lightmaps-textura). |

---

## Nota: fallback de formatos en fs_api (loader.c simplificado)

`fs_api.c FS_LoadFileInternal` tiene ahora una tabla de fallbacks por plataforma
(`.pcx→.pvr`, `.wal→.pvr`, `.tga→.pvr`, `.wav→.adpcm`, `.bsp→.mcbsp`):

- Solo `.bsp→.mcbsp` usa `can_load=true` (sirve los bytes; `Mod_ForName` detecta `MCB1`).
- Los de textura/sonido usan `can_load=false`: **no sirven los bytes** (devuelven -1 en
  cargas); solo afectan a consultas de tamaño. El dispatch PVR del texture loader
  (`R_LoadImage` → `LoadPVR`) sigue siendo quien carga las texturas cocinadas.
- Se eliminó del dispatch el intento `.dt` (redundante: el atlas UI carga `.dt` directo
  vía `gl_atlas.c`; `LoadDT` en el build PVR devuelve NULL).

**Opción B (futuro, si se quiere unificar por la FS):** cambiar esos fallbacks a
`can_load=true` y hacer que `LoadWal`/`LoadPCX` detecten el magic `PVRT`/`DcTx` para
despachar al parser PVR → entonces `R_LoadImage` se reduce a llamar al loader base y se
elimina la dispatch manual. Riesgo moderado; no tocar el F0 que ya funciona.

## Frontera base compartida / pvr submission

**Modelo (quakeSpasm)**: la lógica agnóstica del renderer se comparte; **solo la submission se
reemplaza**. En quakeSpasm la lógica vive en módulos neutrales (`r_world.c`, `r_brush.c`); en
Makroncast está dentro de archivos `gl_*`, así que la frontera se define explícitamente:

| Lógica | Dónde vive hoy | GL calls | En el build PVR |
|---|---|---|---|
| Loader MCB1 → `msurface_t` + `glpoly_t` | `gl_mcbsp.c` | **0** | **Compartido** (`PVR_LOADER_OBJS_`) |
| Loader BSP + submodelos | `gl_model.c` | **1** | **Compartido** (el GL call se stubbea bajo `#ifdef RENDERER_PVR`) |
| Build `glpoly_t` (`LM_BuildPolygonFromSurface`) | `gl_lightmap.c:198` | **0** | **Compartido** |
| Upload lightmap (`LM_UploadBlock`) | `gl_lightmap.c:83` | ~10 | **Solo gl** — con per-vertex la PVR no la necesita; `#ifdef RENDERER_PVR` → no-op |
| PVS walk + draw world | `gl_surf.c:1148 R_RecursiveWorldNode` | ~30 | **walk propio en pvr_surf.c** (F0) → **mark/draw compartido** (F1) |
| Submission world | `gl_buffer.c` (`glDrawElements:287`) | — | `pvr_surf.c` + `pvr_*` (store-queues) |

**Corrección de atribución**: `R_RecursiveWorldNode` **NO está en `r_cull.c`** — está en
`gl_surf.c:1148` (camina y dibuja inline). `r_cull.c` solo aporta `R_CullBox`/`R_SetFrustum`/
`R_AreaVisible` (agnóstico, ya en `REFRESH_MANAGER_OBJS_`).

**No se linka en el build PVR** (submission GL): `gl_surf.o`, `gl_buffer.o`, `gl_image.o`,
`gl_draw.o`, `gl_mesh.o`, `gl_warp.o`, `gl_atlas.o`, `gl_flare.o`, `gl_light.o`, `gl_scrap.o`,
`gl_main.o`, `gl_cvar.o`.

**Anti fork-drift**: los loaders se **comparten** (una sola copia). El walk de pvr_surf.c es
temporalmente propio en F0 y se unifica en F1 con el refactor mark/draw, de modo que `gl_surf.c` y
`pvr_surf.c` consumen las mismas chains.

---

## Archivos a crear

### 1. `src/backends/video/pvr/pvr_main.c` — Entry point del renderer PVR

Implementa todas las funciones `R_*` de `ref.h`:

```c
// Lifecycle
qboolean R_Init(void);           // PVR_Backend_Init() (vid_init + pvr_init) + sh4zam init
void     R_Shutdown(void);       // PVR_Backend_Shutdown() → pvr_shutdown()
int      R_PrepareForWindow(void); // no-op (no SDL window)
int      R_InitContext(void *win); // no-op (PVR no necesita contexto GL)
void     R_ShutdownContext(void);  // no-op

// Registration
void     R_BeginRegistration(const char *map);
model_t *R_RegisterModel(const char *name);
image_t *R_RegisterSkin(const char *name);
void     R_SetSky(const char *name, float rotate, vec3_t axis);
void     R_EndRegistration(void);

// Rendering
void     R_RenderFrame(refdef_t *fd); // ← EL CORE: R_SetupFrame → PVR_SetupGLMatrices → R_DrawWorld_PVR

// Frame Management
void     R_BeginFrame(float camera_separation);  // PVR_BeginFrame(): wait_ready + scene_begin
qboolean R_EndWorldRenderpass(void);
void     R_EndFrame(void);           // PVR_EndFrame(): finish lists + scene_finish

// 2D Drawing (stubs por ahora, no-crash)
// ... Draw_FindPic, Draw_StretchPic, etc. → stubs que imprimen warning

// Palette
void     R_SetPalette(const unsigned char *palette);
```

**Ciclo de frame PVR** (listas abiertas de forma perezosa, orden HW OP→TR→PT):

```
PVR_BeginFrame (R_BeginFrame):
  pvr_wait_ready(); pvr_scene_begin(); pvr_frame_list = -1

R_RenderFrame:
  R_SetupFrame()          // shared (r_misc.c)
  PVR_SetupGLMatrices()   // pvr_rmath.c: MVP desde R_SetPerspective/R_SetupGL → XMTRX
  R_DrawWorld_PVR()       // pvr_surf.c: PVR_ListBegin(OP) + chains → PVR_EmitPoly

PVR_ListBegin(list):
  if (list == pvr_frame_list) return;
  if (pvr_lists_done & (1<<list)) { Con_DPrintf(drop); return; }  // re-apertura ilegal → DROP
  if (pvr_frame_list != -1) { pvr_list_finish(); pvr_lists_done |= (1<<pvr_frame_list); }
  pvr_list_begin(list); pvr_frame_list = list;

PVR_EndFrame (R_EndFrame):
  if (pvr_frame_list != -1) pvr_list_finish();
  pvr_scene_finish();
```

**Cámara con sh4zam** (reutilizando la matriz GL, no reconstruyéndola a mano):
```c
void PVR_SetupGLMatrices(int scale) {
    // 1. Proyección: la que el motor ya computó (R_SetPerspective → glFrustum).
    //    Cargarla en shz_mat4x4 (column-major, layout de shz_mat4x4_t).
    PVR_LoadProjection(gl_projection_matrix);      // shz_mat4x4_copy_unaligned
    // 2. Modelview: la de R_SetupGL (glRotatef/glTranslatef ya aplicados).
    PVR_LoadModelview(gl_modelview_matrix);
    // 3. MVP = proj * modelview, cargada en el banco XMTRX.
    shz_mat4x4_apply(&pvr_mvp, &pvr_mview);
    shz_xmtrx_load_4x4(&pvr_mvp);
    // 4. Viewport: fold de scale/bias, Y-flip y z→1/w en la transformación.
    PVR_SetViewport(0, 0, r_refdef.vrect.width, r_refdef.vrect.height);
    // NOTA: el aspect debe derivar de r_fovx/r_fovy (== vrect.w/h en el caso
    // normal), NO del aspect fijo del framebuffer — evita bordes pop.
}
```

**Para transformar un vértice** (cada vert del BSP):
```c
static inline void PVR_TransformVertex(pvr_vertex_t *out, const float pos[3]) {
    shz_vec4_t in   = shz_vec4_init(pos[0], pos[1], pos[2], 1.0f);
    shz_vec4_t clip = shz_xmtrx_transform_vec4(in);   // FTRV contra la MVP
    float invw = 1.0f / clip.w;
    out->x = vp_ox + vp_hw * (1.0f + clip.x * invw);
    out->y = vp_oy + vp_hh * (1.0f - clip.y * invw);  // Y flip
    out->z = invw;                                    // depth = 1/w
}
```
El caller setea `flags`, `u/v`, `argb`. El fast-path all-visible usa `shz_invf_fsrra` para el `1/w`
(~1-2 ciclos); el path de clip usa división precisa (FSRRA deforma geometría con denominadores
negativos).

### 2. `src/backends/video/pvr/pvr_backend.c` — Init PVR + frame driver

```c
static pvr_init_params_t pvr_params = {
    {PVR_BINSIZE_8, PVR_BINSIZE_0, PVR_BINSIZE_8, PVR_BINSIZE_0, PVR_BINSIZE_8},
    4096 * 256,   // vertex_buf_size = 1MB (VRAM)
    0,            // dma_enabled (store queues, como GLdc y QuakeSpasm-DC)
    0,            // fsaa_enabled
    0,            // autosort_disabled (0 = PVR autosorts translucidos)
    2             // opb_overflow_count
};

void PVR_Backend_Init(void) {
    int dm;
    switch (vid_check_cable()) {
    case CT_VGA: dm = DM_640x480_VGA; break;
    case CT_RGB: case CT_COMPOSITE: default: dm = DM_640x480; break;
    }
    vid_init(dm, PM_RGB565);
    if (pvr_init(&pvr_params) < 0) Sys_Error("PVR_Backend_Init: pvr_init failed");
    pvr_set_bg_color(0, 0, 0);
    PVR_TexAlloc_Init();          // pvr_alloc.c
}

void PVR_DrawTestTriangle(void)   // pipeline smoke test: 1 tri opaco en OP list
{
    pvr_poly_cxt_t cxt; pvr_poly_hdr_t hdr; pvr_vertex_t *vp;
    PVR_ListBegin(PVR_LIST_OP_POLY);
    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    pvr_poly_compile(&hdr, &cxt);
    pvr_prim(&hdr, sizeof(hdr));
    vp = pvr_dr_target(NULL); vp->flags = PVR_CMD_VERTEX;      vp->x=320; vp->y= 80; vp->z=1.0f; vp->argb=0xffff0000; pvr_dr_commit(vp);
    vp = pvr_dr_target(NULL); vp->flags = PVR_CMD_VERTEX;      vp->x=560; vp->y=400; vp->z=1.0f; vp->argb=0xff00ff00; pvr_dr_commit(vp);
    vp = pvr_dr_target(NULL); vp->flags = PVR_CMD_VERTEX_EOL;  vp->x= 80; vp->y=400; vp->z=1.0f; vp->argb=0xff0000ff; pvr_dr_commit(vp);
}
```

Frame: `PVR_BeginFrame` / `PVR_ListBegin` / `PVR_EndFrame` con la bitmask de listas ya cerradas
(ver §1). `pvr_depth_bias` global (0.0f) para el arma en Fases posteriores.

### 3. `src/backends/video/pvr/pvr_rmath.c` — Matrices y transform

```c
static shz_mat4x4_t pvr_proj, pvr_mview, pvr_mvp;
static float vp_ox, vp_oy, vp_hw, vp_hh;

void PVR_LoadProjection(const float m[16])  { shz_mat4x4_copy_unaligned(&pvr_proj,  m); }
void PVR_LoadModelview (const float m[16])  { shz_mat4x4_copy_unaligned(&pvr_mview, m); }
void PVR_UpdateMVP(void) {
    shz_mat4x4_copy(&pvr_mvp, &pvr_proj);
    shz_mat4x4_apply(&pvr_mvp, &pvr_mview);
    shz_xmtrx_load_4x4(&pvr_mvp);
}
void PVR_SetViewport(int x, int y, int w, int h) { vp_ox=x; vp_oy=y; vp_hw=w*0.5f; vp_hh=h*0.5f; }
```

### 4. `src/backends/video/pvr/pvr_clip.c` — Near-plane clipping (OBLIGATORIO)

El PVR no tiene near-plane clipper; `w<=0` → `1/w` explota y **cuelga el TA**. Con
`shz_xmtrx_apply_perspective`, `clip.w = -z_eye` y `clip.z = near`, así que "delante" = `w >= z + eps`.

```c
#define PVR_NEAR_CLIP_EPSILON  1e-4f

// bit i = vertice i delante del near plane
static inline unsigned VisMaskTri(const clipvert_t *v) {
    unsigned mask = 0;
    if (v[0].pos.w >= v[0].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= 1;
    if (v[1].pos.w >= v[1].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= 2;
    if (v[2].pos.w >= v[2].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= 4;
    return mask;
}

void PVR_ClipAndSubmitTriangle(shz_vec4_t p0, p1, p2,
                               float u0,v0, u1,v1, u2,v2,
                               uint32_t c0,c1,c2) {
    vismask = VisMaskTri(verts);
    if (vismask == 0) return;                    // todo detras: DROP
    if (vismask == 7) {                          // todo visible: FAST PATH
        SubmitVert(v0, PVR_CMD_VERTEX); SubmitVert(v1, PVR_CMD_VERTEX);
        SubmitVert(v2, PVR_CMD_VERTEX_EOL); return;
    }
    switch (vismask) { /* clip aristas contra near plane, interpola pos+uv+argb
                          → 1 tri (3) o quad (4) */ }
}
```

`PVR_EmitPoly` (compartido por mundo y warp) transforma cada vértice del `glpoly_t` a clip-space,
marca la vismask, y emite: fast-path all-visible como **triangle strip** en zig-zag sobre el fan
(`n` vértices en vez de `3*(n-2)`), con `shz_invf_fsrra`; straddling → `PVR_ClipAndSubmitTriangle`
por triángulo del fan con división precisa.

### 5. `src/backends/video/pvr/pvr_context.c` — Poly-header cache

Cachea `(list, blend src/dst, texenv, textura)` → `pvr_poly_hdr_t` compilado; recompila y emite el
header solo cuando el estado cambia (`PVR_FlushState`), justo antes del siguiente batch:

```c
static int st_blendsrc = GL_ONE, st_blenddst = GL_ZERO;
static int st_texenv = GL_MODULATE;
static qboolean st_dirty = true;

void PVR_SetBlend(int src, int dst)   { if (src!=st_blendsrc || dst!=st_blenddst) { ...; st_dirty=true; } }
void PVR_SetTexEnv(int env)           { if (env != st_texenv) { ...; st_dirty=true; } }

void PVR_FlushState(void) {
    // GL_ZERO/SRC_COLOR (dst *= src) → PVR src*DESTCOLOR + dst*ZERO
    // MapBlend: GL_ONE→ONE, GL_ZERO→ZERO, GL_SRC_ALPHA→SRCALPHA, ... default ONE
    if (tex && tex->pvr_vram) {
        pvr_poly_cxt_txr(&cxt, list, tex->pvr_fmt, tex->width, tex->height,
                         tex->pvr_vram, filt);
        cxt.txr.env  = (st_texenv == GL_REPLACE) ? PVR_TXRENV_REPLACE : PVR_TXRENV_MODULATE;
        cxt.txr.alpha = (list == PVR_LIST_OP_POLY);   // OP ignora alpha de paleta
    } else {
        pvr_poly_cxt_col(&cxt, list);
    }
    if (list != PVR_LIST_OP_POLY) { cxt.blend.src = bsrc; cxt.blend.dst = bdst; }
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    cxt.depth.write = (list == PVR_LIST_TR_POLY) ? PVR_DEPTHWRITE_DISABLE : PVR_DEPTHWRITE_ENABLE;
    cxt.gen.culling = PVR_CULLING_NONE;               // winding Quake/PVR no normalizado
    cxt.gen.fog_type = PVR_FOG_DISABLE;
    pvr_poly_compile(&st_hdr, &cxt); pvr_prim(&st_hdr, sizeof(st_hdr));
}
```

> Ojo KOS: `depth.write` está INVERTIDO (`PVR_DEPTHWRITE_ENABLE == 0`); usar la constante, no un bool.

### 6. `src/backends/video/pvr/pvr_alloc.c` — Alocador VRAM

Pool sobre `pvr_mem_malloc` (o el pool completo via `pvr_mem_available`), con bitmask de bloques
2KB (alineados a la página PVR), sub-bloques de 256B, listas por tamaño, headroom 64KB para KOS
interno, y **fallback a `pvr_mem_malloc` raw** si el pool falla. OOM → devuelve NULL, el caller setea
`pvr_fmt=0` (color-only) en vez de crashear:

```c
void  *PVR_VramAlloc(unsigned bytes);   // NULL on OOM
void   PVR_VramFree(void *ptr);
size_t PVR_VramFreeBytes(void);
```

### 7. `src/backends/video/pvr/pvr_image.c` — Texture upload (VQ directo)

Para F0, texturas de mundo (OP_POLY):

```c
// image_t gana pvr_vram (pvr_ptr_t) + pvr_fmt (PVR_TXRFMT_*). En el build PVR,
// texnum deja de ser un id GL enrutado por qGL_TextureID; la textura es
// directamente el puntero VRAM + formato (como gltexture_s de QuakeSpasm-DC).

// VQ blob → VRAM directo (sin el two-step glCompressedTexImage2DARB de GLdc):
void PVR_UploadTextureVQ(image_t *img, const void *vq_data, int w, int h) {
    size_t size = ...;  // codebook + indices (== vq_size del .pvr)
    void *vram = PVR_VramAlloc(size);
    if (!vram) { img->pvr_fmt = 0; return; }       // OOM → color-only
    pvr_txr_load(vq_data, (pvr_ptr_t)vram, size);
    img->pvr_vram = vram;
    img->pvr_fmt  = PVR_TXRFMT_VQ | PVR_TXRFMT_TWIDDLED | ...;  // segun code/fmt del .pvr
}

// (Opcional, Fase 1) WAL M8 → 8bpp paletted: pvr_txr_load_ex(indices, vram, w, h, PVR_TXRLOAD_8BPP)
// con PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(bank) → mitad de VRAM.
// 4 bancos de paleta (pvr_set_pal_format(PVR_PAL_ARGB1555)):
//   STD / FBRIGHT / CONCHARS / NOBRIGHT ← pal_current_rgba y variantes.
```

El mapeo `texnum → pvr_ptr_t` del plan original NO sirve tal cual: `image_t.texnum` hoy es un id q2
que `R_Bind` resuelve a GL via `qGL_TextureID` (registry de GLdc). En el renderer PVR el `image_t`
debe llevar `pvr_vram`/`pvr_fmt` y `R_Bind` debe registrar la textura "bound" para que
`pvr_context` la use al compilar el header.

### 8. `src/backends/video/pvr/pvr_surf.c` — World brush rendering

Recorre el BSP con un **walk propio** (`R_RecursiveWorldNode_PVR`) que reutiliza
`R_CullBox`/`R_SetFrustum` de `r_cull.c` (agnóstico, ya compartido) y sigue la estructura de
`R_RecursiveWorldNode` (gl_surf.c:1148). Los `glpoly_t` ya los construyen los **loaders
compartidos** (`gl_mcbsp.o`/`gl_model.o`/`LM_BuildPolygonFromSurface`). Emite con iluminación
por-vértice:

```c
static uint32_t PVR_LightVertex(msurface_t *surf, const float *v) {
    // Muestrea el lightmap del BSP (surf->samples, RAM principal) en el vertice:
    //   ls = (DotProduct(v, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0]) / 16
    //   lt = idem con vecs[1]  → clamp a [0, smax/tmax)
    // Acumula lightstyles: for maps... lum = samples[maps*size + lt*smax+ls] * d_lightstylevalue[styles[maps]]
    // (+ dlights dinámicos por vértice para superficies del mundo)
    //   r = racc >> (gl_overbright? 6 : 7), clamp 255
    // Devuelve 0xff000000 | (r<<16) | (g<<8) | b   // MODULATE: textura * color
}

void PVR_EmitPoly(glpoly_t *p, const float *uu, const float *vv, const uint32_t *col) {
    // transform cada vert → clip; vismask; strip fast-path / clip slow-path (pvr_clip)
}

// Walk propio (F0): PVS + cull + draw inline, como R_RecursiveWorldNode pero emitiendo PVR.
// Reutiliza R_CullBox/R_SetFrustum (r_cull.c). Submission inmediata por superficie para el
// POC (recompila el poly header por surface, más lento); el agrupado por textura/chains y el
// refactor mark/draw compartido van en F1.
static void R_RecursiveWorldNode_PVR(mnode_t *node) {
    // cull contra el frustum (R_CullBox) → recursión por planos (back/front)
    // para cada surface visible:
    //   if (s->flags & (SURF_DRAWSKY | SURF_DRAWTURB)) continue;  // sky/water aparte
    //   PVR_ListBegin(PVR_LIST_OP_POLY);
    //   GL_Bind(s->texinfo->image); PVR_FlushState();             // compila header
    //   if (s->polys) PVR_SubmitLitPoly(s->polys, s);
}

void R_DrawWorld_PVR(void) {
    if (!r_worldmodel) return;
    PVR_ListBegin(PVR_LIST_OP_POLY);
    PVR_SetBlend(GL_ONE, GL_ZERO);
    PVR_SetTexEnv(GL_MODULATE);
    R_RecursiveWorldNode_PVR(r_worldmodel->nodes);   // walk completo (F0)
}
```

**F0 sin lightmap atlas**: la iluminación es por-vértice (arriba); no se suben texturas de lightmap,
no hay segunda pasada, no hay multitexture. El coste de fill es el del mundo texturizado, que es lo
que queremos medir.

### 9. `src/backends/video/display/gfx_pvr_dc.c` — PVR HAL (sin SDL2 video)

```c
qboolean GFX_Init(void)     { PVR_Backend_Init(); return true; }
void     GFX_Shutdown(void) { PVR_Backend_Shutdown(); }
void     GFX_BeginFrame(void){ PVR_BeginFrame(); }
void     GFX_EndFrame(void)  { PVR_EndFrame(); }   // unico swap por frame
// GFX_SetBlend/SetCull/SetDepth → el estado vive en pvr_context (per-poly), stubs no-op.
```

> No repetir el bug actual de doble swap (`GFX_EndFrame` + `GFX_EndScene` llaman swap): en PVR hay
> UN solo `pvr_scene_finish` por frame.

### 10. `src/backends/video/display/vid_pvr_dc.c` — Video init (sin GLdc)

Reemplaza `vid_sdl_dc.c` para el build PVR. **No crea ventana SDL, no inicializa GLdc**:

```c
qboolean Display_InitGraphics(vid_config_t *config) {
    // PVR init ya hecho en GFX_Init()/PVR_Backend_Init()
    viddef.width = 640; viddef.height = 480;
    return true;
}
void Display_SwapBuffers(void) {}   // ya manejado por GFX_EndFrame → pvr_scene_finish
```

### 11. `src/backends/video/pvr/pvr_local.h` — Header del renderer PVR

```c
#ifndef PVR_LOCAL_H
#define PVR_LOCAL_H

#include <dc/pvr.h>
#include "shz_matrix.h"
#include "shz_vector.h"

// backend
void    PVR_Backend_Init(void);
void    PVR_Backend_Shutdown(void);
void    PVR_BeginFrame(void);
void    PVR_EndFrame(void);
void    PVR_ListBegin(int list);
void    PVR_DrawTestTriangle(void);
extern  int pvr_frame_list;
extern  float pvr_depth_bias;

// rmath
void    PVR_LoadProjection(const float m[16]);
void    PVR_LoadModelview(const float m[16]);
void    PVR_UpdateMVP(void);
void    PVR_SetupGLMatrices(int scale);
void    PVR_TransformVertex(pvr_vertex_t *out, const float pos[3]);
void    PVR_SetViewport(int x, int y, int w, int h);

// context
void    PVR_SetBlend(int src, int dst);
void    PVR_SetTexEnv(int env);
void    PVR_FlushState(void);

// alloc / image
void    PVR_TexAlloc_Init(void);
void   *PVR_VramAlloc(unsigned bytes);
void    PVR_VramFree(void *ptr);
void    PVR_UploadTextureVQ(image_t *img, const void *vq_data, int w, int h);

// clip
#define PVR_NEAR_CLIP_EPSILON 1e-4f
void    PVR_ClipAndSubmitTriangle(shz_vec4_t p0, shz_vec4_t p1, shz_vec4_t p2,
                                  float u0,float v0, float u1,float v1, float u2,float v2,
                                  uint32_t c0,uint32_t c1,uint32_t c2);
void    PVR_EmitPoly(glpoly_t *p, const float *uu, const float *vv, const uint32_t *col);

// surf
void    R_DrawWorld_PVR(void);

#endif
```

---

## Archivos a modificar

### 1. `objs_dreamcast.mk` — Añadir objetos PVR + loaders compartidos

```makefile
# Loaders compartidos (0-1 GL calls): geometría del mundo en CPU, sin submission GL.
# Se linkan en el build PVR para no reimplementar la carga del BSP.
#   - gl_mcbsp.c: MCB1 → msurface_t + glpoly_t (0 GL).
#   - gl_model.c: BSP/submodelos (1 GL: glDefragmentTextureMemory_KOS, stub bajo RENDERER_PVR).
#   - gl_lightmap.c: solo LM_BuildPolygonFromSurface; LM_UploadBlock/atlas → #ifdef RENDERER_PVR no-op.
PVR_LOADER_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/video/gl/gl_mcbsp.o \
    $(MAKRONCAST_SRC)/backends/video/gl/gl_model.o \
    $(MAKRONCAST_SRC)/backends/video/gl/gl_lightmap.o

# Submission PVR (reemplaza la submission GL de GL_OBJS_)
PVR_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_main.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_backend.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_rmath.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_context.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_alloc.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_image.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_clip.o \
    $(MAKRONCAST_SRC)/backends/video/pvr/pvr_surf.o \
    $(MAKRONCAST_SRC)/backends/video/display/gfx_pvr_dc.o \
    $(MAKRONCAST_SRC)/backends/video/display/vid_pvr_dc.o \
    $(PVR_LOADER_OBJS_)

CLIENT_PLATFORM_GL_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/video/display/gfx_gl_dc.o \
    $(MAKRONCAST_SRC)/backends/video/display/vid_sdl_dc.o

CLIENT_PLATFORM_PVR_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/video/display/gfx_pvr_dc.o \
    $(MAKRONCAST_SRC)/backends/video/display/vid_pvr_dc.o
```

> **Frontera (ver "Frontera base compartida" más abajo)**: el build PVR NO linka `gl_surf.o`,
> `gl_buffer.o`, `gl_image.o`, `gl_draw.o`, `gl_mesh.o`, `gl_warp.o`, `gl_atlas.o` (submission GL).
> Linka solo los loaders (`PVR_LOADER_OBJS_`). `R_RecursiveWorldNode` está en `gl_surf.c:1148`
> (no en `r_cull.c`) → pvr_surf.c implementa su propio walk; el refactor mark/draw compartido va en F1.

### 2. `Makefile` — Añadir BUILD_TYPE=pvr + renombrar el binario DC de GLdc

**Renombre `gl`→`gldc` en DC** (branch `gl`, cubre `.bin` y `.elf`; `BUILD_TYPE=gl` y los targets
`gl`/`debug.gl` no cambian):
```makefile
ifeq ($(BUILD_TYPE), gl)
  RENDER_CFLAGS := -DRENDERER_GL
  OBJS_LIST     := $(CORE_OBJS_LIST) $(GL_OBJS_)
  TARGET_NAME   := $(if $(PLATFORM_DC),$(TARGET_PREFIX)_gldc_$(MODE),$(TARGET_PREFIX)_gl_$(MODE))
  ifeq ($(PLATFORM_DC), 1)
    RENDER_CFLAGS += -DDC_GLDC
  endif
```

Añadir BUILD_TYPE=pvr (después de la rama `gl`):
```makefile
else ifeq ($(BUILD_TYPE), pvr)
  RENDER_CFLAGS := -DRENDERER_PVR
  OBJS_LIST     := $(CORE_OBJS_LIST) $(PVR_OBJS_)
  TARGET_NAME   := $(TARGET_PREFIX)_pvr_$(MODE)
endif
```

Añadir target make (solo Dreamcast — `PVR_OBJS_` se define en `objs_dreamcast.mk`):
```makefile
pvr:
	@$(MAKE) --no-print-directory PLATFORM=dreamcast BUILD_TYPE=pvr MODE=release do_build

debug.pvr:
	@$(MAKE) --no-print-directory PLATFORM=dreamcast BUILD_TYPE=pvr MODE=debug do_build
```

> **Guard PC**: si se invoca con `PLATFORM=pc`, `PVR_OBJS_` está vacío (se define solo en
> `objs_dreamcast.mk`) y el link fallaría sin `R_*`. Prevenir arriba con `ifeq ($(PLATFORM_DC),1)`
> o rechazarlo en `cmd_pc` (ver §3). El renderer PVR es exclusivo de Dreamcast.

> Nota build: el build PVR **no** debe enlazar `-lGL` (GLdc) ni el path `SDL_DC_OPENGL_VIDEO`. Verificar
> que `PLAT_LIBS` condiciona `-lGL` a `BUILD_TYPE=gl` (mismo patrón que `Makefile.dreamcast` de
> QuakeSpasm-DC: `LIBS := $(filter-out -lGL,$(LIBS))`).

### 3. `stuff/dreamcast/tools/python/build/engine.py` + `run/engine.py` — Soporte --rend gldc/pvr

**El naming ya está parametrizado**: `model/paths.py:46-64` (`elf_dc`/`bin_dc`/`mirror_dc_binary`) y
`run/engine.py:75-76` (`_dc_bin_name`) generan `makroncast_dc_{rend}_{type}.bin`. Solo hay que abrir la
validación y el sync de `gl` → **`gldc|pvr`** (DC) y `gl` (PC).

Matriz `--rend` por plataforma:

| Plataforma | Válidos | Nota |
|---|---|---|
| PC | `gl` | único |
| DC | `gldc`, `pvr` | `gl` → **alias** `gldc` durante la transición (warning; TODO eliminar) |

`build/engine.py` — validación por plataforma:
```python
# cmd_dc / cmd_pc comparten el parser; validar según el comando:
#   cmd_dc: rend in ("gl", "gldc", "pvr")  → "gl" se normaliza a "gldc" (alias)
#   cmd_pc: rend == "gl" (solo)
if flags["rend"] not in ("gl", "gldc", "pvr"):
    print("Error: --rend must be gl, gldc or pvr")
    sys.exit(1)
if cmd == "pc" and flags["rend"] != "gl":
    print("Error: --rend pvr/gldc es solo Dreamcast")
    sys.exit(1)
```

`build/engine.py` — targets de `cmd_dc` (normalizando el alias `gl`→`gldc`):
```python
rend = "gldc" if flags["rend"] == "gl" else flags["rend"]   # alias transitorio
make_target = {
    ("debug", None): "debug.gl",
    ("release", None): "gl",
    ("debug", "gldc"): "debug.gl",     # gldc = BUILD_TYPE=gl en DC
    ("release", "gldc"): "gl",
    ("debug", "pvr"): "debug.pvr",     # ← nuevo
    ("release", "pvr"): "pvr",         # ← nuevo
}.get((flags["type"], rend))
```

`build/engine.py` — sync de los binarios DC (`gldc` + `pvr`; copiar `gl` también solo durante la
transición para no romper el mirror):
```python
def _sync_dc_binaries(out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    for variant in ("debug", "release"):
        suffix = f"_{variant}"
        for rend in ("gldc", "pvr", "gl"):      # "gl" legacy durante la transición
            src = cfg.BUILD_DIR / f"makroncast_dc_{rend}{suffix}.bin"
            dst = out_dir / f"makroncast_dc_{rend}{suffix}.bin"
            if src.exists():
                shutil.copy2(src, dst)
```

`run/engine.py` — validación de `RunFlags` (misma apertura + alias):
```python
elif a in ("--rend",) and i + 1 < len(args):
    i += 1
    self.rend = args[i]
    if self.rend not in ("gl", "gldc", "pvr"):
        print("Error: --rend must be gl, gldc or pvr")
        sys.exit(1)
    if self.rend == "gl":
        self.rend = "gldc"     # alias transitorio en DC
```

Guardas:
- `cmd_pc` / `runpc`: `--rend pvr|gldc` → error ("solo Dreamcast"). Separar la lista válida por
  plataforma en los validadores.
- `rundc --rend pvr|gldc` → `makroncast_dc_pvr|gldc_debug.bin` (resuelto por `_dc_bin_name`).
- Targets `pvr`/`debug.pvr` del Makefile solo bajo `PLATFORM_DC` (ver §2).

### 4. `launcher/main.c` + `minimum.txt` + `config.py.example` — renombre y 3er renderer

- `launcher/main.c`: menú de 2 opciones reales —
  - Opción 0: `BINARY_GLDC "/cd/makroncast_dc_gldc_debug.bin"` (fallback)
  - Opción 1: `BINARY_PVR "/cd/makroncast_dc_pvr_debug.bin"` (nativo)
  - **Eliminar** `BINARY_SOFT` (renderer software ya removido).
- `stuff/dreamcast/minimum.txt:12`: `makroncast_dc_gl_debug.bin` →
  `makroncast_dc_gldc_debug.bin` + `makroncast_dc_pvr_debug.bin`.
- `config.py.example:41`: `ELF_DC_GL_DEBUG` → `ELF_DC_GLDC_DEBUG`.

### 5. `src/backends/video/ref.h`

No es necesario cambiar ref.h. Las funciones `R_*` ya están declaradas y el PVR las implementa.

---

## Dependencias de build para PVR

El PVR build necesita:
- `pvr` de KOS (en KOS_LIBS, ya incluido por `include $(KOS_BASE)/Makefile.rules`)
- `sh4zam` (ya en PLAT_LIBS: `-lsh4zam`)
- SDL2 solo para input: `SDL_INIT_JOYSTICK | SDL_INIT_EVENTS` (sin `SDL_INIT_VIDEO`)
- NO necesita: GLdc, `-lGL`, `SDL_DC_OPENGL_VIDEO`

**Cambio en vid_sdl_common.c para PVR**:
```c
#ifdef RENDERER_PVR
// No inicializar SDL_INIT_VIDEO — solo input
qboolean Display_Init(void) {
    if (!SDL_WasInit(SDL_INIT_JOYSTICK)) {
        SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS);
    }
    return true;
}
#else
// ... path GL actual
#endif
```

**Cambio en vid_sdl_dc.c para PVR**:
```c
#ifdef RENDERER_PVR
// No Display_DC_PreInit — no forzar SDL_DC_OPENGL_VIDEO
void Display_DC_PreInit(void) {}
#endif
```

---

## Orden de implementación

1. **Crear `src/backends/video/pvr/`** con `pvr_backend.c` (init + `PVR_DrawTestTriangle`) y
   `pvr_main.c` (stubs de R_*, frame lifecycle).
2. **Crear `gfx_pvr_dc.c`** + **`vid_pvr_dc.c`** (sin SDL2 video).
3. **Modificar `objs_dreamcast.mk`** (añadir PVR_LOADER_OBJS_ + PVR_OBJS_) y **`Makefile`**
   (BUILD_TYPE=pvr, `-lGL` solo para gl, renombre `gldc` del binario DC).
4. **Modificar `engine.py`/`run/engine.py`** (--rend gldc/pvr, alias gl→gldc), **`launcher/main.c`**,
   **`minimum.txt`**, **`config.py.example`**, y **`vid_sdl_common.c`/`vid_sdl_dc.c`**
   (#ifdef RENDERER_PVR).
5. **Aislar el GL en los loaders**: stub `glDefragmentTextureMemory_KOS` y
   `LM_UploadBlock`/atlas bajo `#ifdef RENDERER_PVR` (no-op) en `gl_model.c`/`gl_lightmap.c`.
6. **Compilar smoke test**: `./mkdc dc --rend pvr` → el triángulo de `PVR_DrawTestTriangle` aparece.
   *(Valida init, scene, list, header y primer `pvr_dr` antes de portar geometría real.)*
7. **Implementar `pvr_rmath.c`** (MVP desde R_SetPerspective/R_SetupGL → XMTRX).
8. **Implementar `pvr_clip.c`** (test near-plane + strip fast-path + clip de aristas).
9. **Implementar `pvr_surf.c`** (`R_RecursiveWorldNode_PVR` + `PVR_LightVertex` iluminación
   por-vértice + `PVR_EmitPoly`).
10. **Implementar `pvr_alloc.c`** + **`pvr_image.c`** (VQ → `pvr_txr_load`; `image_t.pvr_vram/pvr_fmt`).
11. **Implementar `pvr_context.c`** (poly-header cache).
12. **Compilar** con `./mkdc dc --rend pvr` y **verificar** link + arranque en emulador/flycast.
13. **Benchmark**: FPS del mundo PVR vs mundo GLdc (medir fill + coste por-vértice).
14. **(F1) Refactor mark/draw**: extraer la fase de marcado (PVS→chains) de `R_RecursiveWorldNode`
    a un módulo compartido; `gl_surf.c` y `pvr_surf.c` consumen las mismas chains (anti fork-drift).

---

## Riesgos del POC

| Riesgo | Mitigación |
|---|---|
| **Vértices tras la cámara → TA hang** | `pvr_clip.c` es parte del POC (no aplazable). Test por vértice + clip de aristas. |
| **Frustum de render ≠ frustum de culling (bordes pop)** | MVP desde `R_SetPerspective`/`R_SetupGL`; aspect desde `r_fovx/r_fovy`. |
| **Loaders `gl_*` excluidos del build PVR (mundo sin geometría)** | `PVR_LOADER_OBJS_` linka `gl_mcbsp.o` (0 GL), `gl_model.o` (1 GL, stub bajo RENDERER_PVR) y `LM_BuildPolygonFromSurface` (upload a no-op). No linkar `gl_surf.o`/`gl_buffer.o`/`gl_image.o` (submission). |
| **`R_RecursiveWorldNode` no disponible** (está en `gl_surf.c:1148`, no en `r_cull.c`) | pvr_surf.c implementa `R_RecursiveWorldNode_PVR` reutilizando `R_CullBox`/`R_SetFrustum` (r_cull.c). Refactor mark/draw compartido en F1. |
| `r_model.c` llama funciones de `gl_model.c` | Se resuelve linkando `gl_model.o` como loader compartido en el build PVR; verificar que su único GL call (`glDefragmentTextureMemory_KOS`) se stubbea bajo RENDERER_PVR. |
| Input sin SDL video | Verificado: `SDL_InitSubSystem(SDL_INIT_JOYSTICK)` funciona sin SDL_INIT_VIDEO (joystick usa Maple directo). |
| Texturas no encontradas | Para F0, usar solo texturas VQ ya cocinadas. Stub color-only para faltantes (no crashear). |
| **OOM de VRAM** | Alocador `pvr_alloc.c` con fallback color-only (header sin textura) en vez de NULL deref. |
| **Doble swap** | Un único `pvr_scene_finish` por frame en `GFX_EndFrame`; `GFX_EndScene` no-op (evitar el bug actual GLdc). |
| `PVR_DEPTHWRITE_ENABLE == 0` (invertido en KOS) | Usar la constante, no un bool; verificar depth GEQUAL en el mundo (evitar paredes see-through). |
| Re-apertura de listas fuera de orden | `PVR_ListBegin` con bitmask: DROP en vez de crash (KOS: "attempt to open already closed list"). |