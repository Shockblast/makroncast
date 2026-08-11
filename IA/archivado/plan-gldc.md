# Plan GLdc - Análisis de Implementación y Mejoras

Documento para consolidar el trabajo entre sesiones de IA.
Basado en revisión cruzada de: Makroncast (`src/`), GLdc (`reference/GLdc/`), SDL2-DC (`reference/SDL2-DC/`).

---

## Índice

1. [Resumen de Arquitectura](#1-resumen-de-arquitectura)
2. [Secuencia de Inicialización](#2-secuencia-de-inicialización)
3. [Problemas Identificados](#3-problemas-identificados)
4. [Funcionalidades GLdc: Inventario Completo](#4-funcionalidades-gldc-inventario-completo)
5. [Plan de Mejoras](#5-plan-de-mejoras)
6. [Dependencias y Riesgos](#6-dependencias-y-riesgos)
7. [Referencias](#7-referencias)

---

## 1. Resumen de Arquitectura

Makroncast usa **GLdc** como backend gráfico para Dreamcast a través de un patrón Bridge de 3 capas:

```
Engine (Quake II)
  │
  ▼
GL1 Renderer  (src/client/refresh/gl1/)
  │  gl1_main.c, gl1_image.c, gl1_surf.c, gl1_mesh.c, ...
  │  Llaman a RI_*( )  (ref interface)
  ▼
Bridge_GFX_*  (src/backends/bridge_gfx.h → gfx_pvr_dc.c)
  │  Bridge_GFX_Init / Tex_Upload / SetBlend / SetPalette / SwapBuffers ...
  │
  ├──► GLdc (libGLdc.a)
  │      glKosInitEx, glKosSwapBuffers, glColorTableEXT, ...
  │      ▼
  │     PVR (PowerVR) - hardware real
  │
  └──► SDL2-DC (kosaio fork)
         SDL_GL_CreateContext → DREAMCAST_GL_Initialize → glKosInitEx
         SDL_GL_MakeCurrent  → DREAMCAST_GL_MakeCurrent → glKosInit()
```

### Archivos Clave

| Archivo | Rol |
|---------|-----|
| `src/backends/video/gfx_pvr_dc.c` | Bridge GFX → GLdc (paleta, blend, swap, textures) |
| `src/backends/video/vid_sdl_dc.c` | SDL2-DC window/context creation |
| `src/backends/video/vid_sdl_common.c` | Init SDL, llama a `Bridge_Vid_DC_PreInit` |
| `src/backends/video/vid_main.c` | `GLimp_*` dispatcher → Bridge |
| `src/client/refresh/gl1/gl1_main.c` | GL1 renderer entry (R_RegisterGL, RI_*) |
| `src/client/refresh/gl1/header/local.h` | `Safe_glTexImage2D`, tex ID mapping |
| `src/backends/video/header/qgl.h` | Stubs GLdc: `glAlphaFunc`, `glPolygonMode`, stencil... |

---

## 2. Secuencia de Inicialización

### 2.1 Flujo Actual (con bugs)

```
main_dc.c
  │
  ▼
Qcommon_Init()
  │
  ▼
GLimp_Init()  ──────────────────────────────────────────┐  (vid_main.c)
  └→ Bridge_Vid_Init()                                   │
       └→ Bridge_Vid_DC_PreInit()  (setea SDL hint)      │
       └→ SDL_Init(SDL_INIT_VIDEO)  (elige backend GL)   │
                                                          │
  ... más init ...                                         │
                                                          │
GLimp_InitGraphics()  ────────────────────────────────────┤  (vid_main.c)
  └→ Bridge_Vid_InitGraphics()                            │
       └→ SDL_CreateWindow(..., SDL_WINDOW_OPENGL)        │
       └→ SDL_GL_CreateContext(window)  ───────────┐      │
       │    └→ DREAMCAST_GL_CreateContext           │      │
       │         └→ DREAMCAST_GL_Initialize        │      │
       │              └→ glKosInitConfig(&cfg)     │      │
       │              └→ cfg.texture_twiddle=G_FALSE│     │
       │              └→ cfg.autosort=GL_FALSE     │      │
       │              └→ cfg.palette=GL_RGBA4      │      │
       │              └→ glKosInitEx(&cfg)  ◄──────┘      │
       │                                                   │
       └→ SDL_GL_MakeCurrent(window, ctx) ──── ¿BUG? ──┐  │
            └→ DREAMCAST_GL_MakeCurrent                 │  │
                 └→ glKosInit()  ← defaults!            │  │
                      └→ glKosInitEx(&defaults)         │  │
                           PERO _initialized=true → no-op │  │
                                                          │  │
re.InitContext(window)  ◄─────────────────────────────────┘  │
  └→ RI_InitContext()                                        │
       └→ Bridge_GFX_Init()  (solo setea flag)               │
                                                              │
R_Init()... R_InitRendererImages()... R_Bind()...            │
  └→ glBindTexture(GL_TEXTURE_2D, 1)  ─── aquí crasheaba ────┘
```

### 2.2 Estado Real de GLdc Post-Init

| Parámetro | Valor SDL2-DC | Comentario Makroncast | Correcto? |
|-----------|---------------|----------------------|-----------|
| `autosort_enabled` | `GL_FALSE` | ✅ (asume correcto) | ✅ Necesario para glDepthFunc |
| `fsaa_enabled` | `GL_FALSE` | no menciona | ✅ OK |
| `internal_palette_format` | `GL_RGBA4` | ❌ dice `GL_RGBA8` | ⚠️ RGBA4 es más rápido, menos calidad |
| `texture_twiddle` | `GL_FALSE` | no menciona | ⚠️ Controlado manualmente por `Safe_glTexImage2D` |

---

## 3. Problemas Identificados

### 🔴 CRÍTICOS (bloquean o corrompen)

| ID | Problema | Archivo | Línea | Detalle |
|----|----------|---------|-------|---------|
| **P1** | `texture_twiddle` inconsistente | SDL2-DC vs `local.h:57-73` | - | SDL2-DC inicia GLdc con `texture_twiddle=GL_FALSE`. Makroncast luego llama `glEnable/glDisable(GL_TEXTURE_TWIDDLE_KOS)` por textura. Si GLdc se inicializó sin twiddle, los enables pueden no tener efecto. Las texturas cuadradas se almacenan no-twiddleadas → peor rendimiento cache PVR. |
| **P2** | `glKosInit()` residual en MakeCurrent | SDL2-DC `SDL_dreamcastopengl.c:262` | 173 | `DREAMCAST_GL_MakeCurrent` llama `glKosInit()` (defaults: twiddle=GL_TRUE, autosort=GL_TRUE). Es no-op por el `_initialized` guard, pero el código es engañoso y sugiere que la config se puede pisar. |
| **P3** | `SDL_GL_MakeCurrent` redundante | `vid_sdl_dc.c:65-71` | 65-71 | `SDL_GL_CreateContext` ya deja el contexto current. La llamada extra solo dispara P2. |
| **P4** | Double `glKosShutdown` | `gfx_pvr_dc.c:86` + SDL2 | 86 | `Bridge_GFX_Shutdown` llama `glKosShutdown()` y SDL2 también lo llama en `SDL_GL_DeleteContext`. Produce duplicado en logs. |

### 🟡 IMPORTANTES (rendimiento o calidad)

| ID | Problema | Archivo | Línea | Detalle |
|----|----------|---------|-------|---------|
| **P5** | Staging buffer no usa PVR VRAM | `gfx_pvr_dc.c:56-60` | 56-60 | `Bridge_GFX_InitSoftwareBuffer` usa `malloc()` en vez de `pvr_mem_malloc()`. GLdc consume toda la VRAM durante init. Impide usar Store Queue para el soft renderer. |
| **P6** | Comentario incorrecto `GL_RGBA8` | `gfx_pvr_dc.c:76` | 76 | Dice `internal_palette_format = GL_RGBA8` pero SDL2-DC usa `GL_RGBA4`. |
| **P7** | `GL_COMBINE` no soportado | `gl1_surf.c:272,327,367` | 272+ | Lightmap blending usa `GL_MODULATE` en vez de `GL_COMBINE`. Menor calidad de iluminación. |
| **P8** | Mipmaps deshabilitados en DC | `gl1_image.c:1020-1022, 980-982` | 1020 | Forzado a `false` para `PLATFORM_DC`. Posible mejora de calidad. |
| **P9** | Stencil shadows rotos | `qgl.h:42-43` | 42-43 | `glClearStencil`, `glStencilMask` son no-ops. `glStencilFunc`, `glStencilOp` también. |
| **P10** | `.dt` (stride) loader no implementado | `stb.c:588` | 588 | Stub: `image = NULL; /* .dt loading not yet implemented */`. No se pueden cargar texturas NPOT stride nativas. |
| **P11** | Falta `gl1_bridge_backend.c` | - | - | Documentado en `IA/makroncast.md` pero nunca creado. La lógica de bridge está dispersa en `gl1_main.c`. |

### 🟢 MENORES (cosmética / limpieza)

| ID | Problema | Archivo | Línea | Detalle |
|----|----------|---------|-------|---------|
| **P12** | Prints de debug temporales activos | `frame.c`, `r_image.c`, `gl1_image.c` | varios | Prints granulares para debug del crash R_Bind. Decidir cuáles dejar. |
| **P13** | Falta regenerar `pics/16to8.dat` | - | - | Necesario para builds con paletted textures. |
| **P14** | Los stubs de `qgl.h` no están documentados | `qgl.h:34-43` | 34-43 | `glPolygonMode`, `glAlphaFunc`, `glPixelStorei`, `glPointSize`, `glHint`, `glPointParameterf/v`, `glClearStencil`, `glStencilMask` son no-ops sin advertencia. |

---

## 4. Funcionalidades GLdc: Inventario Completo

### 4.1 ✅ Correctamente implementadas en Makroncast

| Funcionalidad | API GLdc | Archivo Makroncast | Notas |
|---|---|---|---|
| Buffer swap | `glKosSwapBuffers()` | `gfx_pvr_dc.c:97,191` | |
| Shared palette | `glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_8_KOS)` | `gfx_pvr_dc.c:194-205` | Token 0x8033 (GLdc specific) |
| Twiddle control por textura | `glEnable/Disable(GL_TEXTURE_TWIDDLE_KOS)` | `local.h:57-73` | `Safe_glTexImage2D` wrapper |
| VRAM defrag | `glDefragmentTextureMemory_KOS()` | `gl1_model.c:522-528` | |
| VRAM stats | `GL_FREE/USED/CONTIGUOUS_TEXTURE_MEMORY_KOS` | `gl1_misc.c:250-280` | |
| VQ compressed textures | `glCompressedTexImage2DARB()` con `_TWID_KOS` formats | `pvr.c` | `.pvr` file loader |
| Texture ID mapping | `qGL_TextureID()` + `#define glBindTexture` | `local.h:47-55` | |
| Blend modes | ALPHA, ADD, FILTER, PUNCHTHROUGH | `gfx_pvr_dc.c:107-131` | |
| NPOT workaround | Texture matrix `glScalef` para UV | `gl1_mesh.c:672-679` | |
| Paletted textures | `GL_COLOR_INDEX8_EXT` + `glColorTableEXT` | `gl1_image.c:1138-1269` | |

### 4.2 ⚠️ Con workarounds o limitaciones

| Funcionalidad | Limitación | Archivo | Alternativa |
|---|---|---|---|
| `GL_COMBINE` (multitexture lightmap) | No soportado por GLdc | `gl1_surf.c:272,327,367` | Usa `GL_MODULATE` |
| `glPolygonMode` (wireframe) | Stub no-op | `qgl.h:34` | No hay wireframe en DC |
| `glAlphaFunc` | Stub no-op (PVR usa GL_GREATER nativo) | `qgl.h:35` | PUNCHTHROUGH funciona vía otro camino |
| `glPointSize`, `glPointParameter*` | Stubs no-op | `qgl.h:37,40,41` | Puntos tamaño fijo |
| Stencil (`glStencilFunc/Op/Mask`, `glClearStencil`) | Stubs no-op | `qgl.h:42-43` | Stencil shadows no funcionan |
| `glHint` | Stub no-op | `qgl.h:38` | Sin efecto |
| `glPixelStorei` | Stub no-op | `qgl.h:36` | Sin efecto |
| Mipmaps en DC | Forzado a `false` | `gl1_image.c:1020-1022` | Desactivado por compatibilidad |
| Version check | GLdc 1.2 < requerido 1.4 | `gl1_main.c:1394-1401` | Bypass con mensaje |

### 4.3 ❌ Extensiones GLdc no usadas por Makroncast

| Extensión GLdc | Token / API | Potencial uso |
|---|---|---|
| `GL_KOS_multiple_shared_palette` | `GL_SHARED_TEXTURE_PALETTE_0_KOS` a `_63_KOS` | Múltiples paletas simultáneas (no necesario para Q2) |
| `GL_IMG_texture_npot` | `GL_IMG_texture_npot` | NPOT nativo sin padding (si GLdc lo soporta) |
| `gluBuild2DMipmaps` | GLU | Generación de mipmaps (actualmente deshabilitado) |
| `glGenerateMipmap` | Extension | Mipmaps automáticos |
| `GL_ATI_meminfo` | `GL_VBO_FREE_MEMORY_ATI` | Más info de memoria |
| `GL_ARB_framebuffer_object` | FBOs | Post-processing, efectos (no usado por Q2) |

---

## 5. Plan de Mejoras

### 5.1 Priorización

| Priority | IDs | Esfuerzo | Impacto |
|----------|-----|----------|---------|
| 🔴 Alta | P1, P2, P3, P4, P6 | 1-2 horas | Corrección de init, estabilidad |
| 🟡 Media | P5, P7, P8, P10, P11 | 1-3 días | Rendimiento, calidad, features |
| 🟢 Baja | P9, P12, P13, P14 | 1-2 horas | Limpieza, documentación |

### 5.2 🔴 Cambios de Inicialización (Prioridad Alta)

#### **A - Eliminar `SDL_GL_MakeCurrent` redundante**
- **Archivo**: `src/backends/video/vid_sdl_dc.c`
- **Líneas**: 65-71
- **Acción**: Eliminar el bloque:
  ```c
  if (SDL_GL_MakeCurrent(window, gl_context) < 0)
  {
      Com_Printf("Bridge_Vid: Making OpenGL Context current failed: %s\n", SDL_GetError());
      return false;
  }
  ```
- **Razón**: `SDL_GL_CreateContext` ya deja el contexto current. La llamada extra dispara el bug del kosaio fork (`glKosInit()` sin config).
- **Riesgo**: Bajo.

#### **B - Re-aplicar config GLdc explícitamente tras `SDL_GL_CreateContext`**
- **Archivo**: `src/backends/video/vid_sdl_dc.c`
- **Acción**: Añadir tras `SDL_GL_CreateContext`:
  ```c
  #include <GL/glkos.h>  // si no está ya incluido transitivamente

  GLdcConfig glcfg;
  glKosInitConfig(&glcfg);
  glcfg.autosort_enabled = GL_FALSE;
  glcfg.fsaa_enabled = GL_FALSE;
  glcfg.texture_twiddle = GL_TRUE;    // Q2 renderer espera twiddle activo
  glcfg.internal_palette_format = GL_RGBA4;
  glKosInitEx(&glcfg);
  ```
- **Razón**: Defensa en profundidad. La config de SDL2-DC podría ser distinta.
- **Riesgo**: Medio. `glKosInitEx` tiene guard `_initialized`, es reentrante seguro.

#### **C - Corregir comentario engañoso en `gfx_pvr_dc.c`**
- **Archivo**: `src/backends/video/gfx_pvr_dc.c`
- **Línea**: 75-77
- **Cambio**: `GL_RGBA8` → `GL_RGBA4`

#### **D - Eliminar `glKosShutdown` duplicado**
- **Archivo**: `src/backends/video/gfx_pvr_dc.c`
- **Línea**: 86
- **Acción**: Comentar `glKosShutdown()`. Dejar que SDL2 lo maneje en `SDL_GL_DeleteContext`.
- **Razón**: Double shutdown corrompe estado.

### 5.3 🟡 Mejoras de Renderizado (Prioridad Media)

#### **E - Investigar `texture_twiddle`**
- **Archivo**: `src/client/refresh/gl1/header/local.h:57-73`
- **Acción**: Verificar que `Safe_glTexImage2D` funciona correctamente cuando GLdc se inicia con `texture_twiddle=GL_FALSE` (control manual por textura). Si no funciona, cambiar a `texture_twiddle=GL_TRUE` en el Cambio B.
- **Prueba**: Buildear DC debug y verificar que texturas se ven correctamente.

#### **F - Evaluar `internal_palette_format = GL_RGBA8`**
- **Archivo**: SDL2-DC (`config.internal_palette_format`)
- **Acción**: Probar con `GL_RGBA8` para mejor calidad de color en paletas.
- **Trade-off**: Más lento pero para Quake 2 puede ser aceptable.

#### **G - Habilitar mipmaps condicionalmente**
- **Archivo**: `src/client/refresh/gl1/gl1_image.c:1020-1022`
- **Acción**: Investigar si GLdc soporta mipmaps con texturas no-comprimidas. Si sí, habilitar para texturas que no sean VQ.
- **Riesgo**: GLdc tiene bugs con mipmaps en VQ comprimido (FIXME en `texture.c`).

#### **H - Implementar `.dt` stride loader**
- **Archivo**: `src/backends/video/files/stb.c:588`
- **Acción**: Implementar loader para texturas NPOT stride (formato `.dt`) usando `GL_KOS_texture_non_power_of_two`.
- **Beneficio**: Evita el UV trick y overhead de texture matrix.

### 5.4 🟢 Limpieza y Documentación (Prioridad Baja)

#### **I - Limpiar prints de debug**
- **Archivos**: `src/common/frame.c`, `src/client/refresh/r_image.c`, `src/client/refresh/gl1/gl1_image.c`
- **Acción**: Evaluar cuáles dejar (diagnóstico futuro) y cuáles quitar.

#### **J - Regenerar `pics/16to8.dat`**
- **Acción**: Usar herramienta q2 para regenerar desde `pics/16to8.pcx`. Añadir a `stuff/dreamcast/dev_assets.txt`.

#### **K - Documentar stubs de `qgl.h`**
- **Acción**: Añadir comentario en `qgl.h` explicando qué funcionalidad se pierde con cada stub.

#### **L - Considerar crear `gl1_bridge_backend.c`**
- **Acción**: Si se quiere la arquitectura documentada, extraer la lógica de bridge de `gl1_main.c` a un archivo dedicado.
- **Prioridad**: Muy baja - la separación actual funciona.

---

## 6. Dependencias y Riesgos

### 6.1 Dependencias entre cambios

```
A (SDL_GL_MakeCurrent) ─► B (re-aplicar config) ─► C (corregir comentario)
                                                      │
                                                      ▼
                                                    D (glKosShutdown)
                                                      │
                                                      ▼
                                              E (texture_twiddle test)
                                                      │
                                              ┌───────┴───────┐
                                              ▼               ▼
                                        F (RGBA8)       G (mipmaps)
```

### 6.2 Riesgos conocidos

| Riesgo | Probabilidad | Impacto | Mitigación |
|--------|-------------|---------|------------|
| `glKosInitEx` reentrante no seguro en otra versión de GLdc | Baja | Crash al aplicar Cambio B | Probar en Flycast + lxdream |
| `texture_twiddle=GL_TRUE` rompe NPOT | Media | Texturas corruptas | `Safe_glTexImage2D` ya maneja NPOT → disable twiddle |
| `GL_RGBA8` reduce FPS en DC | Media | Menor rendimiento | Benchmarks comparativos |
| Mipmaps causan corruption en GLdc | Alta | Artefactos visuales | GLdc tiene FIXME conocido en `_glUpdatePVRTextureContext` |

---

## 7. Referencias

### Código Fuente

| Componente | Ruta |
|------------|------|
| Makroncast Bridge GFX | `src/backends/video/gfx_pvr_dc.c` |
| Makroncast SDL2-DC video | `src/backends/video/vid_sdl_dc.c` |
| Makroncast SDL2 common | `src/backends/video/vid_sdl_common.c` |
| Makroncast GL1 renderer | `src/client/refresh/gl1/` |
| Makroncast GLdc compat | `src/backends/video/header/qgl.h` |
| Makroncast GLdc twiddle wrap | `src/client/refresh/gl1/header/local.h` |
| Reference: GLdc | `/home/daniel/Documents/projects/reference/GLdc/` |
| Reference: GLdc headers | `reference/GLdc/include/GL/glkos.h` |
| Reference: GLdc core | `reference/GLdc/GL/flush.c` (init, swap) |
| Reference: SDL2-DC GL | `reference/SDL2-DC/src/video/dreamcast/SDL_dreamcastopengl.c` |
| Reference: SDL2-DC video | `reference/SDL2-DC/src/video/dreamcast/SDL_dreamcastvideo.c` |
| RAM backend DC | `src/backends/ram/ram_dc.c` |
| PVR file loader | `src/backends/video/files/pvr.c` |

### Documentación Makroncast

| Archivo | Contenido |
|---------|-----------|
| `IA/makroncast.md` | Arquitectura general del proyecto |
| `IA/archivado/TODO-1.md` | Histórico bugs GLdc, crash R_Bind, plan de fixes |
| `IA/archivado/TODO-2.md` | `.dt` loader, formatos textura |
| `IA/archivado/TEXTURE_OPTIMIZATION_PLAN.md` | Pipeline VQ, compresión |
| `IA/archivado/PLAN_VRAM_TRACKING.md` | VRAM metrics |

### Extensiones GLdc Documentadas

Ver `reference/GLdc/include/GL/glkos.h` para la API completa y `reference/GLdc/include/GL/glext.h` para las extensiones.

---

## Apéndice A: Mapa de GLdc a Makroncast

```
GLdc API                           → Makroncast usage
────────────────────────────────────────────────────────────────
glKosInitEx(config)                → SDL2-DC DREAMCAST_GL_Initialize (indirecto)
glKosInit()                        → SDL2-DC DREAMCAST_GL_MakeCurrent (residual, no-op)
glKosSwapBuffers()                 → Bridge_GFX_EndFrame / Bridge_GFX_EndScene
glKosShutdown()                    → Bridge_GFX_Shutdown (DUPLICADO con SDL2)
glColorTableEXT(GL_SHARED_PAL...)  → Bridge_GFX_SetPalette
glDefragmentTextureMemory_KOS()    → Mod_BeginRegistrationImplementation
glGetIntegerv(GL_*_MEMORY_KOS)     → R_GetVRAMStats
glCompressedTexImage2DARB(VQ)      → pvr.c loader
GL_TEXTURE_TWIDDLE_KOS              → Safe_glTexImage2D (control manual)
GL_SHARED_TEXTURE_PALETTE_8_KOS     → Palette upload (0x8033)
```

## Apéndice B: Checklist de Verificación Post-Fixes

- [ ] Build PC debug+release GL + Soft sin errores
- [ ] Build DC debug+release GL sin errores
- [ ] Flycast: Quake 2 arranca y muestra menú principal
- [ ] Flycast: texturas se ven correctamente (no corruptas)
- [ ] Flycast: cinemáticas (RoQ) se ven correctamente
- [ ] Flycast: modelos (MD2) se renderizan correctamente
- [ ] Flycast: iluminación dinámica funciona
- [ ] Flycast: agua/lava (warp) se ve correctamente
- [ ] Flycast: skybox se ve correctamente
- [ ] Solo un "Shutting down GLDC Backend." en el log
- [ ] `Bridge_GFX_Init` comentario refleja config real (RGBA4)
- [ ] Prints de debug temporales limpiados
