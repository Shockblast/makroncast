# Plan: Render PVR nativo (Dreamcast) en paralelo a OpenGL/GLdc

## Objetivo

Añadir un segundo renderer **PVR nativo** (`pvr/`) para Dreamcast que dibuje directamente con la API
KOS `dc/pvr.h`, **en paralelo** al renderer GL actual (que corre sobre GLdc). Seleccionable **a nivel de
build** con una matriz de 3 compilaciones: **`gl` (PC) / `gldc` (DC) / `pvr` (DC)** → tres binarios en
el mirror, dejando GLdc como fallback (renombrado a `gldc` para distinguirlo del GL de escritorio).

> **Nota (2026-09-03): validación externa.** Este plan está validado de hecho por **QuakeSpasm-DC**
> (`q2_sourceports/quakespasm-dc/Quake/`), un port de Quake 1 que funciona de principio a fin
> **sobre un renderer PVR nativo** (no GLdc): `USE_PVR_RENDER=1` es el default de
> `build_dreamcast.sh`. Su árbol `pvr_*.c` (backend/rmath/context/alloc/image/clip/rmain/rsurf/warp/
> alias/sprite/fog/glstub/vid/texmgr/draw) es la hoja de ruta probada módulo a módulo. Este plan
> incorpora sus decisiones técnicas donde difieren de la propuesta original.

**Meta final**: eliminar los 4 workarounds que hoy impone GLdc (multitexture roto, stencil inexistente,
8 funciones GL stubbeadas, world en 2 pasadas de lightmap) aprovechando el hardware PowerVR de forma
directa con store-queues + transformación SH-4 (FTRV via sh4zam).

---

## 1. Contexto: cómo funciona hoy el render Dreamcast

Cadena de inicialización actual (modo GL):

```
Display_DC_PreInit()                 vid_sdl_dc.c:22
  └─ SDL_SetHint(SDL_HINT_DC_VIDEO_MODE, "SDL_DC_OPENGL_VIDEO")
SDL_CreateWindow(...SDL_WINDOW_OPENGL)   vid_sdl_dc.c:49
SDL_GL_CreateContext()               vid_sdl_dc.c:60
  └─ DREAMCAST_GL_CreateContext ──► DREAMCAST_GL_Initialize
        └─ glKosInitEx(&config)     GLdc/flush.c:58
              └─ InitGPU()          GLdc/platforms/sh4.c:35
                    └─ pvr_init(&params)   ← LA PVR LA INICIALIZA GLdc
GFX_EndFrame() ──► glKosSwapBuffers()  gfx_gl_dc.c:71 / GLdc/flush.c:117
```

Todo el render (world, entities, sprites, partículas, water, sky, flares, arma, UI) pasa por la capa
`src/backends/video/gl/` (gl_main/gl_surf/gl_model/gl_mesh/gl_warp/gl_image/gl_buffer/gl_atlas) que
emite API OpenGL, resuelta en Dreamcast a **GLdc** vía `display/header/qgl.h`.

---

## 2. Análisis SDL2-DC y el conflicto con PVR puro (pregunta clave)

**Punto central: SDL2-DC NO inicializa la PVR por sí sola.** En modo OpenGL, quien inicializa la PVR
es GLdc, dentro de `SDL_GL_CreateContext`:

| Dónde | Qué hace | Consecuencia |
|---|---|---|
| `DREAMCAST_GL_Initialize` | `glKosInitConfig` + `glKosInitEx` | Configura GLdc y llama `pvr_init` |
| `GLdc/platforms/sh4.c:35` `InitGPU` | `pvr_init(&params)` | **La PVR queda inicializada con estos params** |
| `GLdc/flush.c:117` `glKosSwapBuffers` | `pvr_scene_begin/list_begin/submit/list_finish/scene_finish` | Abre/cierra escenas PVR con sus propias listas |
| `DREAMCAST_GL_SwapBuffers` | `glKosSwapBuffers` | El swap del proyecto pasa por aquí |
| `DREAMCAST_GL_Shutdown` | `glKosShutdown` → `pvr_shutdown` | Apaga la PVR |

### Params con los que GLdc inicializa la PVR (sh4.c:36-44)

```c
pvr_init_params_t params = {
    {PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_32}, // OP/TR=32
    PVR_VERTEX_BUF_SIZE,   // tamaño buffer vértices
    0,                     /* 0 = SIN DMA de vértices */
    fsaa,                  // fsaa_enabled
    (autosort)?0:1,        // autosort_disabled=1
    PVR_OPB_COUNT
};
```

**Limitaciones que esto impone a un renderer PVR puro:**
- `dma_enabled = 0` → sin DMA. GLdc sube vértices por store-queue (`sq_fast_cpy`, sh4.c:107) y
  `pvr_prim`. **No es una limitación para nosotros**: el renderer PVR puro usa el mismo path
  store-queue (`pvr_dr_target`/`pvr_dr_commit`), que es exactamente lo que QuakeSpasm-DC valida en el
  juego completo. El DMA es una optimización posterior, no un requisito del port.
- `autosort_disabled = 1` → translúcido sin autosort. El renderer PVR puro **habilitará el autosort
  del hardware** (los ejemplos KOS y QuakeSpasm-DC lo usan).
- `vbuf_doublebuf_disabled` sin tocar → doble buffer de vértices activo.
- `pvr_shutdown` al salir → no puedes re-`pvr_init` con GLdc vivo.

### Conclusión sobre el conflicto

**Un renderer PVR puro NO puede "inyectarse" manteniendo la inicialización SDL2-DC/GLdc actual**, porque:
1. La PVR ya está inicializada por GLdc con `dma_enabled=0` y no se puede re-`pvr_init` mientras GLdc
   está vivo.
2. `GFX_EndFrame` → `glKosSwapBuffers` abre/cierra escenas PVR con sus propias listas; competirías
   con esas listas si pretendieras emitir `pvr_*` a mitad de frame.
3. El swap del proyecto está atado a `SDL_GL_SwapWindow` → `glKosSwapBuffers`.

### Opciones de integración (resuelven el conflicto)

| Opción | Qué implica | Veredicto |
|---|---|---|
| **PVR 2D como complemento** (solo RoQ/UI), manteniendo GLdc | Emitir `pvr_*` a mitad de frame GLdc | ❌ **Descartada**: conflictos de listas PVR internas de GLdc, ganancia casi nula. Ya `roq_dc.c` solo usa PVR puro en el branch `soft`. |
| **Renderer PVR 3D completo**, inicializando la PVR directo con KOS | No usar el path `SDL_DC_OPENGL_VIDEO`; `pvr_init` con params propios; swap directo con `pvr_scene_*`/flip | ✅ **Recomendada**. Es exactamente el modelo de QuakeSpasm-DC (`pvr_backend.c`). |
| Usar `SDL_DC_DMA_VIDEO`/framebuffer de SDL2-DC | Son framebuffer CPU 2D, no configuran la PVR 3D | ❌ No sirve para render 3D PVR. |

**Decisión de arquitectura para el plan**: el renderer PVR puro inicializa la PVR directamente con KOS
(`vid_init` cable-aware + `pvr_init` con params propios) y **no** pasa por `SDL_DC_OPENGL_VIDEO`. SDL2-DC
se limita (si acaso) a input; el video y el swap de frames los gestiona el propio renderer PVR. Esto
**evita el conflicto por completo**: SDL2-DC solo toca la PVR cuando se crea un contexto GL, cosa que
el modo PVR puro no hará.

### Confirmación: SDL puede quedarse SOLO para input en Dreamcast (verificado)

**Sí.** El input Dreamcast es totalmente independiente del video y de la PVR:

- `src/backends/input/in_dc.c:50` inicializa solo `SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS)`
  — **no** usa `SDL_INIT_VIDEO`.
- `src/backends/input/in_sdl_common.c:180` procesa eventos con `SDL_PollEvent` (joystick), sin ventana.
- El joystick de SDL2-DC (`SDL_sysjoystick.c`) lee el bus **Maple** directamente
  (`maple_enum_type`, `MAPLE_FUNC_CONTROLLER`) — no depende del video ni de la PVR.

**Audio**: no usa SDL en Dreamcast. `src/backends/sound/AL/al_dc.c` usa **OpenAL** (sin llamadas SDL).
SDL se usa únicamente para joystick/eventos.

**Implicación**: en el modo PVR puro, `Display_Init`/`Display_InitGraphics` (que hoy hacen
`SDL_Init(SDL_INIT_VIDEO)` + crear ventana GL) se omiten o se sustituyen por la inicialización PVR
directa. El input de SDL (`HID_Init`) sigue funcionando sin tocar el video. Solo hay que asegurarse
de que el input no dependa de una ventana/contexto GL (no lo hace).

---

## 3. Por qué sh4zam resuelve el "problema de la matriz"

El mayor obstáculo del render PVR (sin matriz de cámara estilo OpenGL) queda cubierto por **sh4zam**,
que ya es dependencia del proyecto (`-lsh4zam`) y ya está integrado en `src/backends/cpu/arch_sh4.h`.

### 3.1 Enfoque recomendado: reutilizar la matriz GL existente, no reconstruirla a mano

El plan original reconstruía la MVP con `shz_xmtrx_apply_perspective/rotation/translation` a mano.
**QuakeSpasm-DC demuestra que es mejor reutilizar la cadena GL que el motor ya construye**
(`pvr_rmain.c:48 PVR_SetupGLMatrices`):

- Quake 2 ya computa la proyección (`R_SetPerspective`, gl_main.c:801 → `glFrustum`) y la modelview
  (`R_SetupGL`, gl_main.c:842 → cadena `glRotatef`/`glTranslatef`).
- El renderer PVR las combina (`shz_mat4x4_apply`) en una MVP, la carga en XMTRX
  (`shz_xmtrx_load_4x4`) y transforma cada vértice con un solo `ftrv`
  (`shz_xmtrx_transform_vec4`), plegando el mapeo de pantalla (viewport scale/bias, Y-flip,
  `z → 1/w`) en la transformación.
- **Por qué importa**: si el frustum de render no coincide exactamente con el frustum de culling
  (`r_fovx/r_fovy`), las superficies cerca de los bordes aparecen/desaparecen al moverte. QuakeSpasm-DC
  documenta este bug explícitamente (`pvr_rmain.c:50-65`): la proyección debe derivar de
  `r_refdef.vrect` y `r_fovx/r_fovy`, NO del aspect fijo del framebuffer.

| Necesidad (equivale a GL) | Solución sh4zam / PVR |
|---|---|
| `glFrustum` / `gluPerspective` (R_SetPerspective, gl_main.c:801) | Reutilizar la matriz de proyección GL ya computada (`PVR_LoadProjection`) |
| Cadena `glRotatef/glTranslatef` (R_SetupGL, gl_main.c:842) | Reutilizar la modelview GL ya computada (`PVR_LoadModelview`) |
| Combinar + cargar en hardware | `shz_mat4x4_apply` + `shz_xmtrx_load_4x4` |
| Transformar vértice | `shz_xmtrx_transform_vec4` (**instrucción FTRV** del SH-4) |
| Envío de geometría | `pvr_dr_target`/`pvr_dr_commit` (store queues) |
| Reference de pipeline completo | QuakeSpasm-DC `pvr_rmain.c` + `pvr_rmath.c` |

### 3.2 Estado del port: QuakeSpasm-DC es la referencia implementada

El árbol `pvr_*.c` de QuakeSpasm-DC es la implementación completa que este plan persigue. Mapa de
módulos equivalente (referencia directa para el port):

| Módulo Makroncast (nuevo) | Equivalente probado | Función |
|---|---|---|
| `pvr_backend.c` | `pvr_backend.c` | init PVR/display, frame lifecycle, list ordering |
| `pvr_rmath.c` | `pvr_rmath.c` | matrices GL→XMTRX, transform + 1/w |
| `pvr_context.c` | `pvr_context.c` | poly-header cache (blend/env/txr/list → header) |
| `pvr_alloc.c` | `pvr_alloc.c` | allocator VRAM (bitmask 2KB-blocks, OOM fallback) |
| `pvr_image.c` | `pvr_image.c` | upload texturas (VQ, paletted 8bpp, RGB565) |
| `pvr_clip.c` | `pvr_clip.c` | near-plane clipping (obligatorio, ver §4.1) |
| `pvr_surf.c` | `pvr_rsurf.c` | world brush + iluminación por-vértice |
| `pvr_main.c` | `pvr_rmain.c` | escena/orquestación |

---

## 4. Estado de portabilidad (resultado de la exploración)

| Subsistema | Archivo | GL callsites | Datos CPU-side? | Coste de port |
|---|---|---|---|---|
| Frame/scheduler | gl_main.c | 201 | Sí (draws son arrays) | **Medio-Duro**: cámara, GL_POINTS, stencil |
| Mundo brush | gl_surf.c | 57 | Sí (`glpoly_t`) | **Medio**: iluminación por-vértice (ver §4.2), polyoffset |
| Loader BSP | gl_model.c | 1 | n/a | **Trivial** (no dibuja) |
| Alias models | gl_mesh.c | 58 | Sí (lerp CPU + expande) | **Medio-Duro**: depthhack arma, proyección |
| Water/sky | gl_warp.c | 11 | Sí (fans CPU) | **Fácil**: hornear rotación |
| Texturas | gl_image.c | 70 | n/a (upload) | **Medio**: VQ + paletted 8bpp (win VRAM); sin sub-image |
| **Buffer vtx** | gl_buffer.c | 39 | Sí (idx+vtx/tex/clr) | **La pieza clave**: 1 `glDrawElements` a reemplazar |
| Atlas UI | gl_atlas.c | 1 | n/a | **Trivial** |

**Mayor apalancamiento (verificado)**: `gl_buffer.c` centraliza casi toda la geometría en un único
buffer indexado (`gl_buf.vtx/tex/clr/idx`) flushado con un solo `glDrawElements` (línea 287). Todo el
render — world (`gl_surf.c:865` `buf_mtex`, `:842` `buf_singletex`), alias (`gl_mesh.c:752` `buf_alias`),
warp, dlights, 2D — pasa por `R_UpdateGLBuffer` + `R_SetBufferIndices`. Reemplazar ese flush por
`pvr_poly_cxt_t` + `pvr_vertex_t[]` cubre world, alpha, alias, UI, partículas, dlights y sombras.

**Ganancias directas existentes:**
- Texturas **VQ** ya son blobs PVR nativos (`textures/pvr.c` `LoadPVR`/`LoadDT`): el `vq_data` tras el
  header PVRT es exactamente el blob que espera `pvr_txr_load` (empieza por el codebook) → upload
  directo, **sin** el two-step `glCompressedTexImage2DARB`/`glCompressedTexSubImage2DARB` de GLdc.
- Las texturas **WAL son M8 (8bpp palette-indexed)**: con los 4 bancos de paleta de la PVR se suben
  como índices (`PVR_TXRFMT_PAL8BPP`) → **mitad de VRAM** (técnica principal de QuakeSpasm-DC).
- `MEM_Upload8to16` / `MEM_CopyVRAM` / Store Queues ya en `hal_ram.h`.
- `roq_dc.c` ya demuestra el API PVR completo end-to-end.

### 4.1 Near-plane clipping — REQUISITO, no opcional

El hardware PVR **no tiene near-plane clipper**. Un vértice con `w <= 0` hace `1/w` → Inf/NaN y
**cuelga el Tile Accelerator (hard reboot)**. En Quake 2, con movimiento rápido y entidades pasando
tras la cámara, es un crash seguro sin esto. `pvr_clip.c` de QuakeSpasm-DC es el módulo obligatorio:
- Test por vértice `w >= z + PVR_NEAR_CLIP_EPSILON` (con `shz_xmtrx_apply_perspective`, `clip.w = -z_eye`).
- Fast-path all-visible → **triangle strip** sobre el fan convexo (`n` vértices, no `3*(n-2)`), con
  división FSRRA (`shz_invf_fsrra`, ~1-2 ciclos).
- Straddling → clip de aristas en clip-space con interpolación de UV + color (división precisa).
- Makroncast actual **no tiene este clipping** ni en GL: es una de las causas de hang documentadas.

### 4.2 Lightmaps — decisión: iluminación por-vértice (no texturas)

`glTexSubImage2D` no existe en PVR, pero la solución probada no es "reload completo" ni blend
`GL_ZERO/GL_SRC_COLOR`: es **iluminación por-vértice** (`pvr_rsurf.c:95 PVR_LightVertex`):
- Muestrear el lightmap del BSP (`surf->samples`, RAM principal) en cada vértice del `glpoly_t`,
  acumular lightstyles (`d_lightstylevalue`) + dlights dinámicos, y emitir el color como `argb` del
  vértice con un solo pase `MODULATE` (`textura * color_vértice`).
- **Elimina** las texturas de lightmap, la segunda pasada de geometría y la multitexture — los 3
  workarounds de GLdc de golpe. Además descarta el atlas de
  `MAX_LIGHTMAPS=128 × copies × 64KB` (imposible en 8MB VRAM).
- La PVR expresa `dst *= src` como `src*DESTCOLOR + dst*ZERO` (mapeo `PVR_BLEND_DESTCOLOR`), pero en
  este esquema no se necesita para lightmaps.

### 4.3 Rescate de código OpenGL específico de Dreamcast (GLdc → PVR)

El path GL actual contiene código escrito **específicamente para GLdc/PVR** que no hay que descartar:
es lógica de formato, paleta y 8bpp que la PVR consume directamente. Mapa de rescate (dónde está cada
pieza y su adaptación):

| Código GL-DC actual | Dónde | Adaptación a PVR |
|---|---|---|
| **Sistema de paleta** (`R_SetTexturePalette` / `R_SetTexturePaletteInternal`) | gl_image.c:232, 246 | `glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_EXT)` → `pvr_set_pal_format(PVR_PAL_ARGB1555)` + `pvr_set_pal_entry()` en 4 bancos (STD/FBRIGHT/NOBRIGHT/CONCHARS). El pipeline de `pal_current_rgba` ya está en `r_palette.c`; solo cambia el sink. |
| **Texturas 8bpp indexed** (`GL_COLOR_INDEX8_EXT` + paleta compartida) | gl_image.c R_Upload8 path paletted (:1115) | → `pvr_txr_load_ex(indices, vram, w, h, PVR_TXRLOAD_8BPP)` + `PVR_TXRFMT_PAL8BPP`. **Mitad de VRAM.** La lógica "¿paletted vs 16bpp?" se reutiliza. |
| **Texturas VQ** (two-step `glCompressedTexImage2DARB`/`SubImage2DARB`) | textures/pvr.c LoadPVR/LoadDT | → `pvr_txr_load(vq_data, ...)` directo. **El parser PVRT/DcTx (GBIX, header, codebook small-VQ, mips) se reutiliza tal cual; solo cambia el upload.** |
| **Raw RGB stride / NPOT** (`glTexImage2D` + `GL_TEXTURE_TWIDDLE_KOS`) | textures/pvr.c LoadDT branch no-VQ | → `pvr_txr_load` con `PVR_TXRFMT_RGB565/ARGB1555/ARGB4444` + `PVR_TXRFMT_NONTWIDDLED` (NPOT = no-twiddled en PVR). |
| **2D video raw** (`gl_raw_texnum`, `vid_buffer_indexed/rgb`) | gl_draw.c R_DrawStretchRaw (:437) | → scratch VRAM + quad en la lista PT; el path `bits==8` (paleta) mapea a paletted. |
| **Dither 8x8** (GLdc no samplea <8x8) | gl_draw.c R_DrawDitherScreen (:380) | Constante **8x8 POT** se rescata tal cual; upload + quad PT. |
| **`DC_MIN_TEX_SIZE 8`** y **`NextPOT`** | gl_image.c:147, 159 | **Se rescatan**: la PVR tampoco samplea <8x8 y exige POT. |
| **Los 9 stubs GL** (`glPolygonMode`, `glAlphaFunc`, `glPixelStorei`, `glPointSize`, `glHint`, `glPointParameterf/v`, `glClearStencil`, `glStencilMask`) | display/header/qgl.h:34-41 | `glAlphaFunc` → la lista **PT (punch-through)** ES el alpha test de la PVR (fences/gratings). Puntos → quads. Stencil → drop (stereo muerto en DC). PolygonMode/pixelstore/hint → no-op (igual que hoy). |
| **`gl_config.multitexture = false` en DC** | gl_main.c:1577 | Workaround de GLdc (multitexture roto). En PVR **desaparece**: iluminación por-vértice, un solo pase `MODULATE`. |
| **`gl_tex_solid_format = GL_RGBA` en DC** | gl_image.c:170 | GLdc no maneja `GL_RGB` (alignment) → en PVR el formato es explícito por textura (RGB565/ARGB1555/ARGB4444); la restricción muere. |
| **Registro `qGL_TextureID`** | textures/pvr.c extern | Muere: en PVR `image_t` lleva `pvr_vram`/`pvr_fmt`; `R_Bind` solo registra la textura bound para el context cache. |
| **Capture 1024x1024** | gl1_draw.c | Descarte (3MB VRAM, causa de crash documentada); screenshots PVR se resuelven aparte o se omiten. |
| **`GL_ZERO/GL_SRC_COLOR` (modulate lightmap)** | gl_draw.c dither, gl_surf.c blend pass | En PVR = `PVR_BLEND_DESTCOLOR` src + `PVR_BLEND_ZERO` dst (ya mapeado en pvr_context). Solo si se usan lightmaps-textura; con per-vertex no hace falta. |

### 4.4 Frontera base compartida / pvr submission (qué se reutiliza vs qué se reemplaza)

**Principio (quakeSpasm)**: la lógica agnóstica del renderer (walk, culling, chains, glpoly build)
se comparte; **solo la capa de submission se reemplaza**. En quakeSpasm esa lógica ya vive en módulos
neutrales (`r_world.c`, `r_brush.c`); en Makroncast está enredada dentro de archivos `gl_*`, así que
la frontera hay que definirla explícitamente:

| Lógica | Dónde vive hoy | GL calls | Clasificación para el build PVR |
|---|---|---|---|
| Loader MCB1 → `msurface_t` + `glpoly_t` | `gl/gl_mcbsp.c` | **0** | **Compartido** — se linka en ambos builds |
| Loader BSP + submodelos | `gl/gl_model.c` | **1** (`glDefragmentTextureMemory_KOS`) | **Compartido** — el 1 GL call se stubbea bajo `#ifdef RENDERER_PVR` |
| Build `glpoly_t` (`LM_BuildPolygonFromSurface`) | `gl/gl_lightmap.c:198` | **0** | **Compartido** |
| Upload lightmap (`LM_UploadBlock` + atlas) | `gl/gl_lightmap.c:83` | ~10 (`glTexSubImage2D`) | **Solo gl** — con per-vertex la PVR no necesita texturas de lightmap; `#ifdef RENDERER_PVR` → no-op |
| PVS walk + draw world | `gl/gl_surf.c:1148 R_RecursiveWorldNode` | ~30 | **Dividir en F1**: fase de marcado (PVS→chains, compartida) + fase de dibujo (por renderer) |
| Submission world | `gl/gl_buffer.c` (`glDrawElements:287`) | — | **PVR**: `pvr_surf.c` + `pvr_*` (store-queues) |

**Corrección de atribución**: `R_RecursiveWorldNode` **NO está en `r_cull.c`** — está en
`gl_surf.c:1148` (camina y dibuja inline). `r_cull.c` solo aporta `R_CullBox`/`R_SetFrustum`/
`R_AreaVisible` (agnóstico, ya compartido en `REFRESH_MANAGER_OBJS_`).

**F0 pragmático**: el build PVR linka los **loaders compartidos** (`gl_mcbsp.o`, `gl_model.o`,
`gl_lightmap.o` con upload `#ifdef` a no-op) y `pvr_surf.c` implementa **su propio walk** reutilizando
`r_cull.c`. Así el POC anda sin tocar `gl_surf.c`. El refactor mark/draw (para tener UNA sola copia
del walk, sin fork-drift) se hace en F1.

---

## 5. Implementación por fases

### Fase 0 — Prueba de concepto (validar approach): mundo brush con `BUILD_TYPE=pvr`

**Objetivo**: un build `pvr` que solo dibuje el mundo (mayor coste de fill + lightmap), suficiente
para validar viabilidad, rendimiento y el pipeline cámara/clipping/store-queues antes de comprometer
el resto. **Resultado**: `makroncast_dc_pvr_debug.bin`.

- [ ] Nueva carpeta `src/backends/video/pvr/` con `pvr_main.c`, `pvr_backend.c`, `pvr_rmath.c`,
      `pvr_context.c`, `pvr_alloc.c`, `pvr_image.c`, `pvr_clip.c`, `pvr_surf.c` + lista en
      `objs_dreamcast.mk`.
- [ ] `pvr_backend.c`: `vid_init` cable-aware + `pvr_init` con params propios (**sin**
      `SDL_DC_OPENGL_VIDEO`, sin SDL video). Smoke test con 1 triángulo (`PVR_DrawTestTriangle`).
- [ ] **`pvr_clip.c` completo** (no aplazable): test near-plane + fast-path strip + clip de aristas.
- [ ] Cámara: MVP desde `R_SetPerspective`/`R_SetupGL` existentes → XMTRX (`pvr_rmath.c`).
- [ ] **Loaders compartidos en el build PVR**: `gl_mcbsp.c` (0 GL), `gl_model.c` (1 GL,
      `glDefragmentTextureMemory_KOS` stubbeado bajo `#ifdef RENDERER_PVR`) y
      `LM_BuildPolygonFromSurface` (gl_lightmap.c, upload a no-op bajo `RENDERER_PVR`) → `glpoly_t`
      en CPU sin linkar GL (ver §4.4).
- [ ] `pvr_surf.c`: **walk propio** del BSP (reutilizando `R_CullBox`/`R_SetFrustum` de r_cull.c,
      estructura de `R_RecursiveWorldNode` gl_surf.c:1148) + `PVR_EmitPoly` (transform + clip + strip)
      vía `pvr_dr_*` store-queues.
- [ ] **Iluminación por-vértice** desde el lightmap del BSP (`pvr_surf.c`, un solo pase `MODULATE`).
- [ ] Texturas: VQ con `pvr_txr_load` directo + **allocator VRAM** (`pvr_alloc.c`) + OOM fallback.
- [ ] Selector build-time `--rend gldc|pvr` → `makroncast_dc_gldc_<mode>.bin` /
      `makroncast_dc_pvr_<mode>.bin` (GLdc queda fallback con nombre honesto `gldc`; **no** enlace
      de ambos renderers en el mismo binario, ver §8).

### Fase 1 — Completar el 3D

- [x] **Refactor mark/draw del mundo** (anti fork-drift): `R_MarkLeaves` + `R_RecursiveWorldNode` movidos a `refresh/r_world.c` (compartido); `modelorg`/`r_alpha_surfaces` globales. `gl_surf.c` y `pvr_surf.c` consumen las mismas chains (`R_DrawPVRChains`). El rebuild de lightmapchain (GL) quedó en `R_DrawWorld`. UNA sola copia del walk. *(verificado: PC GL + DC PVR linkan)*
- [x] **Alias models** (`pvr_alias.c`): `PVR_DrawEntitiesOnList` (opacas, sin arma/shells aún). MVP por entidad (`PVR_SetupEntityMatrices` = world MVP * translate/rotate/scale, XMTRX). Helpers compartidos movidos a `refresh/r_alias.c` (tablas de normales, `R_LerpVerts`, `R_CullAliasModel`). Iluminación `shadedots * shadelight` + `R_LightPoint`. *(verificado: PC GL + DC PVR linkan)*
- [x] **Water/translúcidos** (`pvr_surf.c PVR_DrawAlphaSurfaces`): TR list con `SRCALPHA` blend; las superficies `SURF_TRANS33/66` del walk compartido (`r_alpha_surfaces`) se emiten con alpha por-vértice (agua/ventanas). Sin animación de warp aún.
- [x] **Sky** (`pvr_sky.c PVR_DrawSky`): cubo centrado en cámara con las 6 texturas env (`sky_images[]` de r_sky.c), OP list, detrás del mundo.
- [x] **Sprites** (`pvr_sprite.c`): quads billboard con `vup/vright`, OP/TR según alpha.
- [x] **Partículas** (`pvr_particle.c`): quads de color sin textura en TR list (punto GL → quad PVR), blend SRCALPHA.
- [x] **Paletted 8bpp** (`PVR_UploadTextureIndexed`): índices 8bpp → `PVR_TXRFMT_PAL8BPP` + banco de paleta (mitad de VRAM); usado en `R_LoadPic` para 8bpp.

### Fase 2 — Los 3 puntos duros (no existen en GLdc)

- [x] **DEPTHHACK del arma** (`pvr_depth_bias` + `PVR_DrawViewModel`): pase del viewmodel (`RF_WEAPONMODEL`) al final del frame con **proyección gun FOV** (`PVR_SetupGunMatrices`, `r_gunfov`) + **`pvr_depth_bias`** sumado al `1/w` emitido (levanta el arma sobre el mundo) + mirror `r_lefthand`. El bias se resetea en `PVR_BeginFrame`. *(el valor 0.1 se sintoniza en HW)*
- [x] **GL_POINTS/stencil** → quads: partículas ya son quads de color (`pvr_particle.c`); stereo/stencil descartados (stencil=0 en DC).
- [x] **2D/UI** (`pvr_draw.c`): `R_DrawFindPic`/`StretchPic`/`PicScaled`/`CharScaled`/`TileClear`/`Fill`/`FadeScreen`/`DitherScreen` como quads en la lista PT (x/y en píxeles, z=1.0). `Draw_InitLocal` carga `conchars`. Cinematics (`R_DrawStretchRaw`) sin wire (F2+).

### Fase 3 — Integración y build

- [ ] `src/backends/video/pvr/` + `PVR_OBJS_` en `objs_dreamcast.mk`.
- [ ] Matriz de 3 builds: PC `gl`, DC `gldc` (fallback, renombrado), DC `pvr` (nuevo) → tres binarios
      en el mirror (ver §8).
- [ ] Renombre del binario DC de GLdc: `makroncast_dc_gl_*` → `makroncast_dc_gldc_*` (Makefile
      TARGET_NAME, launcher, minimum.txt, config.py.example, AGENTS.md).
- [ ] Launcher: menú **GLdc (fallback)** + **PVR (nativo)**; eliminar la entrada `soft` (renderer removido).
- [ ] `./mkdc build` (full DC) compila `gldc` + `pvr` + launcher + assets; el CDI lleva ambos bins.
- [ ] (Opcional, posterior al port) `-O3` en los módulos PVR hot (`pvr_*`, como `Makefile.dreamcast`).

---

## 6. Riesgos y dependencias

| Riesgo | Mitigación |
|---|---|
| **Near-plane clipping ausente → TA hang** | `pvr_clip.c` en F0 (obligatorio). Es la causa #2 de crash ya documentada. |
| Conflicto con SDL2-DC/GLdc por `pvr_init` | El modo PVR puro **no** crea contexto GL; inicializa la PVR directo con KOS. No tocar `SDL_DC_OPENGL_VIDEO`. |
| Frustum de render ≠ frustum de culling (bordes pop) | Reutilizar `R_SetPerspective`/`R_SetupGL` (aspect desde `r_fovx/r_fovy`), no reconstruir a mano. |
| Lightmap sin `glTexSubImage2D` | Iluminación por-vértice desde `surf->samples` (un solo pase `MODULATE`). Probado. |
| OOM de VRAM (atlas 128×copias) | Alocator VRAM con fallback color-only + paletted 8bpp (mitad VRAM). |
| `glDepthRange` arma | `pvr_depth_bias` en `1/w` (probado en QuakeSpasm-DC). |
| Regresión en el path GL | GLdc queda intacto; el PVR es un renderer nuevo paralelo (build-time, binarios distintos). |
| SDL solo para input | Confirmado: `in_dc.c` usa `SDL_INIT_JOYSTICK` sin video; el joystick lee Maple directo. |
| `r_model.c` llama funciones de `gl_model.c` | `gl_model.c` no dibuja (solo `Mod_LoadFaces`/`Mod_LoadSubmodels`); la carga BSP compartida está en `r_model.c`/`gl_mcbsp.c`. Verificar dependencias en F0. |

---

## 7. Referencias

### Makroncast
- `src/backends/video/gl/` — renderer GL actual (gl_main, gl_surf, gl_mesh, gl_warp, gl_image, gl_buffer, gl_atlas).
- `src/backends/video/display/gfx_gl_dc.c` — HAL GFX DC actual (GLdc).
- `src/backends/video/display/vid_sdl_dc.c` / `vid_sdl_common.c` — creación de ventana/contexto SDL.
- `src/backends/video/ref.h` — interfaz `R_*` (funciones directas, sin vtable).
- `src/backends/video/textures/pvr.c` — `LoadPVR`/`LoadDT` (blobs VQ nativos).
- `src/backends/video/textures/wal.c` — texturas M8 8bpp palette-indexed.
- `src/backends/cpu/arch_sh4.h` — integración sh4zam actual.
- `src/backends/video/cin/roq_dc.c` — precedente de API PVR puro.
- IA/analisis-comparativo-quakespasm-dc.md — análisis de estabilidad/arquitectura de QuakeSpasm-DC.

### Referencia implementada (validación externa)
- `q2_sourceports/quakespasm-dc/Quake/pvr_{backend,rmain,rmath,context,alloc,image,clip,rsurf,draw,fog}.c`
  — renderer PVR nativo completo y funcionando (Quake 1 end-to-end).
- `q2_sourceports/quakespasm-dc/Quake/Makefile.dreamcast` — flags build (`-O3` hot paths PVR,
  `pvr_glstub.o`, swaps de video/texmgr).
- `q2_sourceports/quakespasm-dc/Quake/build_dreamcast.sh` — `USE_PVR_RENDER=1` default.

### Toolchain (los paths `reference/...` del plan original NO existen en el repo)
- `$(KOS_BASE)/kernel/arch/dreamcast/include/dc/pvr.h` — `pvr_init_params_t`, listas, blends.
- `$(KOS_BASE)/kernel/arch/dreamcast/include/dc/video.h` — `vid_init`, `vid_check_cable`.
- `$(KOS_PORTS)/sh4zam/...` — `shz_xmtrx_*`, `shz_mat4x4_*`.
- SDL2-DC: `$(KOS_BASE)/addons/src/...` (kosaio) — path OpenGL/framebuffer de `SDL_dreamcast*`.
- IA/archivado/plan-gldc.md — análisis previo de la integración GLdc/SDL2-DC.

---

## 8. Matriz de builds: gl (PC) / gldc (DC) / pvr (DC)

`ref.h` declara las funciones `R_*` **directas** (sin vtable), así que **solo un renderer puede
enlazarse por binario**. El proyecto mantiene 3 compilaciones:

| # | Plataforma | `--rend` | Make target | Binario | Renderer |
|---|---|---|---|---|---|
| 1 | PC | `gl` | `pc.gl` / `pc.debug.gl` | `makroncast_pc{32,64}_gl_<mode>` | OpenGL |
| 2 | DC | `gldc` (alias `gl`) | `gl` / `debug.gl` | `makroncast_dc_gldc_<mode>.<bin/elf>` | GLdc (fallback) |
| 3 | DC | `pvr` | `pvr` / `debug.pvr` | `makroncast_dc_pvr_<mode>.<bin/elf>` | PVR nativo |

- PC y DC-GLdc comparten el código `gl/` (solo cambia el HAL): mantiene ejercitado el renderer
  compartido en DC y da cobertura de regresión.
- `gldc` es el nombre honesto del GL de DC (es GLdc, no desktop GL): distingue bugs, mirror y launcher.
- Los tres coexisten en el mirror; nunca se enlazan a la vez. QuakeSpasm-DC hace lo mismo
  (`USE_PVR_RENDER` compilado, dos builds).

### 8.1 Renombre del binario DC de GLdc (`gl` → `gldc`)

- `Makefile` (branch `gl`, TARGET_NAME):
  `TARGET_NAME := $(if $(PLATFORM_DC),$(TARGET_PREFIX)_gldc_$(MODE),$(TARGET_PREFIX)_gl_$(MODE))`.
  Cubre `.bin` y `.elf`. `BUILD_TYPE=gl` y los targets `gl`/`debug.gl` no cambian.
- `build/engine.py:44-45` `_sync_dc_binaries`: copiar `gldc` + `pvr` (más `gl` durante la transición).
- `launcher/main.c`: `BINARY_GL` → `/cd/makroncast_dc_gldc_debug.bin`; menú GLdc + PVR; eliminar `soft`.
- `minimum.txt`: `makroncast_dc_gl_debug.bin` → `makroncast_dc_gldc_debug.bin` (+ `pvr` cuando exista).
- `config.py.example:41`: `ELF_DC_GL_DEBUG` → `ELF_DC_GLDC_DEBUG`.
- `AGENTS.md`: mirror layout y comandos.

### 8.2 La tooling ya está parametrizada por renderer

`model/paths.py:46-64` (`elf_dc`/`bin_dc`/`mirror_dc_binary`) y `run/engine.py:75-76`
(`_dc_bin_name`) generan `makroncast_dc_{rend}_{type}.bin`; solo hay que abrir validación y sync.

- `build/engine.py` + `run/engine.py`: validadores por plataforma:
  - PC: solo `gl`.
  - DC: `gldc|pvr`, con **alias `gl`→`gldc`** durante la transición (warning en help; TODO eliminar).
- `cmd_dc` `make_target`: `("debug",None|"gl"|"gldc")→"debug.gl"`, `("release",…)→"gl"`,
  `("debug","pvr")→"debug.pvr"`, `("release","pvr")→"pvr"`.
- `cmd_pc`/`runpc`: rechazar `gldc`/`pvr`.

### 8.3 `gldc` y `pvr` son exclusivos de Dreamcast

- `gldc`: solo DC (el GL de PC es desktop OpenGL; el nombre `gl` en PC no cambia).
- `pvr`: solo DC (`PVR_OBJS_` se define en `objs_dreamcast.mk`); targets `pvr`/`debug.pvr` bajo
  `PLATFORM_DC`; `cmd_pc` rechaza `--rend pvr`.
- `rundc --rend pvr|gldc` → `makroncast_dc_pvr|gldc_debug.bin` (resuelto por `_dc_bin_name`).

### 8.4 Flujo de build

- `./mkdc dc --rend gldc` → `makroncast_dc_gldc_<mode>.bin` (loop dev / fallback).
- `./mkdc dc --rend pvr` → `makroncast_dc_pvr_<mode>.bin` (loop dev / PVR).
- `./mkdc build` (full DC) → `gldc` + `pvr` + launcher + assets; CDI con ambos bins, el launcher elige.