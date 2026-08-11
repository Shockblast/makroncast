# PLAN: Refactorización del Módulo Video/Rendering
# =================================================
# Estado: BORRADOR - Esperando revisión
# Fecha: 2026-07-26

## Resumen Ejecutivo

Reorganizar todo el sistema de rendering en un módulo `video/` autocontenido bajo `src/`,
eliminando la dispersión actual entre `client/vid/`, `client/refresh/` y `backends/video/`.
Simultáneamente, eliminar el patrón `refexport_t`/`refimport_t` (vtable de plugin) que es
un vestigio de cuando el renderer era un `.so`/`.dll` dinámico.

**Resultado:** Un módulo `video/` limpio, similar en estructura a `sound/`, con llamadas
directas sin indirección de function pointers.

---

## 1. Arquitectura Actual (ANTES)

```
src/
├── client/
│   ├── vid/                     ← VID layer (wrappers + headers)
│   │   ├── vid.c                  (27 wrappers: R_RenderFrame → re.RenderFrame)
│   │   └── header/
│   │       ├── vid.h              (viddef_t, GLimp_* declarations)
│   │       └── ref.h              (refexport_t 31 ptrs, refimport_t 19 ptrs, GetRefAPI)
│   │
│   ├── refresh/                 ← Renderers (dispersos)
│   │   ├── r_shared.h              (image_t, msurface_t, model_t - tipos compartidos)
│   │   ├── r_local.h               (includes hal_cpu.h)
│   │   ├── r_image.c               (image manager unificado)
│   │   ├── r_model.c               (model manager unificado)
│   │   ├── r_cvar.c                (cvars compartidos)
│   │   ├── r_misc.c, r_sky.c, r_cull.c, r_light.c, r_warp.c, r_shadows.c
│   │   ├── constants/              (warpsin.h, anormtab.h, anorms.h)
│   │   ├── files/                  (stb_image.h, stb_image_resize.h)
│   │   ├── gl1/                    (14 files - OpenGL renderer)
│   │   │   ├── header/local.h      (glconfig_t, glstate_t, glbuffer_t)
│   │   │   └── gl1_*.c
│   │   └── soft/                   (19 files - Software renderer)
│   │       ├── header/local.h      (swstate_t, surfcache_t, edge_t)
│   │       └── sw_*.c
│   │
│   ├── sound/                   ← Sound (ya autocontenido, referencia)
│   │
│   └── cl_*.c, ui_*.c          ← Client core
│
└── backends/
    ├── hal_video.h              ← Display HAL (Display_*)
    ├── hal_gfx.h                ← GFX HAL (GFX_*)
    ├── hal_cpu.h, hal_ram.h, hal_sound.h, ...
    │
    └── video/                   ← Backend video (disperso)
        ├── vid_main.c              (GLimp_* → Display_*)
        ├── vid_sdl_common.c        (SDL init compartido)
        ├── vid_sdl_pc.c / _dc.c    (SDL platform)
        ├── gfx_gl_pc.c             (OpenGL GFX impl)
        ├── gfx_pvr_dc.c           (PVR GFX impl - renombrar a gfx_gl_dc.c)
        ├── header/qgl.h            (GL dispatcher)
        ├── metrics_vram.c/h        (VRAM tracking)
        └── files/                  (DUMPING GROUND - 12 archivos mezclados)
            ├── cin.c                 (video playback - 1076 lines)
            ├── roq.c                 (RoQ playback - DC only)
            ├── stb.c                 (image dispatch + stb_image + upscalers)
            ├── pcx.c, wal.c          (texture decoders)
            ├── dds.c                 (DDS decoder - PC only)
            ├── pvr.c                 (PVR decoder - DC only)
            ├── palette.c             (palette/gamma/LUTs)
            ├── models.c              (BSP/MD2 model loading)
            ├── pvs.c                 (PVS decompression)
            ├── particles.c           (particle scaling/color)
            └── common.c              (r_newrefdef global + R_Printf wrapper - 19 lines)
```

### Problemas identificados

1. **Dispersión:** El rendering toca 3 ubicaciones (`client/vid/`, `client/refresh/`, `backends/video/`)
2. **`files/` es un dumping ground:** 12 archivos de 5 categorías diferentes mezclados
3. **Vtable innecesaria:** `refexport_t` (31 ptrs) + `refimport_t` (19 ptrs) para un plugin que ya no es dinámico
4. **`ui_main.c` rompe abstracción:** Llama `re.*` directamente (20 sites) sin pasar por `vid.c` wrappers
5. **Paths relativos raros:** Los renderers incluyen backends via `../../backends/hal_gfx.h`

---

## 2. Arquitectura Propuesta (DESPUÉS)

### Convención de headers

- `header/` solo cuando hay 3+ headers o la convención de Quake 2 lo exige
- Módulos pequeños (`textures/`, `cin/`, `models/`) tienen el header al lado de los .c

```
src/
├── client/
│   └── cl_*.c, ui_*.c          ← Client core (llamadas directas a R_*)
│
├── video/                       ← MÓDULO UNIFICADO
│   │
│   │  ── Engine Interface ──
│   ├── vid.c                    (R_* wrappers mínimos o eliminados)
│   ├── vid.h                    (viddef_t, GLimp_* declarations)
│   ├── ref.h                    (refdef_t, refimport_t simplificado)
│   │
│   │  ── Display (Windowing/Context) ──
│   ├── display/
│   │   ├── header/
│   │   │   ├── qgl.h              (GL dispatcher)
│   │   │   ├── hal_video.h        (Display_* interface)
│   │   │   └── hal_gfx.h          (GFX_* interface)
│   │   ├── vid_main.c             (GLimp_* → Display_*)
│   │   ├── vid_sdl_common.c
│   │   ├── vid_sdl_pc.c / vid_sdl_dc.c
│   │   ├── gfx_gl_pc.c / gfx_gl_dc.c  (antes gfx_pvr_dc.c, usa GLDC)
│   │   └── metrics_vram.c/h
│   │
│   │  ── Shared Renderer Core ──
│   ├── refresh/
│   │   ├── header/
│   │   │   ├── r_shared.h         (image_t, msurface_t, model_t)
│   │   │   ├── r_local.h          (funciones compartidas del renderer)
│   │   │   └── r_render.h         (decl directas - reemplaza refexport_t)
│   │   ├── r_image.c              (image manager)
│   │   ├── r_model.c              (model manager)
│   │   ├── r_cvar.c               (shared cvars)
│   │   ├── r_misc.c, r_sky.c, r_cull.c, r_light.c, r_warp.c, r_shadows.c
│   │   └── constants/             (warpsin.h, anormtab.h, anorms.h)
│   │
│   │  ── GL1 Renderer ──
│   ├── gl1/
│   │   ├── header/
│   │   │   └── local.h            (glconfig_t, glstate_t, glbuffer_t)
│   │   └── gl1_*.c               (14 files)
│   │
│   │  ── Software Renderer ──
│   ├── soft/
│   │   ├── header/
│   │   │   └── local.h            (swstate_t, surfcache_t, edge_t)
│   │   └── sw_*.c                (19 files)
│   │
│   │  ── Image Decoders ──
│   ├── textures/
│   │   ├── tex.h                  (interfaz del dispatcher)
│   │   ├── tex_main.c             (dispatcher)
│   │   ├── tex_null.c             (null backend)
│   │   ├── tex_cvar.c             (texture cvars)
│   │   ├── pcx.c, wal.c, stb.c
│   │   ├── dds.c, pvr.c
│   │   ├── palette.c
│   │   └── stb_image.h, stb_image_resize.h
│   │
│   │  ── Video Playback ──
│   ├── cin/
│   │   ├── cin.h                  (interno)
│   │   ├── cin.c
│   │   └── roq.c
│   │
│   │  ── Model/World Loading ──
│   ├── models/
│   │   ├── models.h               (interno)
│   │   ├── models.c
│   │   ├── pvs.c
│   │   └── particles.c
│   │
│   │  ── Renderer Utilities ──
│   └── utils/
│       └── common.c              (r_newrefdef, R_Printf)
│
└── backends/                    ← SIN RENDERERS (solo backends no-rendering)
    ├── cpu/, filesystem/, input/, net/, os/, ram/, sound/, system/
    └── (hal_video.h y hal_gfx.h se moven a video/display/header/)
```

### Nota sobre renombramiento

`gfx_pvr_dc.c` → `gfx_gl_dc.c`: el archivo usa GLdc (OpenGL wrapper para PVR),
no PVR directo. Renombrar para reflejar la implementación real. PVR directo
futuro tendría su propio archivo (`gfx_pvr_dc_direct.c` o similar).

### Convención de nombres: R_* (estilo Quake 2)

GL1 actualmente usa prefijo `RI_` (ej. `RI_Init`, `RI_RenderFrame`).
Software actualmente usa prefijo `RE_` (ej. `RE_Init`, `RE_RenderFrame`).

**Decisión:** Unificar todos bajo prefijo `R_` (ej. `R_Init`, `R_RenderFrame`).

Razones:
- Preserva la convención original de Quake 2 (`R_Init`, `R_RenderFrame`, etc.)
- Solo un renderer se linka a la vez (GL1 o Software, nunca ambos),
  así que no hay conflicto de símbolos
- Las funciones compartidas (`r_image.c`, `r_model.c`) ya usan `R_`
- Limpio y consistente - sin ambigüedad de `RI_` vs `RE_`

**Archivo de referencia:**
```
Gl1 (ANTES → DESPUÉS):
  RI_Init          → R_Init
  RI_Shutdown      → R_Shutdown
  RI_RenderFrame   → R_RenderFrame
  RI_BeginFrame    → R_BeginFrame
  RI_EndFrame      → R_EndFrame
  ... (~30 funciones)

Software (ANTES → DESPUÉS):
  RE_Init          → R_Init
  RE_Shutdown      → R_Shutdown
  RE_RenderFrame   → R_RenderFrame
  RE_BeginFrame    → R_BeginFrame
  RE_EndFrame      → R_EndFrame
  ... (~30 funciones)
```

### Cambios clave

| Aspecto | Antes | Después |
|---------|-------|---------|
| Renderer ubicación | `client/refresh/` | `video/refresh/`, `video/gl1/`, `video/soft/` |
| Backend video | `backends/video/` | `video/display/` |
| HAL headers | `backends/hal_video.h`, `hal_gfx.h` | `video/display/header/hal_video.h`, `hal_gfx.h` |
| Texture decoders | `backends/video/files/` (mezclados) | `video/textures/` (limpio) |
| Video playback | `backends/video/files/` | `video/cin/` |
| Model loading | `backends/video/files/` | `video/models/` |
| VID wrappers | `client/vid/vid.c` | `video/vid.c` (simplificado) |
| refexport_t vtable | 31 function pointers | Eliminado - llamadas directas |
| refimport_t vtable | 19 function pointers | Eliminado - includes/externs directos |

---

## 3. Eliminación de refexport_t / refimport_t

### 3.1 Situación actual

```
refexport_t (31 function pointers - renderer → engine):
  Init, Shutdown, PrepareForWindow, InitContext, GetDrawableSize,
  ShutdownContext, IsVSyncActive, BeginRegistration, RegisterModel,
  RegisterSkin, SetSky, EndRegistration, RenderFrame, DrawFindPic,
  DrawGetPicSize, DrawPicScaled, DrawStretchPic, DrawCharScaled,
  DrawTileClear, DrawFill, DrawFadeScreen, DrawStretchRaw,
  SetPalette, BeginFrame, EndFrame, EndWorldRenderpass,
  DrawPicScaledCol, DrawCapturedBackground, DrawLiveDitherOverlay,
  CaptureBackground, CaptureBackground_Cleanup

refimport_t (19 function pointers - engine → renderer):
  Sys_Error, Cmd_AddCommand, Cmd_RemoveCommand, Cmd_Argc, Cmd_Argv,
  Cmd_ExecuteText, Com_VPrintf, FS_LoadFile, FS_FreeFile, FS_Gamedir,
  Cvar_Get, Cvar_Set, Cvar_SetValue, Vid_GetModeInfo, Vid_MenuInit,
  Vid_WriteScreenshot, GLimp_InitGraphics, GLimp_GetDesktopMode,
  Vid_RequestRestart

Call sites:
  re.* : 47 (27 en vid.c, 20 en ui_main.c)
  ri.* : ~133 (en gl1/ y soft/)
```

### 3.2 Estrategia de eliminación

**Fase 1: Convertir ri.* a includes directos**

Los renderers usan `ri.*` para acceder a servicios del engine. Reemplazar con:

```c
// ANTES (en gl1_image.c):
ri.FS_LoadFile(name, &buffer);

// DESPUÉS:
#include "client/common/header/filesystem.h"  // o el header apropiado
FS_LoadFile(name, &buffer);  // llamada directa
```

Los 19 function pointers de `refimport_t` se convierten en declaraciones directas:

| refimport_t pointer | Reemplazo |
|---------------------|-----------|
| `ri.Sys_Error` | `Sys_Error()` (declarado en `common.h`) |
| `ri.Cmd_AddCommand` | `Cmd_AddCommand()` (declarado en `command.h`) |
| `ri.Cmd_RemoveCommand` | `Cmd_RemoveCommand()` |
| `ri.Cmd_Argc` | `Cmd_Argc()` |
| `ri.Cmd_Argv` | `Cmd_Argv()` |
| `ri.Cmd_ExecuteText` | `Cmd_ExecuteText()` |
| `ri.Com_VPrintf` | `Com_VPrintf()` (declarado en `common.h`) |
| `ri.FS_LoadFile` | `FS_LoadFile()` (declarado en `filesystem.h`) |
| `ri.FS_FreeFile` | `FS_FreeFile()` |
| `ri.FS_Gamedir` | `FS_Gamedir()` |
| `ri.Cvar_Get` | `Cvar_Get()` (declarado en `cvar.h`) |
| `ri.Cvar_Set` | `Cvar_Set()` |
| `ri.Cvar_SetValue` | `Cvar_SetValue()` |
| `ri.Vid_GetModeInfo` | `Vid_GetModeInfo()` (declarado en `vid.h`) |
| `ri.Vid_MenuInit` | `VID_MenuInit()` |
| `ri.Vid_WriteScreenshot` | `VID_WriteScreenshot()` |
| `ri.GLimp_InitGraphics` | `GLimp_InitGraphics()` (declarado en `vid.h`) |
| `ri.GLimp_GetDesktopMode` | `GLimp_GetDesktopMode()` |
| `ri.Vid_RequestRestart` | `VID_RequestRestart()` |

**Fase 2: Convertir re.* a llamadas directas**

El engine usa `re.*` para llamar al renderer. Reemplazar con:

```c
// ANTES (en vid.c):
void R_RenderFrame(refdef_t *fd) { if (re.RenderFrame) re.RenderFrame(fd); }

// DESPUÉS (en cl_screen.c directamente):
R_RenderFrame(&cl.refdef);  // declarado en video/refresh/r_shared.h o video/vid.h
```

Los 31 function pointers de `refexport_t` se convierten en declaraciones directas
en un header compartido (ej. `video/vid.h` o `video/refresh/r_shared.h`).

**Fase 3: Eliminar refexport_t, refimport_t, GetRefAPI**

```c
// ref.h simplificado - solo tipos:
typedef struct { /* refdef_t fields */ } refdef_t;
// refexport_t - ELIMINADO
// refimport_t - ELIMINADO
// GetRefAPI() - ELIMINADO
```

### 3.3 Archivos afectados por la eliminación del vtable

| Archivo | Cambio |
|---------|--------|
| `video/vid.h` (antes `client/vid/header/ref.h`) | Eliminar refexport_t, refimport_t, GetRefAPI, EXPORT/IMPORT |
| `video/gl1/gl1_main.c` | Eliminar GetRefAPI(), renombrar RI_* → R_*, reemplazar ri.* |
| `video/soft/sw_main.c` | Eliminar GetRefAPI(), renombrar RE_* → R_*, reemplazar ri.* |
| `video/gl1/gl1_cvar.c` | Reemplazar 48 llamadas ri.Cvar_Get → Cvar_Get directo |
| `video/soft/sw_cvar.c` | Reemplazar 17 llamadas ri.Cvar_Get → Cvar_Get directo |
| `video/refresh/r_cvar.c` | Reemplazar 34 llamadas ri.* → directo |
| `video/gl1/gl1_image.c` | Reemplazar 4 llamadas ri.* → directo |
| `video/gl1/gl1_atlas.c` | Reemplazar 2 llamadas ri.* → directo |
| `video/gl1/gl1_model.c` | Reemplazar 2 llamadas ri.* → directo |
| `video/soft/sw_model.c` | Reemplazar 2 llamadas ri.* → directo |
| `video/soft/sw_rast.c` | Reemplazar 2 llamadas ri.* → directo |
| `video/soft/sw_lut.c` | Reemplazar 4 llamadas ri.* → directo |
| `video/refresh/r_misc.c` | Reemplazar 1 llamada ri.* → directo |
| `video/soft/sw_main.c` | Reemplazar 6 llamadas ri.* → directo |
| `video/gl1/gl1_main.c` | Reemplazar 8 llamadas ri.* → directo |
| `backends/system/sys_dc.c` | Eliminar stub GetRefAPI + Sys_GetProcAddress |
| `client/vid/vid.c` | Eliminar 27 wrappers, simplificar o eliminar |
| `client/cl_image.c` | Actualizar includes (llama funciones del renderer) |
| `client/ui/ui_main.c` | Cambiar 20 llamadas re.* → llamadas directas al renderer |
| `video/vid.c` (nuevo) | Wrappers mínimos o eliminados |

---

## 4. Plan de Implementación (Pasos)

### Fase 0: Preparación
- [ ] Verificar que el build funciona actualmente (`make pc`, `make soft`)
- [ ] Crear branch `refactor/video-module`
- [ ] Documentar el estado actual del build como baseline

### Fase 1: Crear estructura de directorios
- [ ] Crear `src/video/` con subdirectorios: `display/`, `refresh/`, `gl1/`, `soft/`,
      `textures/`, `cin/`, `models/`, `utils/`
- [ ] Crear `src/video/display/header/`
- [ ] Crear `src/video/refresh/header/`
- [ ] Crear `src/video/gl1/header/`
- [ ] Crear `src/video/soft/header/`

### Fase 2: Mover archivos (paths不变，solo ubicación)
**2a: Backend video → video/display/**
- [ ] `backends/video/vid_main.c` → `video/display/vid_main.c`
- [ ] `backends/video/vid_sdl_common.c` → `video/display/vid_sdl_common.c`
- [ ] `backends/video/vid_sdl_pc.c` → `video/display/vid_sdl_pc.c`
- [ ] `backends/video/vid_sdl_dc.c` → `video/display/vid_sdl_dc.c`
- [ ] `backends/video/gfx_gl_pc.c` → `video/display/gfx_gl_pc.c`
- [ ] `backends/video/gfx_pvr_dc.c` → `video/display/gfx_gl_dc.c` (renombrar)
- [ ] `backends/video/header/qgl.h` → `video/display/header/qgl.h`
- [ ] `backends/video/metrics_vram.c` → `video/display/metrics_vram.c`
- [ ] `backends/video/metrics_vram.h` → `video/display/metrics_vram.h`

**2b: HAL headers → video/display/header/**
- [ ] `backends/hal_video.h` → `video/display/header/hal_video.h`
- [ ] `backends/hal_gfx.h` → `video/display/header/hal_gfx.h`

**2c: Refresh shared → video/refresh/**
- [ ] `client/refresh/r_shared.h` → `video/refresh/r_shared.h`
- [ ] `client/refresh/r_local.h` → `video/refresh/r_local.h`
- [ ] `client/refresh/r_image.c` → `video/refresh/r_image.c`
- [ ] `client/refresh/r_model.c` → `video/refresh/r_model.c`
- [ ] `client/refresh/r_cvar.c` → `video/refresh/r_cvar.c`
- [ ] `client/refresh/r_misc.c` → `video/refresh/r_misc.c`
- [ ] `client/refresh/r_sky.c` → `video/refresh/r_sky.c`
- [ ] `client/refresh/r_cull.c` → `video/refresh/r_cull.c`
- [ ] `client/refresh/r_light.c` → `video/refresh/r_light.c`
- [ ] `client/refresh/r_warp.c` → `video/refresh/r_warp.c`
- [ ] `client/refresh/r_shadows.c` → `video/refresh/r_shadows.c`
- [ ] `client/refresh/constants/` → `video/refresh/constants/`

**2d: GL1 renderer → video/gl1/**
- [ ] `client/refresh/gl1/header/local.h` → `video/gl1/header/local.h`
- [ ] `client/refresh/gl1/gl1_*.c` (14 files) → `video/gl1/gl1_*.c`

**2e: Software renderer → video/soft/**
- [ ] `client/refresh/soft/header/local.h` → `video/soft/header/local.h`
- [ ] `client/refresh/soft/sw_*.c` (19 files) → `video/soft/sw_*.c`

**2f: Image decoders → video/textures/**
- [ ] `backends/video/files/pcx.c` → `video/textures/pcx.c`
- [ ] `backends/video/files/wal.c` → `video/textures/wal.c`
- [ ] `backends/video/files/stb.c` → `video/textures/stb.c`
- [ ] `backends/video/files/dds.c` → `video/textures/dds.c`
- [ ] `backends/video/files/pvr.c` → `video/textures/pvr.c`
- [ ] `backends/video/files/palette.c` → `video/textures/palette.c`
- [ ] `client/refresh/files/stb_image.h` → `video/textures/stb_image.h`
- [ ] `client/refresh/files/stb_image_resize.h` → `video/textures/stb_image_resize.h`

**2g: Video playback → video/cin/**
- [ ] `backends/video/files/cin.c` → `video/cin/cin.c`
- [ ] `backends/video/files/roq.c` → `video/cin/roq.c`

**2h: Model/world loading → video/models/**
- [ ] `backends/video/files/models.c` → `video/models/models.c`
- [ ] `backends/video/files/pvs.c` → `video/models/pvs.c`
- [ ] `backends/video/files/particles.c` → `video/models/particles.c`

**2i: Utils → video/utils/**
- [ ] `backends/video/files/common.c` → `video/utils/common.c`

**2j: VID layer → video/**
- [ ] `client/vid/vid.c` → `video/vid.c`
- [ ] `client/vid/header/vid.h` → `video/vid.h` (o `video/header/vid.h`)
- [ ] `client/vid/header/ref.h` → `video/ref.h` (o `video/header/ref.h`)

### Fase 3: Actualizar todos los paths de include

Cada archivo que incluya algo de las rutas antiguas necesita actualización.
Ejemplos:

```c
// ANTES:
#include "../../backends/hal_gfx.h"
#include "../../client/vid/header/ref.h"
#include "../../../../backends/video/header/qgl.h"
#include "../../backends/video/metrics_vram.h"

// DESPUÉS (desde video/gl1/ o video/soft/):
#include "../display/header/hal_gfx.h"
#include "../ref.h"
#include "../display/header/qgl.h"
#include "../display/metrics_vram.h"
```

Archivos que necesitan actualizar includes (estimado ~40 archivos):
- Todos los `video/refresh/r_*.c`
- Todos los `video/gl1/gl1_*.c`
- Todos los `video/soft/sw_*.c`
- `video/display/vid_main.c`
- `video/display/gfx_*.c`
- `video/textures/*.c`
- `video/cin/*.c`
- `video/models/*.c`
- `client/cl_*.c`, `client/cl_image.c`, `client/ui_*.c` (para ref.h/vid.h movido)

### Fase 4: Eliminar refexport_t / refimport_t

**4a: Eliminar `ri.*` en renderers (~133 call sites)**
- [ ] Agregar includes directos de engine headers en cada archivo de renderer
- [ ] Reemplazar `ri.FS_LoadFile(...)` → `FS_LoadFile(...)`
- [ ] Reemplazar `ri.Cvar_Get(...)` → `Cvar_Get(...)`
- [ ] Reemplazar `ri.Cmd_AddCommand(...)` → `Cmd_AddCommand(...)`
- [ ] Reemplazar `ri.Sys_Error(...)` → `Sys_Error(...)`
- [ ] ... (los 19 function pointers)
- [ ] Eliminar `refimport_t ri` global de gl1_main.c y sw_main.c
- [ ] Eliminar `ri = imp;` de GetRefAPI (que ya no existe)

**4b: Eliminar `re.*` en engine (~47 call sites)**
- [ ] En `video/vid.c`: eliminar wrappers que solo hacen `re.Something()`
- [ ] En `client/ui/ui_main.c`: cambiar 20 llamadas `re.*` → llamadas directas
- [ ] En `client/cl_screen.c`, `client/cl_view.c`: cambiar llamadas a través de wrappers → directas

**4c: Eliminar la interfaz de plugin**
- [ ] Eliminar `refexport_t` typedef de ref.h
- [ ] Eliminar `refimport_t` typedef de ref.h
- [ ] Eliminar `GetRefAPI()` declaration de ref.h
- [ ] Eliminar `GetRefAPI()` implementation de gl1_main.c
- [ ] Eliminar `GetRefAPI()` implementation de sw_main.c
- [ ] Eliminar `extern refexport_t re;` y `extern refimport_t ri;`
- [ ] Eliminar `Q2_DLL_EXPORTED` de GetRefAPI (ya no existe)
- [ ] Eliminar `#define EXPORT` / `#define IMPORT` de ref.h (ya no hay .so/.dll)
- [ ] Eliminar stub de `GetRefAPI` en `backends/system/sys_dc.c` (líneas ~404-410)
- [ ] Eliminar `Sys_GetProcAddress` si solo retornaba `GetRefAPI`

**4d: Reemplazar VID_LoadRenderer()**

`VID_LoadRenderer()` (en `video/vid.c`) hoy hace:
```c
// 1. Llena refimport_t ri con function pointers del engine
// 2. Llama re = GetRefAPI(ri) para obtener el vtable del renderer
// 3. Llama re.Init()
```

**Después del refactor**, esta función se simplifica enormemente:
```c
void VID_LoadRenderer(const char *name) {
    // Solo inicializar el renderer directamente
    R_Init();
}
```

Opcionalmente puede eliminarse si `R_Init()` se llama directamente desde
`VID_Init()`.

**4e: Renombrar funciones RI_*/RE_* → R_*** (estilo Quake 2)**

GL1 (`video/gl1/`): Renombrar todas las funciones `RI_*` → `R_*`:
- [ ] `RI_Init` → `R_Init`
- [ ] `RI_Shutdown` → `R_Shutdown`
- [ ] `RI_RenderFrame` → `R_RenderFrame`
- [ ] `RI_BeginFrame` → `R_BeginFrame`
- [ ] `RI_EndFrame` → `R_EndFrame`
- [ ] ... (~30 funciones en gl1_main.c)

Software (`video/soft/`): Renombrar todas las funciones `RE_*` → `R_*`:
- [ ] `RE_Init` → `R_Init`
- [ ] `RE_Shutdown` → `R_Shutdown`
- [ ] `RE_RenderFrame` → `R_RenderFrame`
- [ ] `RE_BeginFrame` → `R_BeginFrame`
- [ ] `RE_EndFrame` → `R_EndFrame`
- [ ] ... (~30 funciones en sw_main.c)

**Nota:** No hay conflicto de símbolos porque solo un renderer se linka
a la vez (`BUILD_TYPE=gl` o `BUILD_TYPE=soft`, nunca ambos).

**4f: Mecanismo de vid_restart**

El `vid_restart` cvar permite cambiar entre renderers (GL ↔ Software)
sin reiniciar el juego. Actualmente funciona así:
```
vid_restart → VID_CheckChanges() → VID_Shutdown() → VID_Init() → VID_LoadRenderer()
```

**Después del refactor**, el flujo se mantiene igual pero simplificado:
```
vid_restart → VID_CheckChanges() → VID_Shutdown() → VID_Init()
  └→ R_Shutdown()     // cleanup del renderer anterior
  └→ R_Init()         // init del nuevo renderer
```

`R_Shutdown()` debe liberar todos los recursos del renderer anterior
(texturas GL, surface cache, lightmaps, etc.) antes de inicializar el nuevo.

**4g: Crear headers de funciones del renderer**
- [ ] Crear `video/refresh/header/r_render.h` con declaraciones directas de funciones del renderer:
  ```c
  // Lifecycle
  qboolean R_Init(void);
  void     R_Shutdown(void);
  int      R_PrepareForWindow(void);
  int      R_InitContext(void *sdl_window);
  void     R_ShutdownContext(void);
  qboolean R_IsVSyncActive(void);
  // Registration
  void     R_BeginRegistration(const char *map);
  struct model_s *R_RegisterModel(const char *name);
  struct image_s *R_RegisterSkin(const char *name);
  void     R_SetSky(const char *name, float rotate, vec3_t axis);
  void     R_EndRegistration(void);
  // Rendering
  void     R_RenderFrame(refdef_t *fd);
  // 2D
  struct image_s *R_DrawFindPic(const char *name);
  void     R_DrawGetPicSize(int *w, int *h, const char *name);
  void     R_DrawPicScaled(int x, int y, const char *pic, float factor);
  void     R_DrawStretchPic(int x, int y, int w, int h, const char *name);
  void     R_DrawCharScaled(int x, int y, int num, float scale);
  void     R_DrawTileClear(int x, int y, int w, int h, const char *name);
  void     R_DrawFill(int x, int y, int w, int h, int c);
  void     R_DrawFadeScreen(void);
  void     R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits);
  // Frame
  void     R_SetPalette(const unsigned char *palette);
  void     R_BeginFrame(float camera_separation);
  void     R_EndFrame(void);
  qboolean R_EndWorldRenderpass(void);
  // Makroncast extensions
  void     R_DrawPicScaledCol(int x, int y, const char *pic, float factor, const float color[3]);
  void     R_DrawCapturedBackground(float alpha, qboolean blur);
  void     R_DrawLiveDitherOverlay(void);
  void     R_CaptureBackground(void);
  void     R_CaptureBackground_Cleanup(void);
  ```

### Fase 5: Actualizar build system

**5a: `objs_common.mk`**
- [ ] Actualizar todos los paths de `client/refresh/r_*.o` → `video/refresh/r_*.o`
- [ ] Actualizar paths de `client/refresh/gl1/*.o` → `video/gl1/*.o`
- [ ] Actualizar paths de `client/refresh/soft/*.o` → `video/soft/*.o`
- [ ] Agregar nuevos objects: `video/textures/tex_main.o`, `video/textures/tex_null.o`
- [ ] Mover `backends/video/files/*.o` → paths correspondientes en `video/`

**5b: `objs_pc.mk`**
- [ ] Actualizar paths de `CLIENT_PLATFORM_OBJS_`:
  ```
  # ANTES:
  backends/video/vid_sdl_common.o   backends/video/vid_sdl_pc.o
  backends/video/gfx_gl_pc.o        backends/video/files/dds.o
  
  # DESPUÉS:
  video/display/vid_sdl_common.o    video/display/vid_sdl_pc.o
  video/display/gfx_gl_pc.o         video/textures/dds.o
  ```

**5c: `objs_dreamcast.mk`**
- [ ] Actualizar paths de `CLIENT_PLATFORM_OBJS_`:
  ```
  # ANTES:
  backends/video/vid_sdl_common.o   backends/video/vid_sdl_dc.o
  backends/video/gfx_pvr_dc.o      backends/video/files/pvr.o
  
  # DESPUÉS:
  video/display/vid_sdl_common.o    video/display/vid_sdl_dc.o
  video/display/gfx_gl_dc.o        video/textures/pvr.o
  ```

**5d: Makefile**
- [ ] Actualizar `-I` include paths si es necesario
- [ ] Verificar que `CORE_OBJS_LIST` incluye los nuevos paths

### Fase 6: Crear nuevos archivos

**6a: `video/textures/tex_main.c`** - Dispatcher de texturas
```c
// Patrón similar a snd_main.c
qboolean Backend_Tex_Init(void) { /* ... */ }
void     Backend_Tex_Shutdown(void) { /* ... */ }
```

**6b: `video/textures/tex_null.c`** - Null backend para builds sin texturas
```c
// Stub functions que satisfacen el linker
qboolean Backend_Tex_Init(void) { return true; }
void     Backend_Tex_Shutdown(void) { }
```

**6c: `video/textures/tex_cvar.c`** - Cvars de texturas
```c
void Tex_Cvar_Init(void) {
    tex_max_size = Cvar_Get("tex_max_size", "0", CVAR_ARCHIVE);
    // ...
}
```

### Fase 7: Verificación

- [ ] Build PC debug: `make pc.debug.soft` y `make pc.debug.gl`
- [ ] Build PC release: `make pc.soft` y `make pc.gl`
- [ ] Build Dreamcast: `make soft` y `make gl`
- [ ] Run PC: `./mkdc runpc --rend soft` y `./mkdc runpc --rend gl`
- [ ] Verificar que no hay warnings nuevos de includes
- [ ] Verificar que no hay undefined symbols
- [ ] Grep final: no queden referencias a paths antiguos

---

## 5. Mapeo de Archivos (Referencia Rápida)

> **Nota:** `backends/video/` NO se elimina en este plan. Se mantiene como
> referencia hasta verificar que todo migró correctamente. Se puede eliminar
> en un pass de limpieza posterior.

| Archivo actual | Archivo nuevo |
|---------------|---------------|
| `client/vid/vid.c` | `video/vid.c` |
| `client/vid/header/vid.h` | `video/vid.h` |
| `client/vid/header/ref.h` | `video/ref.h` |
| `client/refresh/r_shared.h` | `video/refresh/r_shared.h` |
| `client/refresh/r_local.h` | `video/refresh/r_local.h` |
| `client/refresh/r_image.c` | `video/refresh/r_image.c` |
| `client/refresh/r_model.c` | `video/refresh/r_model.c` |
| `client/refresh/r_cvar.c` | `video/refresh/r_cvar.c` |
| `client/refresh/r_misc.c` | `video/refresh/r_misc.c` |
| `client/refresh/r_sky.c` | `video/refresh/r_sky.c` |
| `client/refresh/r_cull.c` | `video/refresh/r_cull.c` |
| `client/refresh/r_light.c` | `video/refresh/r_light.c` |
| `client/refresh/r_warp.c` | `video/refresh/r_warp.c` |
| `client/refresh/r_shadows.c` | `video/refresh/r_shadows.c` |
| `client/refresh/constants/*` | `video/refresh/constants/*` |
| `client/refresh/files/stb_image.h` | `video/textures/stb_image.h` |
| `client/refresh/files/stb_image_resize.h` | `video/textures/stb_image_resize.h` |
| `client/refresh/gl1/header/local.h` | `video/gl1/header/local.h` |
| `client/refresh/gl1/gl1_*.c` (14) | `video/gl1/gl1_*.c` |
| `client/refresh/soft/header/local.h` | `video/soft/header/local.h` |
| `client/refresh/soft/sw_*.c` (19) | `video/soft/sw_*.c` |
| `backends/hal_video.h` | `video/display/header/hal_video.h` |
| `backends/hal_gfx.h` | `video/display/header/hal_gfx.h` |
| `backends/video/vid_main.c` | `video/display/vid_main.c` |
| `backends/video/vid_sdl_common.c` | `video/display/vid_sdl_common.c` |
| `backends/video/vid_sdl_pc.c` | `video/display/vid_sdl_pc.c` |
| `backends/video/vid_sdl_dc.c` | `video/display/vid_sdl_dc.c` |
| `backends/video/gfx_gl_pc.c` | `video/display/gfx_gl_pc.c` |
| `backends/video/gfx_pvr_dc.c` | `video/display/gfx_gl_dc.c` |
| `backends/video/header/qgl.h` | `video/display/header/qgl.h` |
| `backends/video/metrics_vram.c` | `video/display/metrics_vram.c` |
| `backends/video/metrics_vram.h` | `video/display/metrics_vram.h` |
| `backends/video/files/pcx.c` | `video/textures/pcx.c` |
| `backends/video/files/wal.c` | `video/textures/wal.c` |
| `backends/video/files/stb.c` | `video/textures/stb.c` |
| `backends/video/files/dds.c` | `video/textures/dds.c` |
| `backends/video/files/pvr.c` | `video/textures/pvr.c` |
| `backends/video/files/palette.c` | `video/textures/palette.c` |
| `backends/video/files/cin.c` | `video/cin/cin.c` |
| `backends/video/files/roq.c` | `video/cin/roq.c` |
| `backends/video/files/models.c` | `video/models/models.c` |
| `backends/video/files/pvs.c` | `video/models/pvs.c` |
| `backends/video/files/particles.c` | `video/models/particles.c` |
| `backends/video/files/common.c` | `video/utils/common.c` |
| **NUEVOS** | |
| - | `video/textures/tex_main.c` |
| - | `video/textures/tex_null.c` |
| - | `video/textures/tex_cvar.c` |
| - | `video/refresh/header/r_render.h` |

---

## 6. Riesgos y Mitigaciones

| Riesgo | Probabilidad | Impacto | Mitigación |
|--------|-------------|---------|------------|
| Romper paths de include | Alta | Medio | Grep exhaustivo post-mover, build incremental |
| `ui_main.c` usa `re.*` directo | Confirmado | Bajo | Cambiar a llamadas directas en Fase 4b |
| Dependencias circulares entre headers | Media | Alto | Verificar include graph antes de mover |
| `stb.c` contiene `R_LoadImage()` (renderer-level) | Confirmado | Bajo | Dejar en `textures/` - es el dispatch maestro |
| `cin.c` depende de `stb.c` | Confirmado | Bajo | Include relativo: `../textures/stb.c` o header compartido |
| Dreamcast build rompe por paths KOS | Media | Alto | Testear DC build después de cada fase |
| `Q2_DLL_EXPORTED` usado en otros sitios | Baja | Bajo | Verificar que solo estaba en GetRefAPI |
| Rename RI_*/RE_* → R_* rompe links | Media | Medio | Hacer rename en Fase 4e, verificar build inmediatamente |
| `sys_dc.c` stub de GetRefAPI | Confirmado | Bajo | Limpiar en Fase 4c |
| EXPORT/IMPORT macros usadas por game DLL | Baja | Bajo | Verificar antes de eliminar - game.dll no las usa |

---

## 7. Orden de Ejecución Recomendado

```
Fase 0 (Preparación)      ← 10 min
    │
Fase 1 (Crear dirs)       ← 5 min
    │
Fase 2 (Mover archivos)   ← 30 min
    │
    ├── Verificar build intermedio aquí
    │
Fase 3 (Update includes)  ← 45 min  ← LA MÁS PESADA
    │
    ├── Verificar build intermedio aquí
    │
Fase 4a-c (Quitar vtable) ← 40 min
    │
Fase 4d (VID_LoadRenderer)← 10 min
    │
Fase 4e (Renombrar R_*)   ← 30 min  ← MECÁNICO PERO LABORIOSO
    │
Fase 4f (vid_restart)     ← 10 min
    │
Fase 4g (r_render.h)      ← 15 min
    │
    ├── Verificar build intermedio aquí
    │
Fase 5 (Update .mk)       ← 20 min
    │
Fase 6 (Nuevos archivos)  ← 20 min
    │
Fase 7 (Verificación)     ← 30 min
    │
    └── DONE
```

**Tiempo estimado total: ~4 horas**
