# Análisis de Rendimiento: Software Renderer (Hot Paths para Dreamcast SH-4)

## Metodología

Análisis estático del software renderer de Quake 2 (`yquake2/src/client/refresh/soft/`)
identificando funciones críticas por frecuencia de llamada, costo por llamada,
y cuello de botella arquitectural en SH-4.

Convenciones:
- **Tier 1**: Per-Pixel — loops más internos, millones de llamadas/frame
- **Tier 2**: Per-Scanline — miles de llamadas/frame
- **Tier 3**: Per-Vertex / Per-Surface — cientos-miles de llamadas/frame
- **Tier 4**: Cache / Memoria — bottleneck de ancho de banda

Ver también: [`analisis-rendimiento-motor.md`](analisis-rendimiento-motor.md) para
funciones compartidas (math, collision, aceleración SH4).

---

## Tier 1: Per-Pixel (millones de llamadas/frame)

Estos son los loops más internos del renderer. Cada píxel en pantalla pasa por
al menos uno de ellos.

### 1.1 `R_ApplyLight()` — `sw_image.c:454`

| Campo | Detalle |
|-------|---------|
| **Firma** | `void R_ApplyLight(int src, int light, int *dest)` |
| **Costo** | 3 colormap lookups + 3 tablas 8→24bit + weighted avg + lookup 24→8bit |
| **Frecuencia** | Por píxel de alias models + por texel de surface cache |
| **Nota** | Ya tiene un TODO en el código: **"-22% fps lost"** |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_image.c` |

**Por qué es cara**: Descompone un color indexado en RGB, aplica light por
componente (3 lookups a `vid_colormap`), y recombina. En SH-4 cada lookup
es una carga desde memoria con latencia.

**Optimización**: Las tablas LUT ya existen en `sw_lut.c` pero no se usan
aquí. Se puede reemplazar con una lookup table 8→8bit indexada por
`src + light * 256`. Elimina todo el cálculo por píxel.

---

### 1.2 `D_DrawSpan()` — `sw_scan.c:507`

| Campo | Detalle |
|-------|---------|
| **Firma** | `void D_DrawSpan(void)` |
| **Costo** | Texture fetch + framebuffer write por píxel |
| **Frecuencia** | **Cada píxel visible del mundo** (escenario BSP) |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_scan.c` |

**Por qué es cara**: Loop cerrado de textura mapeada perspective-correct.
Por píxel: `s = *pbase + (s>>SHIFT16XYZ)`, `*pdest++ = *tbase`.
Entero puro, pero el texture fetch es aleatorio (no secuencial) y el
framebuffer write es a VRAM lenta.

---

### 1.3 `R_PolysetDrawSpans8_Opaque()` / `_33` / `_66` — `sw_polyset.c:431-688`

| Campo | Detalle |
|-------|---------|
| **Firma** | `static void R_PolysetDrawSpans8_Opaque(espan_t *pspan)` |
| **Costo** | Z-test + light apply + Z-buffer write por píxel |
| **Frecuencia** | Cada píxel visible de modelos alias (enemigos, items, etc.) |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_polyset.c` |

**Por qué es cara**: Por píxel: test de Z-buffer (carga+compara), aplica light
via `R_ApplyLight()` (ver 1.1), escribe framebuffer, escribe Z-buffer.
Además hace `memcpy` de datos de light por span.

---

### 1.4 `D_DrawZSpans()` — `sw_scan.c:745`

| Campo | Detalle |
|-------|---------|
| **Firma** | `void D_DrawZSpans(void)` |
| **Costo** | Z-buffer write por píxel |
| **Frecuencia** | **Cada píxel visible del mundo** (se usa con `r_drawflat`) |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_scan.c` |

**Por qué es cara**: Loop de escritura secuencial a Z-buffer.
`izi = (int)(zi * 0x8000 * SHIFT16XYZ_MULT)`, loop: `*pdest++ = izi >> SHIFT16XYZ`.
Puramente escalar, pero escribe a memoria para cada píxel.

---

### 1.5 `R_DrawSpanletOpaque()` / `_33` / `_66` — `sw_poly.c:58-338`

| Campo | Detalle |
|-------|---------|
| **Firma** | `static void R_DrawSpanletOpaque(spanlet_t *s)` |
| **Costo** | Texture fetch + Z test + color write por píxel |
| **Frecuencia** | Cada píxel de superficies alfa/blend (water, vidrio, sprites) |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_poly.c` |

**Por qué es cara**: Similar a `D_DrawSpan` pero con alpha blending.
Las variantes `_33`/`_66` usan `vid_alphamap` (tabla de 64KB, cache-unfriendly)
además del path normal.

---

### 1.6 `R_DrawSurfaceBlock_Light()` — `sw_surf.c:58`

| Campo | Detalle |
|-------|---------|
| **Firma** | `static void R_DrawSurfaceBlock_Light(void)` |
| **Costo** | Light application por texel de surface cache |
| **Frecuencia** | **Por cada texel de cada superficie visible** |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_surf.c` |

**Por qué es cara**: `*dest = vid_colormap[*src + light_masked_right]`.
Un solo lookup de tabla, pero se ejecuta por cada texel de superficie.
La tabla `vid_colormap` es de 64KB, puede causar cache misses.

---

## Tier 2: Per-Scanline (miles de llamadas/frame)

### 2.1 `R_GenerateSpans()` / `R_GenerateSpansBackward()` — `sw_edge.c:528`

| Campo | Detalle |
|-------|---------|
| **Firma** | `static void R_GenerateSpans(void)` |
| **Costo** | Recorrido de Active Edge Table (linked list) por scanline |
| **Frecuencia** | 1 vez por scanline = 240-480 llamadas/frame |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Camina la AET como linked list y genera spans para cada
superficie activa. El acceso a linked list es cache-hostil en SH-4
(cache de 16KB, cualquier puntero fuera de cache → stall de ~50 ciclos).

---

### 2.2 `R_LeadingEdge()` — `sw_edge.c:456`

| Campo | Detalle |
|-------|---------|
| **Firma** | `static void R_LeadingEdge(edge_t *pedge, int height)` |
| **Costo** | Surface sorting + comparación 1/z con FPU + span insertion |
| **Frecuencia** | Por edge activo por scanline |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Por edge entrante computa 1/z y ordena superficies.
Cálculo: `d_ziorigin + fv*d_zistepv + fu*d_zistepu` — 3 FMULs + 2 FADDs.
El sorting es O(n²) con n = superficies activas (~5-20).

---

### 2.3 `R_TrailingEdge()` — `sw_edge.c:330`

| Campo | Detalle |
|-------|---------|
| **Costo** | Span finalization + surface stack pop |
| **Frecuencia** | Por edge saliente por scanline |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Pop de pila de superficies + span finalization.
Menos pesada que LeadingEdge pero misma frecuencia.

---

### 2.4 `R_StepActiveU()` — `sw_edge.c:161`

| Campo | Detalle |
|-------|---------|
| **Costo** | `pedge->u += pedge->u_step` + re-sort de AET |
| **Frecuencia** | Por edge activo por scanline |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Operación simple pero linked-list traversal por edge.
El re-sort por `u` inserta edges desordenados de vuelta.

---

### 2.5 `R_InsertNewEdges()` — `sw_edge.c:118`

| Campo | Detalle |
|-------|---------|
| **Costo** | Sorted linked-list insertion |
| **Frecuencia** | Por edge entrante por scanline |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Inserción en lista enlazada ordenada por u.
El acceso a memoria es aleatorio siguiendo punteros.

---

### 2.6 `R_PolysetScanLeftEdge_C()` — `sw_polyset.c:196`

| Campo | Detalle |
|-------|---------|
| **Costo** | Bresenham edge stepping + span package push |
| **Frecuencia** | Por scanline de cada triángulo de alias model |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_polyset.c` |

**Por qué es cara**: Por scanline: actualiza error term de Bresenham,
stepping de texture pointer y light, push de span package.
Muchos integer ops, pero todo en registros. El bottleneck es el
push a memoria (struct de 4+ campos por span).

---

### 2.7 `D_CalcGradients()` — `sw_edge.c:781`

| Campo | Detalle |
|-------|---------|
| **Costo** | 2× TransformVector + DotProduct ×2 + divides |
| **Frecuencia** | Por superficie sólida visible |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Prepara los gradientes de perspectiva para texture mapping.
Usa `TransformVector` (ya acelerado vía bridge) pero sigue siendo FPU-heavy.

---

### 2.8 `D_SolidSurf()` — `sw_edge.c:938`

| Campo | Detalle |
|-------|---------|
| **Costo** | Cache surface + CalcGradients + DrawSpans + DrawZSpans |
| **Frecuencia** | Por superficie sólida visible |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_edge.c` |

**Por qué es cara**: Es el orchestrator que une cache, gradients, draw spans.
No es cara individualmente pero su costo es el agregado de todo lo que
dispara (Tier 1 + 2).

---

## Tier 3: Per-Vertex / Per-Surface (cientos-miles de llamadas/frame)

### 3.1 `R_AliasTransformFinalVerts()` — `sw_alias.c:415`

| Campo | Detalle |
|-------|---------|
| **Costo** | Vertex lerp (9 FMULs + 6 FADDs) + 3 DotProduct + proyección con división |
| **Frecuencia** | `num_xyz` (~100-400) × número de modelos alias visibles |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_alias.c` |

**Por qué es cara**: Es el loop de transformación de vértices de modelos MD2.
Por vértice: interpola entre dos frames (lerp), transforma por view matrix
(3 DotProduct), calcula light dot product, proyecta con 1/z.

---

### 3.2 `R_EmitEdge()` — `sw_rast.c:210`

| Campo | Detalle |
|-------|---------|
| **Costo** | VectorSubtract + TransformVector + 1.0/z + proyección |
| **Frecuencia** | Por edge único visible |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_rast.c` |

**Por qué es cara**: Prepara cada edge para el scanline renderer.
`TransformVector` son 3 DotProducts (acelerado vía XMTRX, pero sigue siendo
3 FTRV con latencia).

---

### 3.3 `R_ClipEdge()` — `sw_rast.c:392`

| Campo | Detalle |
|-------|---------|
| **Costo** | DotProduct por plano de clip + división para interpolación |
| **Frecuencia** | Por edge que cruza planos de clip |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_rast.c` |

**Por qué es cara**: Recursive clipping con interpolación de vértices.
La división `d0/(d0-d1)` es el cuello de botella principal.

---

### 3.4 `R_RenderFace()` / `R_RenderBmodelFace()` — `sw_rast.c:524-750`

| Campo | Detalle |
|-------|---------|
| **Costo** | TransformVector + clip edges + emit edges |
| **Frecuencia** | Por superficie visible del mundo |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_rast.c` |

**Por qué es cara**: Orchestrator de rendering de superficies BSP.
Llama a `R_ClipEdge` y `R_EmitEdge` por cada edge de la superficie.

---

### 3.5 `R_RecursiveWorldNode()` — `sw_bsp.c:436`

| Campo | Detalle |
|-------|---------|
| **Costo** | Frustum culling + plane side tests + surface marking |
| **Frecuencia** | Por nodo BSP visible (1000s/frame) |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_bsp.c` |

**Por qué es cara**: Recorre el BSP tree entero para determinar superficies
visibles. `R_CullBox` + `BoxOnPlaneSide` por nodo.

---

### 3.6 `R_RecursiveClipBPoly()` — `sw_bsp.c:148`

| Campo | Detalle |
|-------|---------|
| **Costo** | DotProduct por edge por plano BSP + interpolación |
| **Frecuencia** | Por bmodel que cruza hojas |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_bsp.c` |

**Por qué es cara**: Clipping recursivo de bmodel polygons contra
planos BSP. Similar a `R_ClipEdge` pero para polígonos completos.

---

### 3.7 `R_Alias_clip_z()` / `R_Alias_clip_scale()` — `sw_aclip.c:34-56`

| Campo | Detalle |
|-------|---------|
| **Costo** | 1 división + interpolación de xyz/st/light |
| **Frecuencia** | Por vértice de alias model que cruza near plane |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_aclip.c` |

**Por qué es cara**: Clipping de triángulos de alias models contra Z near.

---

### 3.8 `R_DrawParticle()` — `sw_part.c:43`

| Campo | Detalle |
|-------|---------|
| **Costo** | VectorSubtract + 3× DotProduct + 1/z + proyección |
| **Frecuencia** | Por partícula visible |
| **Archivo** | `yquake2/src/client/refresh/soft/sw_part.c` |

**Por qué es cara**: El código original dice **"amazingly slow"**.
Transforma cada partícula individualmente con DotProduct y división.
Con cientos de partículas visibles, es significativo.

---

## Tier 4: Cache / Memoria (ancho de banda, misses)

### 4.1 Surface Cache — `sw_surf.c`

| Función | Costo |
|---------|-------|
| **`D_CacheSurface()`** (line 416) | Cache lookup + R_TextureAnimation + R_BuildLightMap + R_DrawSurface |
| **`R_DrawSurface()`** (line 178) | Descomposición en bloques + `R_DrawSurfaceBlock8_anymip` |
| **`R_DrawSurfaceBlock8_anymip()`** (line 125) | Loop de bloques + `R_DrawSurfaceBlock_Light` |

**Por qué es cara**: Cada cache miss requiere rebuild completo de la textura
con lightmaps aplicados. El surface cache en Quake 2 es un buffer circular
sin reemplazo LRU sofisticado.

---

### 4.2 Lightmap Build — `sw_light.c`

| Función | Costo |
|---------|-------|
| **`R_BuildLightMap()`** (line 371) | memset + 3 capas lightmap + R_AddDynamicLights |
| **`R_AddDynamicLights()`** (line 247) | Loop anidado tmax×smax por light dinámica |
| **`R_PushDlights()`** (line 57) | R_MarkLights recorre BSP marcando superficies |
| **`RecursiveLightPoint()`** (line 79) | BSP recursion + DotProduct por nodo |

**Por qué es cara**: `R_BuildLightMap` limpia un array de `smax*tmax*3`
ints con memset, luego acumula lightmaps, luego agrega dynamic lights.
Se ejecuta en cada cache miss de surface cache.

---

### 4.3 memset / memcpy en Path de Rendering

| Ubicación | Operación | Tamaño típico |
|-----------|-----------|---------------|
| `sw_surf.c:392` | `memset(blocklights)` en `R_BuildLightMap` | `smax*tmax*12` bytes |
| `sw_edge.c:99-103` | `memset(newedges[], removeedges[])` | Altura de pantalla × sizeof(edge_t) |
| `sw_edge.c:770` | `memset` para flat fill en `D_FlatFillSurface` | Ancho de span |
| `sw_polyset.c:465-722` | `memcpy` de datos de light por span | 3 ints por span |
| `sw_poly.c:560` | `memcpy` de `vec5_t` en clipping | 20 bytes por vértice |

**Optimización**: SH-4 Store Queues (`Bridge_CPU_Memcpy32`) están disponibles
pero deben verificarse para estos paths.

---

### 4.4 Edge Table / Span Data Structures

| Problema | Detalle |
|----------|---------|
| **Linked lists** | AET, surface stack, alpha surfaces list |
| **Cache line** | SH-4 L1: 16KB code + 16KB data. L2: 128KB (DC) o 256KB (vanilla) |
| **Impacto** | Cada pointer dereference que no está en cache = ~50 ciclos de stall |

El edge table se accede aleatoriamente (sorted insertion, linked list walk).
Esto es inherente al algoritmo de Quake 2 y difícil de cambiar sin reescribir
el renderer completo.

---

## Ranking de Prioridades (Soft Renderer)

### Prioridad Inmediata (máximo impacto por esfuerzo)

| # | Función | Archivo | Ganancia estimada | Esfuerzo |
|---|---------|---------|-------------------|----------|
| 1 | **`R_ApplyLight()`** | `sw_image.c:454` | +22% FPS | Bajo (LUT) |
| 2 | **`D_DrawSpan()`** | `sw_scan.c:507` | ~3-8% FPS | Medio (Store Queues, prefetch) |
| 3 | **`R_GenerateSpans()`** | `sw_edge.c:528` | ~2-5% FPS | Medio (cache prefetch) |
| 4 | **`D_DrawZSpans()`** | `sw_scan.c:745` | ~2-4% FPS | Medio (SQ batch write) |

### Prioridad Alta

| # | Función | Archivo | Ganancia estimada | Esfuerzo |
|---|---------|---------|-------------------|----------|
| 5 | **`R_PolysetDrawSpans8_*`** | `sw_polyset.c:431-722` | ~3-5% FPS | Medio (light LUT) |
| 6 | **`R_AliasTransformFinalVerts()`** | `sw_alias.c:415` | ~2-5% FPS | Alto (batch XMTRX) |
| 7 | **`R_EmitEdge()`** / **`R_ClipEdge()`** | `sw_rast.c:210-392` | ~2-4% FPS | Medio |
| 8 | **`R_DrawParticle()`** | `sw_part.c:43` | ~1-3% FPS | Bajo (simplificar) |

### Prioridad Media

| # | Función | Archivo | Ganancia estimada | Esfuerzo |
|---|---------|---------|-------------------|----------|
| 9 | **`R_RotateBmodel()`** | `sw_bsp.c:75` | ~1-2% FPS | Medio (ya hay bridge) |
| 10 | **`D_CacheSurface()`** | `sw_surf.c:416` | ~1-2% FPS | Alto |
| 11 | **`R_BuildLightMap()`** | `sw_light.c:371` | ~1-2% FPS | Alto |
| 12 | **`R_StepActiveU()`** | `sw_edge.c:161` | ~1% FPS | Bajo |
| 13 | **memset / memcpy paths** | Múltiples | ~1-2% FPS | Bajo (SQ ya existe) |

---

## Checklist de Verificación

- [ ] `Bridge_CPU_TransformVector` se llama en vez de DotProduct manual en soft/
- [ ] `Bridge_CPU_Memcpy32` se usa para memset/memcpy > 32 bytes en soft/
- [ ] `R_ApplyLight()` usa LUT 8→8bit
- [ ] `R_DrawParticle()` usa vector ops aceleradas
- [ ] `D_DrawZSpans()` usa Store Queues para batch write

---

## Documentos Relacionados

- [`analisis-rendimiento-motor.md`](analisis-rendimiento-motor.md) — Core engine compartido (math, collision, SH4 acceleration)
- [`analisis-rendimiento-gl.md`](analisis-rendimiento-gl.md) — GL1 code compartido PC+DC
- [`analisis-rendimiento-gl-dc.md`](analisis-rendimiento-gl-dc.md) — GLdc / PVR Dreamcast
- [`analisis-rendimiento-pc.md`](analisis-rendimiento-pc.md) — Optimización PC
- [`plan-euler-optimization.md`](plan-euler-optimization.md) — Optimización de rotaciones Euler vía XMTRX

---

*Documento generado el 2026-07-18*
*Basado en análisis estático del código fuente de Yamagi Quake II + Makroncast*
