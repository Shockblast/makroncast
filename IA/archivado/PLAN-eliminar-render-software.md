# Plan: Eliminación del Renderer de Software (Makroncast)

**Rama origen del rescate:** `last_software` (última versión con render de software)
**Rama de trabajo:** `master`
**Estado:** APROBADO — decisiones incorporadas (sección 6 cerrada)

---

## 1. Objetivo

Eliminar por completo el renderer de software (renderer CPU / 8bpp) del proyecto, quedando
únicamente con el renderer **GL1** (OpenGL en PC y GLdc/PowerVR en Dreamcast).

Antes de borrarlo, **rescatar** toda técnica que aporte valor visual o de rendimiento y que
**no se pueda lograr de forma trivial con OpenGL/PowerVR**. El rescatado se hace primero
(migrar/confirmar en el renderer GL), y la eliminación es un paso posterior.

**Invariante:** no se pierde ninguna característica visual que el motor tuviera con el soft
renderer y que sea alcanzable en hardware. Solo se descarta infraestructura interna del
rasterizador por CPU que no tiene equivalente visual (edged table, spans, surface cache, etc.).

---

## 2. Resumen de investigación

### 2.1 Arquitectura actual

- Solo **un renderer se enlaza a la vez** (`ref.h`): el GL o el Soft. `vid.c` llama a la API `R_*`
  y `refresh/r_*.c` contiene la lógica compartida (imágenes, modelos, luz, cull, sky, warp, sombras).
- El soft renderer vive en `src/backends/video/soft/` (19 archivos `sw_*.c`).
- El renderer GL vive en `src/backends/video/gl/`.
- **No hay referencias externas a símbolos soft-only** (verificado): `vid_buffer`, `vid_colormap`,
  `R_ApplyLight`, `R_InitAlphaMap`, `R_Convert32To8bit`, `R_BuildLightMap`, etc. no se usan fuera de `soft/`.
  → La eliminación es limpia a nivel de símbolos; el trabajo real es limpiar el bridge GFX y los
  structs/guards compartidos.

### 2.2 Qué aporta el soft renderer (catálogo)

| Cvar | Qué hace | Implementación |
|------|----------|----------------|
| `sw_stipplealpha` | Translucidez por dithering (checkerboard 33/66%) | `sw_poly.c:384,442,956-989`, `R_InitAlphaMap` `sw_lut.c:249` |
| `sw_waterwarp` | Warp de agua por onda (sine per-pixel) | `D_WarpScreen` `sw_scan.c:40-111`, `sw_misc.c:354` |
| `sw_overbrightbits` | Overbright del colormap 8bpp | `sw_main.c:1678-1691` |
| `sw_lighting_quality` | 0=DC monocromo, 1=PC full-color | `sw_lut.c:100`, `sw_surf.c:52-153` |
| `sw_custom_particles` | Partículas anulares | `sw_part.c:127-274` |
| `sw_drawflat` / `sw_draworder` | Debug flat-shading / orden de dibujo | `sw_edge.c:1107`, `sw_edge.c:84` |
| `sw_gunzposition` | Posición Z del arma | `sw_alias.c:455` |
| `sw_mipcap`/`sw_mipscale` | Mipmaps por software | `sw_image.c:400-499` |
| `sw_colorlight` (`r_colorlight`) | Luz dinámica coloreada | `sw_light.c:88,159,201` |
| `r_dspeeds`/`sw_polymodelstats` | Estadísticas de timing | `sw_main.c:1285+`, `sw_misc.c:97` |
| `sw_texture_filtering`, `sw_scale` | **Muertos** (registrados sin uso) | — |

---

## 3. ✅ QUÉ RESCATAR (técnicas de valor no triviales en GL/PVR)

Esto es lo que hay que **conservar o migrar** antes de eliminar el soft.

### 3.1 "Software pointparameters" → partículas por quads texturizados
**Referencia del usuario: `gl_particle_method 1`**

- **Ya está implementado en el renderer GL**, no en el soft: `R_DrawParticles2` en
  `gl_main.c:456-582`. Construye en CPU los quads de cada partícula (2 triángulos, 6 vértices)
  con textura de partícula, color por vértice y escala por partícula.
- `gl_particle_method`: `0` = `GL_POINTS` + point parameters (hardware, requiere
  `GL_ARB_point_parameters`), `1` = sprites por quads (software, compatible con PVR).
- **En PowerVR/GLdc no hay `GL_ARB_point_parameters`** (`gl_main.c:597` cae automáticamente al
  método 1), por lo que **el método 1 es OBLIGATORIO para Dreamcast**.
- **Acción:** **CONSERVAR y hacerlo el método por defecto/único.** Evaluar:
  - Hacer `gl_particle_method` por defecto `1` y simplificar/eliminar el path de `GL_POINTS` en PC
    (o mantener ambos en PC, pero garantizar `1` en DC).
  - Revisar la calidad del sprite (inset UV 1/16 para `GL_CLAMP_TO_EDGE`, `gl_particle_square`,
    `R_GetParticleScale`/`R_GetParticleColorRGBA` de `models/particles.c`, compartidos).
- **No es código del soft renderer**, pero es la técnica que el usuario quiere garantizar. Se
  conserva intacta y se puede mejorar.

### 3.2 Water warp por onda (`sw_waterwarp` / `D_WarpScreen`)
**Único efecto del soft renderer sin equivalente directo en GL.**

- El soft hace un **desplazamiento por píxel** con tabla seno (`D_WarpScreen` `sw_scan.c:40-111`,
  tablas `sintable`/`intsintable` desde `r_turbsin`).
- El GL actual solo hace un **skew de frustum** (`gl_main.c:823-828`: `warp = sin(t*1.5)*0.03`),
  que no reproduce la onda por píxel.
- Las tablas seno (`r_turbsin`, `R_InitWarpTables`) ya están en **código compartido**
  `refresh/r_warp.c:14-36` — **NO se borran**.

**Decisión (usuario): rescatar como cvar con patrón `gl_particles_method`.**
- Nuevo cvar: **`gl_waterwarp_method`** (conservando `gl_waterwarp` como on/off + intensidad):
  - `0` = **GL** → skew de frustum actual (`gl_main.c:823-828`, coste ~0).
  - `1` = **software** → warp per-pixel rescatado de `D_WarpScreen`.
  - **Dreamcast:** fallback automático a `1` cuando GLdc no soporta el path GL (mismo patrón que
    `gl_particles_method`, que cae a sprites sin `GL_ARB_point_parameters`).
- **Implementación del método `1` en GL** (no hay framebuffer 8bpp que warpear):
  - **PC:** shader de fullscreen quad que desplaza UVs por seno (recomendado, coste bajo).
  - **Dreamcast/GLdc:** si no hay shaders, **CPU sobre la textura** (leer la frame, desplazar por
    seno en RAM, re-subir) — fiel al soft y sin dependencia de shaders.
  - Default: `gl_waterwarp_method 0` en PC, `1` en Dreamcast.

### 3.3 Partículas por quads (`gl_particle_method`)
**Decisión (usuario): ejemplo de técnica rescatada — SIN cambios.** Ya vive en el renderer GL
(`R_DrawParticles2` `gl_main.c:456-582`); se conserva intacto y garantiza partículas en
PowerVR/GLdc (sin `GL_ARB_point_parameters`). No requiere trabajo.

### 3.4 Tablas y utilidades compartidas (NO borrar)
Aunque no son soft-only, se verifica que se mantienen al eliminar el soft:
- `refresh/r_warp.c` (`r_turbsin`, `R_InitWarpTables`).
- `refresh/r_light.c` (`R_LightPoint`, `R_PushDlights`, `R_MarkLights`).
- `refresh/r_shadows.c` (sombras blob — el GL aporta su propio `R_DrawBlobShadowQuad`).
- `refresh/r_image.c`, `r_palette.c`, `r_model.c`, `r_sky.c`, `r_cull.c`, `r_misc.c`, `r_cvar.c`.
- `models/particles.c` (`R_GetParticleScale`, `R_GetParticleColorRGBA`).

---

## 4. 🔸 QUÉ NO SE RESCATA (infraestructura interna descartable)

No son técnicas visuales transferibles; son el mecanismo del rasterizador por CPU:

| Componente | Archivos |
|------------|----------|
| Framebuffer 8bpp (vid_buffer, swap_frames, d_pzbuffer) | `sw_main.c` |
| Colormap / LUTs de iluminación 8bpp | `sw_lut.c`, `sw_light.c` |
| Rasterizador por edges/spans | `sw_edge.c`, `sw_rast.c`, `sw_scan.c` (salvo `D_WarpScreen`), `sw_poly.c`, `sw_polyset.c`, `sw_aclip.c` |
| Surface cache | `sw_surf.c` |
| Partículas 8bpp | `sw_part.c` |
| Parser BSP / alias / sprite soft | `sw_bsp.c`, `sw_model.c`, `sw_alias.c`, `sw_sprite.c` |
| Draw 2D 8bpp | `sw_draw.c` |
| Stipple alpha (`sw_stipplealpha`) | Blending alfa real de GL/PVR lo supera |
| Partículas custom anulares (`sw_custom_particles`) | GL texturizado es superior |
| Mipmaps soft (`sw_mipcap`/`sw_mipscale`) | Mipmaps hardware nativos |

**Justificación de descartables:**
- `sw_stipplealpha`: la translucidez del soft es dithering 33/66%. El `GL_SRC_ALPHA` de GL/PVR da
  alpha continuo, superior. Descartable.
- `sw_custom_particles`: el GL texturizado da alpha continuo y texturas; superior. Descartable.
- Iluminación por colormap 8bpp (`sw_lighting_quality`, `sw_overbrightbits`): pipeline interno del
  soft; GL usa `GL_RGB_SCALE`/`gl_overbrightbits` y multitextura de lightmap. Descartable como técnica.

---

## 5. 🔷 Plan de eliminación (paso a paso, después del rescate)

### 5.1 Bridge GFX (`hal_gfx`)
- `src/backends/video/display/header/hal_gfx.h:75-76`: eliminar decls de
  `GFX_InitSoftwareBuffer` / `GFX_ShutdownSoftwareBuffer`.
- `gfx_gl_pc.c`:
  - Eliminar la rama `bytes_per_pixel == 1` de `GFX_Tex_Upload` (`:250-289`) y el estado
    `sw_tex`/`sw_rgb_buffer`.
  - Eliminar `GFX_InitSoftwareBuffer`/`GFX_ShutdownSoftwareBuffer` (`:365-390`).
  - **NO tocar** `GFX_EndFrame`/`GFX_DrawQuad2D`/`GFX_BeginScene`/`GFX_EndScene` (display compartido,
    usado también por GL; `GFX_EndFrame` hace el retro-upscaler compartido).
- `gfx_gl_dc.c`:
  - Eliminar el path `pvr_tex_ptr` de staging (`:194-210`) y `GFX_InitSoftwareBuffer`/`GFX_ShutdownSoftwareBuffer` (`:73-110`).
  - **NO tocar** `GFX_GetReservedVRAM` si se usa en otro lado (verificar).
- **`MEM_Upload8to16`** (`ramcast.c:247`, `hal_ram.h:166`, `memory.h:73`): utilidad genérica SH-4
  de conversión 8bpp→RGB565. **Decisión del usuario: CONSERVAR** (no se elimina con el soft).

### 5.2 Structs compartidos y guards en `refresh/`
- `r_shared.h`: eliminar campos soft de `image_t` (`pixels[4]`, `mip_levels`, `transparent`,
  `asset_*`, `:88-91`), de `msurface_t` (`nextalphasurface`, `cachespots`, `:355-356`).
- Quitar los guards `#ifndef RENDERER_SOFT` que ocultan campos GL-only: `glow_image`
  (`r_shared.h:269`), `glowskins` (`r_shared.h:425`), y en `r_model.c:187,495,561`.
- Eliminar el `#define RENDERER_SOFT` / mecanismo de selección de renderer en el build.

### 5.3 Renderer de software (borrar directorio y cvars)
- Eliminar `src/backends/video/soft/` completo.
- Eliminar `sw_cvar.c` y `R_RegisterSW`. El GL ya llama `R_RegisterShared()` primero
  (`gl_cvar.c:71`), así que los shared se registran igual.
- Verificar que ningún `config`/`autoexec.cfg` guardado dependa de cvars `sw_*` (los usuarios con
  `vid_ref soft` o `sw_*` guardados deberán pasar a `vid_ref gl`).

### 5.4 Build system
- `objs_common.mk`: eliminar `SOFT_REFRESH_OBJS_` (`:157-176`) de las listas compuestas.
- `objs_dreamcast.mk` / `objs_pc.mk`: quitar el binario/suffix `_soft` y el target de build.
- `config.mk` / tooling (`stuff/dreamcast/tools/python/build/engine.py`): eliminar el modo
  `--rend soft`, el target `make soft`/`make debug.soft` y el suffix `_soft`.
- `AGENTS.md`: actualizar (ya no existe render de software).

### 5.5 Verificación final
- Build PC GL (`./mkdc pc --rend gl`): compila y arranca a menú + demo.
- Build Dreamcast GL (`./mkdc dc --rend gl`): compila y arranca.
- Confirmar que `gl_particle_method 1` (partículas) funciona en DC (PVR sin point parameters).
- Confirmar waterwarp `gl_waterwarp_method` (0=GL skew, 1=software per-pixel; DC fallback a 1).
- `make pc` / `make pc.debug.gl` siguen produciendo binarios correctos (sin suffix `_soft`).

---

## 6. Decisiones cerradas (usuario)

1. **Waterwarp:** rescatar como cvar `gl_waterwarp_method` (0=GL skew, 1=software per-pixel;
   Dreamcast fallback a software cuando GL no funcione). Implementación: shader en PC, CPU sobre
   textura en Dreamcast/GLdc sin shaders.
2. **`gl_particles_method`:** era un ejemplo de rescate — **sin cambios**, se conserva tal cual.
3. **`MEM_Upload8to16`:** **conservar** como utilidad genérica (no se elimina con el soft).

**Riesgo técnico asumido:** el método `1` de waterwarp en GLdc depende de la disponibilidad de
shaders o de un readback de framebuffer; se valida durante la implementación con fallback al skew GL
si no es viable.

---

## 7. Orden de ejecución propuesto

1. [x] Confirmar decisiones (sección 6).
2. [ ] **Rescate:** (a) conservar `gl_particles_method` sin cambios; (b) implementar
       `gl_waterwarp_method` (0=GL skew, 1=software per-pixel, fallback DC); conservar tablas
       `r_warp.c`.
3. [ ] Commit del rescate en `master` ANTES de tocar el soft.
4. [ ] Eliminar código soft + bridge GFX soft-only + structs/guards.
5. [ ] Limpiar build system y tooling (`_soft`).
6. [ ] Actualizar `AGENTS.md`.
7. [ ] Verificar builds PC/DC GL y comportamiento de partículas + waterwarp.