# Plan: Completar el render PVR nativo usando GL + GLdc como referencia

> **Contexto (propuesta del 2026-09-08):** "revisar el render actual de OpenGL, buscar cómo
> funciona en GLdc, e implementarlo en el render de PVR de Makroncast".
>
> **Veredicto del análisis:** viable y es el camino correcto. GLdc es un traductor GL→PVR ya
> probado: el renderer GL (`gl/`) corre completo en Dreamcast sobre GLdc, así que **cada feature
> del renderer GL ya tiene una implementación PVR funcional dentro de GLdc**. La estrategia no es
> copiar GLdc (implementación GL generalista con state-machine/matrices/immediate-mode que
> reintroduciría overhead), sino **extraer los patrones de uso de la API PVR** de GLdc y aplicarlos
> al renderer nativo `pvr/`, que conserva sus ventajas: iluminación single-pass, upload VQ directo,
> sin state-machine GL.

---

## 1. Estado actual del renderer `pvr/` (nativo, no GLdc)

### Implementado (verificado, linka en PC GL + DC PVR)

| Módulo | Archivo | Estado |
|---|---|---|
| Backend PVR (init/escena/listas) | `pvr_backend.c` | ✅ |
| Matrices GL→XMTRX (FTRV sh4zam) | `pvr_rmath.c` | ✅ |
| Poly-header cache (blend/env/tex) | `pvr_context.c` | ✅ |
| Allocator VRAM | `pvr_alloc.c` | ✅ |
| Upload texturas (VQ/paletted/RGB565) | `pvr_image.c` | ✅ |
| Near-plane clip (obligatorio, TA hang) | `pvr_clip.c` | ✅ |
| World brush + luz por-vértice | `pvr_surf.c` | ✅ |
| Alias MD2 (opacos) | `pvr_alias.c` | ✅ |
| Sprites SP2 (OP/TR) | `pvr_sprite.c` | ✅ |
| Partículas (quads TR) | `pvr_particle.c` | ✅ |
| Sky (cubo centrado en cámara) | `pvr_sky.c` | ✅ |
| Arma viewmodel + depth-bias | `pvr_alias.c` | ✅ |
| 2D/UI (quads PT) | `pvr_draw.c` | ✅ |
| Cinemáticas raw | `pvr_draw.c` | ✅ |
| **Cvars PVR-equivalentes** (flashblend, dlights, partículas, waterwarp) | `pvr_cvar.c` | ✅ |

> **Nota cvars (2026-09-08):** el build PVR antes solo registraba los cvars compartidos
> (`R_RegisterShared()` en `pvr_main.c`); los cvars GL-equivalentes que los features de este plan
> consumen (dlights/flashblend, partículas, waterwarp, glow, polyblend) solo existían en
> `gl_cvar.c` (`R_RegisterGL`), que **no se linka** en el build PVR. Se añadió `pvr_cvar.c` con
> `R_RegisterPVR()` (registra los compartidos primero + los PVR-equivalentes, con los mismos
> nombres `gl_*` para que los configs existentes apliquen sin cambios) y se registra en
> `pvr_main.c:73`. Solo se registran los cvars con contrapartida PVR real; conceptos GL-only
> (multitexture, MSAA, stencil, stereo, anisotropic, filtros, drawbuffer) se omiten por diseño.

> **Nota split (2026-09-08):** los cvars compartidos se migraron a **`r_*`** (convención
> AGENTS.md): `r_norefresh`, `r_clear`, `r_overbrightbits`, `r_particle_*`, `r_dynamic`,
> `r_polyblend`, `r_flashblend`, `r_glow`, `r_minlight` se registran una sola vez en `r_cvar.c`
> (`R_RegisterShared`) y el GL las lee vía `#define gl_* r_*` en `gl/header/local.h`. `pvr_cvar.c`
> quedó como hook `R_RegisterPVR()` (por ahora solo llama `R_RegisterShared()`). `gl_waterwarp*`,
> stereo, texturemode, multitexture etc. quedaron GL-only en `gl_cvar.c`.

> **Nota loaders compartidos (2026-09-08):** el build PVR ya no enlaza ningún `gl/`. Los 3 loaders
> de geometría del mundo se movieron a la capa compartida:
> `gl_mcbsp.c` → `refresh/r_mcbsp.c`, `gl_model.c` → `refresh/r_bsp.c` (el hook GL
> `Mod_BeginRegistrationImplementation` con `glDefragmentTextureMemory_KOS` pasó a `gl_main.c`;
> PVR provee no-op en `pvr_main.c`). `gl_lightmap.c` se dividió: la geometría compartida
> (`LM_BuildPolygonFromSurface`) → `refresh/r_lightmap.c`; el upload/atlas GL queda en
> `gl/gl_lightmap.c`; los stubs PVR (`LM_Begin/Create/End`, `R_RebuildWorldLightmaps`) → nuevo
> `pvr_lightmap.c`. Nueva lista `REFRESH_LOADER_OBJS_` en `objs_common.mk` (siempre linkada);
> `PVR_LOADER_OBJS_` eliminada. Declaraciones compartidas (`LM_*`, `R_SubdivideSurface`,
> `Mod_LoadBrushModelMCBSP`, `Mod_SetParent`) añadidas a `r_shared.h`. Verificado: PC GL + DC
> gldc + DC pvr compilan y linkean (debug y release).

### No implementado (gap vs. el frame GL de `gl_main.c:1252-1288`)

Orden del frame actual en `pvr_main.c:116-139`:

```
R_SetupFrame_PVR → PVR_SetupGLMatrices → R_MarkLeaves
  → PVR_DrawSky
  → R_DrawWorld_PVR
  → PVR_DrawEntitiesOnList
  → PVR_DrawParticles
  → PVR_DrawAlphaSurfaces
  → PVR_DrawViewModel
```

| Feature GL | Referencia GL | En PVR | Impacto visual |
|---|---|---|---|
| **Water/lava warp animado** (`SURF_DRAWTURB` está en `SURF_SKIP_MASK`, `R_SubdivideSurface` es no-op) | `gl_warp.c` (737 líneas) | ❌ saltado | agua estática/ausente — el más visible |
| **Luces dinámicas** (`R_PushDlights` + `R_RenderDlights` flashblend) | `gl_light.c:36-110` | ❌ no llamadas | sin destellos de fuego/rockets |
| **Dlights en el mundo** (`R_AddDynamicLights` sobre `surf->samples`) | `gl_light.c:118-...` | ❌ | superficies no se iluminan dinámicamente |
| **Flares + lens** (`R_RenderFlares` / `R_RenderLensFlares`) | `gl_flare.c` (399) + `refresh/r_flare.h` | ❌ no `pvr_flare.c` | sin glows/lens ghosts |
| **Blob shadows** (`R_DrawBlobShadows`) | `refresh/r_shadows.c` + `gl_main.c:1004` | ❌ | sin sombras circulares |
| **Brush entities** (puertas/plataformas) | `gl_mesh.c` / `gl_model.c` | ❌ `pvr_alias.c:304` salta `mod_brush` | puertas/ascensores invisibles |
| **Beams** (`RF_BEAM`) | `gl_main.c` | ❌ `pvr_alias.c:286` salta | rayo railgun invisible |
| **Alias translúcidos** (`RF_TRANSLUCENT`) | `gl_mesh.c` | ❌ `pvr_alias.c:296` salta | monstruos transparentes rotos |
| **Doble pasada de transparencia** (bajo/sobre agua) | `gl_main.c:1266-1272` | parcial | sprites/partículas no respetan agua |
| Fog (GL_EXP etc.) | sin uso real en GL build (stubs) | ❌ opcional | — |

> **Fog**: `glFogf/fv/i` están stubbeadas en `pvr_glstub.c` y el renderer GL no llama fog en el
> frame normal (solo stubs). Queda como mejora opcional (GLdc `fog.c` + KOS `pvr_fog.h`), no
> bloqueante.

---

## 2. Método: cómo usar GLdc como referencia sin copiarlo

GLdc (referencia en `/home/daniel/Documents/projects/reference/GLdc/GL/`) traduce cada feature GL a
la API PVR. El renderer `pvr/` ya implementa la "frontera compartida" (walk/culling/glpoly se
comparten con `gl/`); solo falta la capa de *submission* de los features listados. Para cada uno:

1. **Leer la implementación GL** (qué geometría/estado produce el feature).
2. **Leer el mapping GL→PVR en GLdc** (cómo se expresa en primitivas/estado PVR).
3. **Portar directamente a `pvr/`** siguiendo los patrones ya usados (`PVR_EmitPoly`,
   `PVR_ListBegin`, `PVR_SetBlend/TexEnv`, `PVR_FlushState`, `pvr_dr_target/commit`).

### Mapa de módulos GLdc útiles

| GLdc archivo | Qué aporta para PVR nativo |
|---|---|
| `GL/state.c` (1256) | Mapping de estado GL→PVR: blend factors (`_glGetGpuBlendSrcFactor/DstFactor`), depth func, alpha-test→PT list |
| `GL/draw.c` (975) | Generación de primitivas, transformación XMTRX (`mat_trans_single3_nodiv`, FTRV), near-plane |
| `GL/texture.c` (2590) | Upload texturas: VQ, paletted 8bpp, RGB565/ARGB4444, twiddle, formato interno |
| `GL/lighting.c` (776) | Iluminación por-vértice (pero el PVR nativo ya la hace más directa con `R_LightPoint`) |
| `GL/fog.c` (138) | `glFogf/fv` → `GPUSetFogLinear/Exp/Exp2` + color |
| `GL/tnl_effects.c` (141) | Transformación + efectos por-vertex |
| `GL/platforms/sh4.c` (429) | Init GPU con params PVR, store-queues (`sq_fast_cpy`) |

### Referencia implementada preferida (QuakeSpasm-DC)

El port Quake 1 PVR nativo (`/home/daniel/Documents/projects/q2_sourceports/quakespasm-dc/Quake/`)
**ya tiene implementados varios de estos features en PVR nativo** — es la hoja de ruta probada y
más cercana al estilo de `pvr/`:

| Feature | QuakeSpasm-DC | Notas |
|---|---|---|
| Water warp | `pvr_warp.c` (351) | subdivide en load + scroll de u/v (`WARPCALC2`, `turbsin[]`), geometría estática |
| World surf + luz | `pvr_rsurf.c` (415) | `PVR_EmitPoly` compartido por world+warp |
| Fog | `pvr_fog.c` (45) | tabla KOS `pvr_fog_table_*` |
| Frame | `pvr_rmain.c` (178) | orden de pasadas |

---

## 3. Implementación por fases

### Fase A — Water/lava warp (`pvr_warp.c`) — mayor impacto visual

**Referencias**: `gl_warp.c` (subdivisión + `WARPCALC2`), QuakeSpasm-DC `pvr_warp.c` (patrón PVR).

Pasos:
- [ ] **Reactivar `R_SubdivideSurface`** en `pvr_image.c:101`: actualmente no-op, dejando el poly
      base. Portar la subdivisión de `gl_warp.c` (`R_SubdividePolygon`, `SUBDIVIDE_SIZE 64`) que
      encadena los trozos en `s->polys->next` (QuakeSpasm-DC `pvr_rsurf.c:93` usa esa cadena).
- [ ] **Quitar `SURF_DRAWTURB` de `SURF_SKIP_MASK`** en `pvr_surf.c:29` y crear un pase dedicado
      `PVR_DrawWaterChains()` (o integrarlo en `PVR_DrawAlphaSurfaces`).
- [ ] **Scroll de u/v por frame**: portar `WARPCALC2(s,t)` de `gl_warp.c:29`/QuakeSpasm-DC
      (`turbsin[256]`, `cl.time`). Geometría estática; solo u/v cambian por vértice → emitir con el
      `PVR_EmitPoly` existente pero con texcoords warpeados y color fullbright.
- [ ] Pasada en la lista **TR** con SRCALPHA (agua translúcida), o **OP** con alpha=texel si la
      superficie es opaca (`SURF_TRANS33/66` decide).

### Fase B — Luces dinámicas en el mundo + flashblend

**Referencias**: `gl_light.c:118 R_AddDynamicLights` (per-vertex), `gl_light.c:36 R_RenderDlight`
(fans aditivos), GLdc `lighting.c`.

Parte 1 — **Dlights en superficies (per-vertex)**:
- [ ] `PVR_LightVertex` (`pvr_surf.c:36`) ya muestrea el lightmap estático. Extenderlo para
      acumular dlights: portar la lógica de `R_AddDynamicLights` (usar `surf->dlightbits` +
      `r_newrefdef.dlights`, fórmula `impact`/`fdist`/`frad`) sumando al color por-vértice antes
      del `MODULATE`. Es la técnica natural del PVR (un solo pase, sin segunda geometría).
- [ ] `R_PushDlights` ya es compartido (r_light.c); verificar que el build PVR lo llama.

Parte 2 — **Flashblend** (`gl_flashblend`, fans aditivos):
- [ ] `PVR_RenderDlights()`: réplica de `R_RenderDlights` como fans de triángulos (18 verts) en la
      lista **TR** con blend aditivo (`PVR_BLEND_ONE`/`PVR_BLEND_ONE`), sin textura
      (`pvr_poly_cxt_col`), depth write off. Reutilizar `R_CullBox(frustum)` para cull por dlight.

### Fase C — Blob shadows

**Referencias**: `refresh/r_shadows.c` (`R_DrawBlobShadows`, callback `shadow_draw_quad_fn`),
`gl_main.c:1004 R_DrawBlobShadowQuad`.

- [ ] `R_DrawBlobShadows` es compartido (r_shadows.c) y ya llama a un callback de quad. Implementar
      `PVR_DrawBlobShadowQuad(const blobshadow_t *)`: quad oscuro (argb ~0x40000000) en la lista
      **TR** (o PT), con depth test GEQUAL, sin textura. Verificar la semántica de
      `blobshadow_t` (posición, escala, orientación).
- [ ] Insertar la llamada en `pvr_main.c` tras `PVR_DrawEntitiesOnList` (mismo orden que
      `gl_main.c:1258`).

### Fase D — Flares y lens flares (`pvr_flare.c`)

**Referencias**: `gl_flare.c` completo (occusión PVS+LOS via `SV_Trace`, fade, ghost table),
`refresh/r_flare.h` (estructuras compartidas `mk_flare_entry_t`).

- [ ] **Reutilizar la lógica de occusión completa** (`R_FlareOcclusionTarget`, PVS + `SV_Trace`,
      `r_flare_dist`) — es agnóstica de renderer (usa `R_IsFlareVisible` de r_flare.h).
- [ ] **Nuevo `pvr_flare.c`**: billboard con la textura `sprites/flare` (glow) + `sprites/lens`
      (ghosts) como quads en la lista **TR**, blend aditivo (`PVR_BLEND_ONE`/`PVR_BLEND_ONE`),
      depth test OFF. Tabla de ghosts de `gl_flare.c:22` portada tal cual.
- [ ] Posición screen-space: transformar el origen del flare con `shz_xmtrx_transform_vec4`
      (matriz de mundo), projectar con `1/w`, tamaño = `size * r_flare_scale` (estilo sprite).
- [ ] Insertar en `pvr_main.c`: `PVR_RenderFlares()` antes del viewmodel y
      `PVR_RenderLensFlares()` después (mismo orden que `gl_main.c:1281-1288`).
- [ ] Registrar cvars de flare (`r_flare`, `r_flare_intens`, `r_flare_dist`, `r_lens`,
      `r_lens_dist`, `r_lens_intens`) — verificar que ya están en el shared `r_cvar.c` o añadirlos
      al registro del build PVR.

### Fase E — Entidades restantes: brush entities, beams, alias translúcidos

**Referencias**: `gl_mesh.c`, `gl_model.c`, `gl_main.c` (R_DrawSpriteModel/beams), QuakeSpasm-DC
`pvr_rsurf.c`/`pvr_alias.c`.

- [ ] **Brush entities** (`mod_brush` en `pvr_alias.c:304`): dibujar el BSP del submodelo con el
      mismo walk que el mundo pero con la MVP de entidad (`PVR_SetupEntityMatrices`) + el `ent.frame`
      para texturas animadas (puertas). Reutilizar `R_RecursiveWorldNode` con un `entity_t`
      apuntando al submodelo (`r_world.c` ya acepta entidades — es el mismo mecanismo del mundo).
- [ ] **Alias translúcidos**: en `pvr_alias.c:296`, en vez de `continue`, emitir en la lista **TR**
      con alpha por-vértice (`entity->alpha` en el argb) y blend SRCALPHA. Se dibujan en la pasada
      translúcida (después de `PVR_DrawAlphaSurfaces`).
- [ ] **Beams** (`RF_BEAM`, `pvr_alias.c:286`): portar el quad del beam de `gl_main.c` — un
      rectángulo entre dos puntos (start/end del entity) orientado con `vup/vright`, en la lista
      **TR**, blend aditivo, textura `sprites/beam` si existe (o color sólido).

### Fase F — Doble pasada de transparencia (bajo/sobre agua)

**Referencias**: `gl_main.c:1266-1272` (partículas/sprites dos veces: una bajo agua sin depth
write, otra sobre agua).

- [ ] Reordenar `pvr_main.c` para replicar:
      1. partículas (bajo agua) + sprites translúcidos (bajo agua)
      2. `PVR_DrawAlphaSurfaces()` (agua, escribe depth)
      3. sprites translúcidos (sobre agua) + partículas (sobre agua)
- [ ] El flag "estamos bajo agua" viene de `R_MarkLeaves` (r_waterlevel) — compartido.

---

## 4. Orden de frame objetivo (`pvr_main.c`)

```
R_SetupFrame_PVR → PVR_SetupGLMatrices → R_MarkLeaves
  → PVR_DrawSky
  → R_DrawWorld_PVR                      (opaco, incluye dlights per-vertex)
  → PVR_DrawEntitiesOnList               (opacos: alias, sprites, brush)
  → PVR_RenderDlights                    (flashblend aditivo)     [Fase B]
  → R_DrawBlobShadows(PVR_DrawBlobShadowQuad)                    [Fase C]
  → PVR_DrawParticles  (bajo agua)                                [Fase F]
  → PVR_DrawEntitiesOnListTranslucent (bajo agua)                 [Fase F]
  → PVR_DrawAlphaSurfaces (agua warp + ventanas, escribe depth)   [Fase A]
  → PVR_DrawEntitiesOnListTranslucent (sobre agua)                [Fase F]
  → PVR_DrawParticles  (sobre agua)                               [Fase F]
  → PVR_RenderFlares                                              [Fase D]
  → PVR_DrawViewModel
  → PVR_RenderLensFlares                                          [Fase D]
```

---

## 5. Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| Warp subdividido excede `PVR_MAX_POLY_VERTS`/buffer | `SUBDIVIDE_SIZE 64` = trozos pequeños; verificar `MAX_SUBDIVIDE_VERTS`/clip limit del QuakeSpasm-DC (`pvr_warp.c` usa los mismos límites) |
| Dlights per-vertex ralentizan el mundo (luz por vértice ya es costosa) | La acumulación solo corre en superficies con `surf->dlightbits`; los `PVR_MAX_POLY_VERTS` mantienen el número de vértices bajo |
| Fans aditivos flashblend con `w<=0` → TA hang | Reutilizar `PVR_EmitPoly` (ya hace near-plane clip) en vez de emitir a mano |
| Flares: SV_Trace por-frame costoso | El gate PVS primero (cheap), LOS solo para flares visibles — ya diseñado en `gl_flare.c` |
| Brush entities: doble walk por frame | El walk compartido es el mismo `R_RecursiveWorldNode`; se reutiliza el mark/draw ya refactorizado |
| VRAM/OPB overflow con más pasadas | `pvr_params` ya configura `opb_overflow_count=2`; validar en HW |
| Regresión en el path GL | `gldc` queda intacto (build separado); el PVR es incremental |

---

## 6. Criterios de aceptación

- [ ] Agua/lava animada (scroll warp) visible y sin parpadeo en superficie.
- [ ] Rockets/explosiones iluminan superficies cercanas (dlights per-vertex).
- [ ] `gl_flashblend` muestra los fans aditivos alrededor de dlights.
- [ ] Blob shadows visibles bajo entidades (`r_shadows 2`).
- [ ] Flares de mapas (`.mfl`/MCFL) con occusión correcta (no brillan a través de paredes).
- [ ] Puertas/plataformas (brush entities) se mueven y se ven; beams del railgun visibles.
- [ ] Monstruos translúcidos correctos en la lista TR.
- [ ] Sin hangs del TA (near-plane clip cubre todos los paths nuevos).
- [ ] FPS estable en la misma zona de bench comparando con el binary `gldc`.

---

## 7. Referencias

### Makroncast (renderer GL actual — qué portar)
- `src/backends/video/gl/gl_warp.c` — subdivisión + warp water/sky (portar a `pvr_warp.c`).
- `src/backends/video/gl/gl_light.c:36,118` — flashblend fans + `R_AddDynamicLights`.
- `src/backends/video/gl/gl_flare.c` — occusión/fade/ghosts (lógica compartible).
- `src/backends/video/gl/gl_main.c:1252-1288` — orden de frame de referencia.
- `src/backends/video/refresh/r_shadows.c` — `R_DrawBlobShadows` compartido (callback).
- `src/backends/video/refresh/r_flare.h` — tipos MCFL compartidos.
- `src/backends/video/refresh/r_world.c` — walk compartido (reutilizable para brush entities).

### GLdc (cómo mapear GL→PVR)
- `/home/daniel/Documents/projects/reference/GLdc/GL/state.c` — blend/depth/alpha→PVR.
- `/home/daniel/Documents/projects/reference/GLdc/GL/draw.c` — primitivas + transformación XMTRX.
- `/home/daniel/Documents/projects/reference/GLdc/GL/fog.c` — GL fog → PVR fog table.
- `/home/daniel/Documents/projects/reference/GLdc/GL/tnl_effects.c` — efectos por-vertex.

### QuakeSpasm-DC (hoja de ruta PVR nativa implementada)
- `/home/daniel/Documents/projects/q2_sourceports/quakespasm-dc/Quake/pvr_warp.c` — agua warp PVR.
- `/home/daniel/Documents/projects/q2_sourceports/quakespasm-dc/Quake/pvr_rsurf.c` — emit compartido world+warp.
- `/home/daniel/Documents/projects/q2_sourceports/quakespasm-dc/Quake/pvr_fog.c` — fog PVR.
- `/home/daniel/Documents/projects/q2_sourceports/quakespasm-dc/Quake/pvr_rmain.c` — orden de frame.

### KOS
- `$(KOS_BASE)/kernel/arch/dreamcast/include/dc/pvr/pvr_fog.h` — `pvr_fog_table_*` (opcional).
- `$(KOS_BASE)/kernel/arch/dreamcast/include/dc/pvr.h` — listas/blends/depth.