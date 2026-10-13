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
- [x] **Reactivar `R_SubdivideSurface`**: movida a `refresh/r_warp.c` (compartida con GL, ya tenía `r_turbsin`). Port de `gl_warp.c` (`R_SubdividePolygon`, `SUBDIVIDE_SIZE 64`) que encadena los trozos en `s->polys`. `gl_warp.c` ya no las define; `pvr_image.c` perdió el no-op.
- [x] **`SURF_DRAWTURB` fuera de `SURF_SKIP_MASK`** (`pvr_surf.c:29`) y despacho: `R_DrawPVRChains` emite warp opaco (`PVR_DrawWaterSurface`), `PVR_DrawAlphaSurfaces` emite warp translúcido (`PVR_DrawWaterSurfaceAlpha`).
- [x] **Scroll de u/v por frame** (`pvr_warp.c`): `PVR_SubmitWaterSurface` port de `R_EmitWaterPolys` (`r_turbsin[256]`, `r_newrefdef.time`, `WARPCALC2`, scroll `SURF_FLOWING`). Geometría estática, solo u/v cambian; color fullbright.
- [x] Pasada **TR** con SRCALPHA para translúcido, **OP** para opaco (las chains compartidas de `r_world.c` ya separan por `TRANS33/66`).
- [x] `r_turbsin` inicializado en `pvr_main.c` R_Init (mismo scale x4 que GL).
- [x] `pvr_warp.o` en `objs_dreamcast.mk`. Verificado: PC GL + DC gldc + DC pvr compilan/linkean.

### Fase B — Luces dinámicas en el mundo + flashblend

**Referencias**: `gl_light.c:118 R_AddDynamicLights` (per-vertex), `gl_light.c:36 R_RenderDlight`
(fans aditivos), GLdc `lighting.c`.

Parte 1 — **Dlights en superficies (per-vertex)**:
- [x] `PVR_LightVertex` (`pvr_surf.c`) extiende la muestra del lightmap estático acumulando
      dlights por-vértice: `PVR_AddDynamicLightsVertex` (port de `R_AddDynamicLights` con
      distancia euclidiana en el plano, `surf->dlightbits` + `r_newrefdef.dlights`, escala 8.8),
      gate `r_dynamic->value` + `surf->dlightframe == r_dlightframecount`.
- [x] `R_PushDlights` ya es compartido (r_light.c); el build PVR lo llama en `pvr_main.c`
      R_RenderFrame (marca superficies antes de dibujar el mundo).

Parte 2 — **Flashblend** (`gl_flashblend`, fans aditivos):
- [x] `PVR_RenderDlights()` (`pvr_light.c`): réplica de `R_RenderDlights` como discos de 16
      triángulos (centro claro → borde negro) en la lista **TR** con blend aditivo
      (`PVR_BLEND_ONE`/`PVR_BLEND_ONE`), sin textura (`pvr_poly_cxt_col`), cull por dlight
      (`R_CullBox(frustum)`), near-plane clip vía `PVR_ClipAndSubmitTriangle`.

### Fase C — Blob shadows

**Referencias**: `refresh/r_shadows.c` (`R_DrawBlobShadows`, callback `shadow_draw_quad_fn`),
`gl_main.c:1004 R_DrawBlobShadowQuad`.

- [x] `PVR_DrawBlobShadowQuad` (`pvr_shadow.c`): disco oscuro translúcido (12 segmentos)
      orientado a la normal del suelo (`AngleVectors2` + PITCH 90, igual que GL), sin textura,
      en la lista **TR** con SRC_ALPHA blend, depth read-only (evita z-fighting entre sombras
      solapadas), near-plane clip vía `PVR_ClipAndSubmitTriangle`.
- [x] Insertada en `pvr_main.c` tras `PVR_RenderDlights` (mismo orden que `gl_main.c:1258`).

### Fase D — Flares y lens flares (`pvr_flare.c`)

**Referencias**: `gl_flare.c` completo (occusión PVS+LOS via `SV_Trace`, fade, ghost table),
`refresh/r_flare.h` (estructuras compartidas `mk_flare_entry_t`).

- [x] **Occusión + texturas + fade movidas a `refresh/r_flare.c`** (compartido):
      `R_FlareOcclusionTarget` (PVS + `SV_Trace` + `r_flare_dist`), `R_LoadFlareTextures`,
      `r_flarefade[MAX_FLARES]` + `FLARE_FADE_RATE`. `gl_flare.c` las consume compartidas;
      `pvr_flare.c` igual. Cvars `r_flare*`/`r_lens*` declarados en `r_shared.h`.
- [x] **Nuevo `pvr_flare.c`**: `PVR_RenderFlares` (billboard glow con `sprites/flare` en TR,
      blend `SRC_ALPHA`/`ONE` aditivo) y `PVR_RenderLensFlares` (`PVR_DrawLensGhost` con la
      tabla de ghosts portada). Posición screen-space vía `shz_xmtrx_transform_vec4` (matriz de
      mundo), tamaño `size * fl->size * 0.005`.
- [x] Frame: `PVR_RenderFlares()` antes del viewmodel, `PVR_RenderLensFlares()` después
      (mismo orden que `gl_main.c:1281-1288`).

### Fase E — Entidades restantes: brush entities, beams, alias translúcidos

**Referencias**: `gl_mesh.c`, `gl_model.c`, `gl_main.c` (R_DrawSpriteModel/beams), QuakeSpasm-DC
`pvr_rsurf.c`/`pvr_alias.c`.

- [x] **Brush entities** (`mod_brush` en `pvr_alias.c`): `PVR_DrawBrushModel` (`pvr_surf.c`)
      replica `R_DrawInlineBModel` — submodelo de superficies con backface culling por `modelorg`,
      MVP de entidad (`PVR_SetupEntityMatrices`), `R_TextureAnimation` para texturas animadas
      (puertas), TR para superficies `TRANS33/66`, warp para `DRAWTURB`.
- [x] **Alias translúcidos**: `PVR_DrawAliasModel` acepta flag translúcido → lista **TR** con
      SRC_ALPHA y alpha por-vértice (`entity->alpha`). Dispatch en `PVR_DrawEntitiesOnList`.
- [x] **Beams** (`RF_BEAM`): `PVR_DrawBeam` porta el path `r_laser_2d` del GL (quad entre origin
      y oldorigin, orientado perpendicular a la cámara, TR list aditivo, color `pal_base`).

### Fase F — Doble pasada de transparencia (bajo/sobre agua)

**Referencias**: `gl_main.c:1266-1272` (partículas/sprites dos veces: una bajo agua sin depth
write, otra sobre agua).

- [x] Reordenado `pvr_main.c` para replicar: partículas (pasada 1) → `PVR_DrawAlphaSurfaces()`
      (agua, escribe depth) → partículas (pasada 2 sobre agua, depth-tested).
- [x] El flag de agua viene de `r_newrefdef.rdflags` (`RDF_UNDERWATER`, shared).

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

---

## 8. Actualización de toolchain (GLdc / sh4zam / KOS a master)

Inventario de dependencias y veredicto (referencias en `reference/`, remote refs traídos
con `git fetch`; working trees de referencias intactos):

- **GLdc** (1.1.1 → master `aff72dc`, +20): el crash `RGBA8888→0xEF45` se resuelve en la lib
  (mapeo `GL_RGBA`→`GL_ARGB4444_TWID` con conversor existente). API pública sin cambios.
  Se eliminó el wrapper `Safe_glTexImage2D` (`gl/header/local.h`): forzaba twiddle OFF
  global en texturas no-cuadradas; el GLdc nuevo twiddlea rectángulos POT correctamente
  (máscaras Morton por eje) y maneja NPOT vía stride. **Validar visualmente** texturas
  no-cuadradas (HUD/pics); si hay corrupción, reintroducir workaround dirigido (sin
  flapping global). Comportamientos a validar: sin cutoff de rango en luces, scissor
  exacto, mipmaps regenerados.
- **sh4zam** (→ v0.9.x, +8): las ~35 `shz_*` usadas existen con firmas intactas (lo nuevo
  es aditivo; el único cambio de firma es en función no usada). Sin cambios de código.
- **KOS** (+63): `pvr_init_params_t` sin cambios de layout; `pvr_dr_target(NULL)` sigue
  compilando (macro varargs); FPSCR/threads estables. Endurecido `pvr_backend.c` a
  inicializadores designados (a prueba de futuros campos nuevos). Nota para audio:
  `fcfa7d86` hace que threads nuevos hereden FPSCR del creador — seguro con nuestro
  orden de boot, pero relevante si se crean threads tras código double.