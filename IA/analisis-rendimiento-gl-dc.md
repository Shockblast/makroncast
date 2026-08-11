# Análisis de Rendimiento: GL1 en Dreamcast - GLdc / PVR PowerVR

## Metodología

Análisis del renderer OpenGL 1.x de Quake 2 ejecutándose sobre **GLdc**
(implementación OpenGL 1.2 sobre PowerVR CLX2 de Dreamcast, 100MHz).

Este documento se basa en el código fuente de GLdc (`/home/daniel/Documents/projects/reference/GLdc/`)
y cubre solo lo específico de Dreamcast. Para el código GL1 compartido, ver
[`analisis-rendimiento-gl.md`](analisis-rendimiento-gl.md).

---

## Arquitectura GLdc

### Version Reportada
- `GL_VERSION`: `"1.2 (partial) - GLdc 1.1"`
- `GL_RENDERER`: `"PowerVR2 CLX2 100mHz"`
- `GL_VENDOR`: `"KallistiOS / Kazade"`

### Extensiones Disponibles

| Extensión | Estado | Detalle |
|-----------|--------|---------|
| `GL_ARB_multitexture` | ✅ **Full** | 2 texture units. `glActiveTextureARB`, etc. |
| `GL_EXT_paletted_texture` | ✅ **Full** | `glColorTableEXT`, hasta 256 colores |
| `GL_EXT_shared_texture_palette` | ✅ **Full** | `GL_SHARED_TEXTURE_PALETTE_EXT` |
| `GL_KOS_multiple_shared_palette` | ✅ **Full** | 64 bancos de paleta compartida |
| `GL_OES_compressed_paletted_texture` | ✅ **Full** | Pal4/8 RGB/RGBA comprimido |
| `GL_KOS_texture_non_power_of_two` | ✅ **Full** | NPOT vía stride x32. Ancho múltiplo de 32, max 992. CLAMP-only, sin mipmaps, sin paletted |
| `GL_ARB_framebuffer_object` | ⚠️ **Partial** | `glGenFramebuffersEXT` etc. existen, pero render a FBO **no funciona** |
| `GL_KOS_texture_memory_management` | ✅ **Full** | `glDefragmentTextureMemory_KOS()`, queries de VRAM |
| `GL_EXT_texture_lod_bias` | ✅ **Full** | LOD bias via `glTexEnvi` |
| `GL_ARB_vertex_array_bgra` | ✅ **Full** | `GL_BGRA` en `glColorPointer` |
| `GL_ATI_meminfo` | ✅ **Full** | `GL_VBO_FREE_MEMORY_ATI`, etc. |

### Lo que NO está disponible
- `GL_IMG_texture_npot` (no existe - el NPOT es `GL_KOS_texture_non_power_of_two`)
- `GL_ARB_vertex_buffer_object` (no hay VBO)
- `GL_ARB_shader_objects` / GLSL
- Cube maps, textures 1D/3D
- `GL_EXT_blend_func_separate`, `GL_EXT_stencil_wrap`
- Display lists

---

## Internals de GLdc (basado en código fuente)

### State Management

Un solo `GPUState` estático global (`state.c:8-112`). Sistema de dirty flag:
- `GPUState.is_dirty` - cualquier cambio marca dirty
- Al siguiente draw call, dirty → nuevo `PolyHeader` compilado via `CompilePolyHeader()`
- `glEnable`/`glDisable`/`glTexEnvi`/`glBlendFunc`/`glDepthFunc`: O(1), set field + mark dirty

**State changes son baratos** en GLdc. El costo real es `CompilePolyHeader()` (platform.h:395-493)
que traduce GL state a registros PVR TA. Esto ocurre una vez por state-change + draw.

### Matrix Stack (`matrix.c`)

4 stacks (modelview, projection, texture, color), cada una profundidad 32.
- `glRotatef()` (line 204-243): **software** - computa matriz de rotación con `fsincos` (SH-4) o `sinf`/`cosf` (PC)
- `glTranslatef()` / `glScalef()`: construye matriz, llama a `_glMultMatrix()`
- `_glMultMatrix()` (line 174-181): **usa XMTRX hardware** - `mat_load` + `mat_apply` + `mat_store`
- `TransformVertex()` (sh4.h:143-159): `ftrv xmtrx, fv4` - transforma (x,y,z,w) en un solo instruction

**Conclusión**: La multiplicación de matrices es HW-acelerada. La construcción
de matrices de rotación (sin/cos) es software. `AngleVectors()` en Q2 sigue
siendo el bottleneck (ver motor.md), pero `glRotatef` dentro de GLdc al menos
usa fsincos y XMTRX.

### Texture Upload (`texture.c`)

- `glTexImage2D()` (line 1777-2036): upload completo con conversión de formato + twiddle
- `glTexSubImage2D()` (line 2347-2501): update parcial con conversión completa
- Formatos nativos PVR: RGB565, ARGB4444, ARGB1555 (twiddled o no), Pal8, Pal4, VQ
- NPOT: x32-strided mode, UV scaling automático, CLAMP-only, sin mipmaps
- `glDefragmentTextureMemory_KOS()`: desfragmenta VRAM de texturas

### Draw Calls (`draw.c`)

- 3 listas de poly: OP (opaque), PT (punch-through, alpha test), TR (transparent, blend)
- `submitVertices()` (line 833-939): selecciona lista según blend/alpha state, inserta PolyHeader si dirty
- **Multitexture path: draw.c:897-938 está COMENTADO**. El código para 2 texturas existe pero no se ejecuta.
- `glDrawElements()`: soporta GL_UNSIGNED_BYTE/SHORT/INT
- `BATCH_SIZE = 60` (draw_fastpath.inc:17): procesa 60 vértices por batch

### Swap Buffers (`flush.c`)

`glKosSwapBuffers()` (line 117-145):
1. `SceneBegin()` → `pvr_wait_ready()` + `pvr_scene_begin()`
2. Por cada lista no vacía: `SceneListSubmit()` via store queue + `SceneListFinish()`
3. `SceneFinish()` → `pvr_scene_finish()` (renderiza)
4. Limpia las 3 listas

### PVR TA Submission (`sh4.c`)

`SceneListSubmit()` (line 157-389): el corazón de la interacción con PVR.
- Detecta headers vs vertex data
- Near-Z clipping: `visible_mask` check por vértice, clip edges via `_glClipEdge()`
- Perspectiva divide: `x *= 1/w`, `y *= 1/w`, `z = 1/w`
- Push via `sq_fast_cpy` (store queue) a `PVR_TA_INPUT`

### Limitaciones Conocidas del Código

| Issue | Archivo | Impacto |
|-------|---------|---------|
| `glClear(GL_DEPTH_BUFFER_BIT)` es **no-op** | state.c:753-757 | Solo color es limpiado. Q2 llama `glClear(GL_DEPTH_BUFFER_BIT \| GL_COLOR_BUFFER_BIT)` - depth nunca se resetea |
| Multitexture rendering comentado | draw.c:897-938 | `glActiveTextureARB` existe pero el rendering con 2 texturas no se ejecuta |
| `glAlphaFunc` solo acepta `GL_GREATER` | state.c:873-885 | Otros modos fallan |
| `glColorMask` es no-op | state.c:913-918 | No hay forma de deshabilitar writes de color |
| `glPolygonOffset` stored but no aplicado | state.c:895-899 | Offset existe pero no llama a PVR |
| `glReadPixels` no implementado | texture.c:2548-2557 | assert(0) |
| `glCopyTexImage/SubImage` no implementado | texture.c:2503-2546 | assert(0) |
| Compressed mipmaps forzados | texture.c:393-397 | "FIXME: disabling mipmaps on compressed texture causes corruption" |
| Scissor clip a 32px tiles | state.c:985-1027 | `>> 5` conversion, no sub-tile precision |
| Máximo 4 luces | lighting.c | `MAX_GLDC_LIGHTS = 4` |
| No VBO | - | Todo client-side vertex arrays |
| No DMA | sh4.c:36 | PVR configurado con 0 para DMA |

---

## Cost Model Real de GLdc

Basado en el análisis del código fuente:

| Operación | Costo Real | Explicación |
|-----------|------------|-------------|
| `glEnable`/`glDisable` | ~10 ciclos | set boolean + dirty flag. O(1) |
| `glTexEnvi` | ~10 ciclos | set field on texture object + dirty |
| `glBlendFunc` | ~10 ciclos | store 2 enums + dirty |
| `glBindTexture` | ~20 ciclos | pointer swap + dirty |
| `glRotatef` | **~200-500 ciclos** | sin/cos (fsca) + matrix construction + XMTRX multiply |
| `glTranslatef` | ~100 ciclos | matrix build + XMTRX multiply |
| `CompilePolyHeader` | ~200-300 ciclos | translate GL state → PVR registers |
| `sq_fast_cpy` (32 bytes) | ~10 ciclos | store queue burst to PVR TA |
| `glDrawElements` (100 verts) | ~1000-2000 ciclos | attribute fetch + transform + TNL + push |
| `glTexImage2D` (64KB) | ~2-5ms | format conversion + twiddle + VRAM upload |
| `glKosSwapBuffers()` | ~16ms (VSync) | wait + TA flush + render |

**Implicancia**: State changes individuales son baratos. El costo real está en
`CompilePolyHeader` (por cada state-change + draw) y en la transformación de
vértices. **Batch por textura es la optimización correcta** - minimiza headers
nuevos y maximiza throughput de vértices por draw.

---

## Prioridades Revisadas (basado en GLdc real)

### Crítico

| # | Problema | Archivo Q2 | Ganancia | Esfuerzo | Nota |
|---|----------|------------|----------|----------|------|
| 1 | **Eliminar `fflush()` en `R_Bind()`** | `gl1_image.c:319-346` | +5-10% FPS | Bajo (ifdef) | 400-2000 syscalls/frame eliminadas |
| 2 | **Reducir `MAX_VERTICES`** | `gl1_buffer.c` | ~3-5% FPS + 480KB RAM | Bajo (define) | 16384→4096, menos caché pressure |
| 3 | **Pre-escalar UVs NPOT** | `gl1_mesh.c:672-714`, `gl1_main.c:131-186` | ~2-5% FPS | Medio | Elimina 3 matrix ops + mode switch por entidad. En DC con stride automático, cookear texturas a múltiplos de 32 elimina el hack por completo |
| 4 | **Pool persistente partículas** | `gl1_main.c:370-493` | ~1-3% FPS | Bajo | Reemplazar heap alloc/free por pool fijo |

### Alto

| # | Problema | Archivo Q2 | Ganancia | Esfuerzo | Nota |
|---|----------|------------|----------|----------|------|
| 5 | **R_BuildLightMap con LUT gamma** | `gl1_light.c:226-482` | ~2-3% FPS | Medio | Misma técnica que R_ApplyLight en soft |
| 6 | **Pre-calcular LUT alias lighting** | `gl1_mesh.c:94-241` | ~2-4% FPS | Medio | `pal_gammatable` a ITCM/CTCM en SH-4 |
| 7 | **Cache RE_LightPoint por entidad** | `gl1_mesh.c`, `r_light.c` | ~1-2% FPS | Bajo | Cachear BSP walk si entidad no se movió |
| 8 | **Verificar depth buffer management** | `gl1_main.c:844-849` | ~1-2% FPS | Investigar | `glClear(GL_DEPTH_BUFFER_BIT)` es no-op en GLdc - ¿cómo se comporta Q2? |

### Moderado (depende de implementar multitexture)

| # | Problema | Archivo Q2 | Ganancia | Esfuerzo | Nota |
|---|----------|------------|----------|----------|------|
| 9 | **Implementar multitexture rendering** | `draw.c:897-938` en GLdc | +20-30% FPS | **Alto** | Elimina lightmap blend pass. Código existe en GLdc pero comentado - reactivar y testear |
| 10 | **Batch quads 2D** | `gfx_pvr_dc.c:248-272` | ~1-2% FPS | Medio | Usar proyección pre-fija + vertex arrays |
| 11 | **R_RotateForEntity pre-mult** | `gl1_main.c:78-86` | ~1-2% FPS | Medio | `glMultMatrixf` en vez de 4 matrix ops |

---

## Estado Actual de Overrides para DC

Ver archivos en `src/client/refresh/gl1/` y `src/backends/video/`:

| Archivo | Override | Estado |
|---------|----------|--------|
| `gl1_buffer.c:273-286` | Macros `GLBUFFER_VERTEX/TEX/COLOR` con `pal_gammatable` | ✅ |
| `gl1_main.c:131-137` | NPOT UV trick (texture matrix scale) | ✅ |
| `gl1_main.c:180-186` | Reset texture matrix para sprites | ✅ |
| `gl1_main.c:844-849` | Always clear depth, `GL_LEQUAL`, reset gldepth | ✅ |
| `gl1_main.c:1430` | Version check bypass GLdc 1.2 | ✅ |
| `gl1_main.c:382-386` | VLA → heap en particles | ✅ |
| `gl1_image.c:52` | `glBindTexture` → `qGL_TextureID()` | ✅ |
| `gfx_pvr_dc.c:274-280` | `Bridge_GFX_DrawWorld` / `DrawEntity` | ⚠️ Stubs vacíos |
| `gl1_surf.c:272-367` | `GL_COMBINE` no soportado, workaround manual | ⚠️ |
| `r_light.c:112-113` | `Bridge_CPU_Prefetch` en `R_MarkLights()` | ✅ |

---

## Lo Que NO Vale la Pena Optimizar en DC

| Item | Razón |
|------|-------|
| **Forzar multitexture flag en Q2** | Código de rendering multitexture está comentado en GLdc - no serviría de nada |
| **State change minimization** | State changes son O(1) en GLdc. El costo está en `CompilePolyHeader` que ocurre 1 vez por draw |
| **VBO** | GLdc no soporta VBO. Todo es client-side |
| **Shader-based lightmaps** | No hay GLSL en Dreamcast |
| **`glFinish()` / `glFlush()`** | Son no-ops en GLdc |

---

## Checklist de Verificación

- [ ] `fflush()` eliminado en `R_Bind()` para DC (`#ifndef PLATFORM_DC`)
- [ ] `MAX_VERTICES` reducido a 4096 en DC
- [ ] UVs pre-escalados (o texturas cookeadas a stride-friendly sizes)
- [ ] `pal_gammatable` en ITCM/CTCM
- [ ] `R_BuildLightMap` con LUT gamma
- [ ] Pool de partículas persistente
- [ ] `RE_LightPoint` cache por entidad
- [ ] `Bridge_GFX_DrawWorld`/`DrawEntity` implementados
- [ ] Quads 2D batch en vez de immediate mode
- [ ] Investigar depth buffer management (glClear no-op)
- [ ] Multitexture rendering en GLdc reactivado (si el tiempo lo permite)

---

## Documentos Relacionados

- [`analisis-rendimiento-gl.md`](analisis-rendimiento-gl.md) - GL1 code compartido PC+DC
- [`analisis-rendimiento-motor.md`](analisis-rendimiento-motor.md) - Core engine (math, collision, SH4)
- [`analisis-rendimiento-soft.md`](analisis-rendimiento-soft.md) - Software renderer
- [`analisis-rendimiento-pc.md`](analisis-rendimiento-pc.md) - Optimización PC
- [`plan-euler-optimization.md`](plan-euler-optimization.md) - Rotaciones Euler vía XMTRX

---

*Documento generado el 2026-07-18*
*Basado en análisis del código fuente de GLdc (KallistiOS / Kazade) + Yamagi Quake II / Makroncast*
