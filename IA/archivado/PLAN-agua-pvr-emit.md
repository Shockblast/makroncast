# PLAN: agua PVR (`R_BrushEmit`) — diagnóstico y optimización

Fecha: 2026-12-23.
Estado: **diagnóstico cerrado en papel; SIN cambios de código**. Pendiente de
confirmar con instrumentación/medidas y de retomar (ver §8: detalle abierto).
Origen: análisis de `R_BrushEmit 14.5 ms x14` en `power2`, posición
`-352 994 30`, angles `8 5 0` (renderer PVR nativo).

Investigación relacionada:
`IA/investigacion-optimizaciones-render-transferencia-2026-12-21.md` §3.3
(hoist de pantalla en agua, fan→strip de agua, lista compacta) y §8.4
(limpieza de anillos BSP).

---

## 0. Resumen ejecutivo

- El `14.5 ms x14` de `R_BrushEmit` en `power2` **no es el coste de puertas,
  trenes o botones**: es el **agua subdividida (`SURF_DRAWTURB`) de los
  `func_water`**, que entra en la rama de agua de `PVR_DrawBrushModel`
  (`pvr_surf.c:2221-2249`) dentro del timer `R_BrushEmit`.
- `x14` son las llamadas al timer ese frame, no muestras de 14.5 ms: el
  overlay muestra la suma del frame y el contador de llamadas. `PVR_DrawBrushModel`
  se llama **dos veces por entidad brush** (pase opaco y pase translúcido,
  `pvr_alias.c:2201-2205`), así que ≈ 7 entidades brush visibles × 2.
- En `power2` los `func_water` `*73`, `*74`, `*76`, `*79`, `*86` tienen 12
  caras warp cada uno. Con `r_subdivide_size 64`, el subdividido en carga
  (`R_SubdivideSurface`, `r_warp.c:122-233`) genera del orden de **3.732
  polys / 22.392 vértices únicos / 14.928 triángulos** entre los cinco (ver §2).
- `PVR_EmitWaterPoly` (`pvr_warp.c:40-62`) transforma una vez cada vértice
  único, pero luego llama a `PVR_ClipAndSubmitTriangle` **una vez por triángulo
  del fan**: repite división `1/w`, copias de `clipvert_t`, `VisMaskTri`,
  `PVR_FlushState` y llamada de 12 argumentos; emite `3*(n-2)` vértices en vez
  de ~`n` y no usa el fast path all-visible que sí tiene `PVR_EmitPoly`.
- Plan recomendado:
  1. **P1** — fast path all-visible en `PVR_EmitWaterPoly`: `vismask` una vez
     por poly + coordenadas de pantalla precalculadas una vez por vértice
     único, emisión directa; clipper lento solo si cruza el near-plane.
  2. **P2** — fan→strip exacto para los subpolys de agua, reutilizando el
     algoritmo y validador de `fanstrip.c` / `cook/fanstrip.py` (triángulos
     idénticos con degenerados, sin cambiar el formato MCBSP).
  3. **P3** — rechazo barato por subpoly (detrás del near una vez por poly;
     fuera de pantalla con margen) y eliminar arrays gather de `uu/vv/col`.
  4. **Opcional/después** — bake de agua/strips en MCBSP o tocar
     `r_subdivide_size`; no es el primer paso y tiene coste de formato/paridad.

Reutilización con BSP/MCBSP: **no** sirven la fusión de caras (excluye warp)
ni la limpieza de anillos (ya aplicada antes de subdividir); **sí** sirven la
maquinaria fan→strip y su validación, el camino de carga compartido
`R_SubdivideSurface` (BSP y MCBSP), y la factorización de un emisor común con
`PVR_EmitPoly`/`PVR_ClipAndSubmitTriangle`.

---

## 1. Medición y lectura de métricas

- Las métricas acumulan microsegundos por `Metrics_Begin/End` y publican
  `frame_total/1000` en ms (`src/backends/metrics/metrics.c:550-590, 443`);
  el overlay muestra `frame_value` + `x<frame_count>`
  (`src/client/cl_metrics.c:46-66`).
- `R_BrushSetup` y `R_BrushEmit` son timers separados alrededor del bucle
  (`pvr_surf.c:2107, 2184, 2185, 2307`). Cull, `R_MarkLights` y matrices están
  en `R_BrushSetup`; **el bucle de superficies, incluida el agua, está en
  `R_BrushEmit`**.
- `PVR_DrawEntitiesOnList` llama a `PVR_DrawEntitiesPass(false)` (OP) y
  `(true)` (TR) (`pvr_alias.c:2188-2205`). `case mod_brush` llama a
  `PVR_DrawBrushModel` en ambos pases sin filtrar por tipo de entidad
  (`pvr_alias.c:2143-2145`). En el pase TR, las caras sin
  `SURF_TRANS33/66` se descartan en el chequeo de split (`pvr_surf.c:2217-2219`).
- En la vista del reporte, `x14` ⇒ ~7 entidades brush pasaron cull y se
  llamaron en ambos pases. Solo la pasada OP tiene trabajo real de agua.

---

## 2. Evidencia de `power2` (censo BSP)

Los `trigger_*` no se envían al cliente: `InitTrigger` marca `SVF_NOCLIENT`
(`src/game/g_trigger.c:49`). Los brush entities no-trigger visibles/candidatos
en la vista incluyen puertas/tren (`*12`, `*14`, `*19`, `*48`, `*49`, `*94`;
6-18 caras, decenas de vértices) y los `func_water` `*73`, `*74`, `*76`,
`*79`, `*86`.

Censo hecho parseando `gamedata/assets/maps/power2.bsp` y replicando
`R_SubdividePolygon` (`r_warp.c:122-233`) con `r_subdivide_size = 64`
(subpoly = anillo original + centro + duplicado de cierre, fan alrededor del
centro):

| bmodel | polys subdivididos | vértices únicos | triángulos fan |
|---|---:|---:|---:|
| `*86` | 1.408 | 8.448 | 5.632 |
| `*79` | 1.256 | 7.536 | 5.024 |
| `*74` | 540 | 3.240 | 2.160 |
| `*73` | 264 | 1.584 | 1.056 |
| `*76` | 264 | 1.584 | 1.056 |
| **total (5)** | **3.732** | **22.392** | **14.928** |

Nota: el script de censo fue ad-hoc; si se quiere conservar, formalizarlo en
`stuff/scripts/` (p. ej. extensión de `lightmap-census`) y validar la
visibilidad real (PVS + frustum + pases OP/TR) al reproducir. Aun con un
subconjunto visible, el orden de magnitud justifica 14.5 ms: ~15k triángulos
implican ~45k vértices clipeados/emitidos + 22k FTRV + warp de UV.

Los atlases de lightmap de `power2` caben con holgura (censo rápido: 8.924
caras iluminadas, ~26 atlas de 64 posibles, ~832 KB de VRAM), así que el caso
principal no es un fallback a `PVR_SubmitLitPoly` por `s_lightmap_pass == 0`.
Aun así, en Fase 0 conviene confirmar `pvr_lightmaps` y que no haya OOM de
atlas en la sesión medida.

---

## 3. Camino caliente actual (código)

1. `PVR_DrawBrushModel` (`pvr_surf.c:2095`): recorre superficies; los
   `SURF_DRAWTURB` van a la rama de agua (`pvr_surf.c:2221-2249`) y llaman a
   `PVR_DrawWaterSurface` / `PVR_DrawWaterSurfaceAlpha`.
2. `PVR_SubmitWaterSurface` (`pvr_warp.c:71-160`):
   - recorre cada `glpoly_t` del chain de la superficie;
   - por cada poly rellena `uu[64]`, `vv[64]`, `col[64]` (~768 B de stack);
   - calcula el warp con dos `r_turbsin` por vértice y divide por `w/h` de la
     textura (`iw/ih` ya hoisteados por poly).
3. `PVR_EmitWaterPoly` (`pvr_warp.c:40-62`):
   - transforma cada vértice único a clip una vez (bien);
   - luego, para `i = 1 .. n-2`, llama a `PVR_ClipAndSubmitTriangle` con el
     triángulo `(clip[0], clip[i], clip[i+1])`;
   - el centro se repite `n-2` veces y el anillo ~2 veces: `3*(n-2)` vértices
     emitidos por poly;
   - cada llamada pasa 12 argumentos, copia 3 `clipvert_t`, hace
     `VisMaskTri`, `PVR_FlushState`, 3 × `PVR_EMITV_INVW` (FSRRA+Newton) y
     3 × `SubmitVertDR` (`pvr_clip.c:86-193`);
   - no hay chequeo all-visible por poly ni fast path de strip; el clipper
     hace fast path de triángulo all-visible, pero ya pagó división/copia/vis
     por triángulo.

Comparación: `PVR_EmitPoly` (`pvr_surf.c:479-641`) sí transforma una vez,
calcula `vismask` 64-bit y, si todo es visible y el anillo es convexo, emite
un **strip zig-zag** de `n` vértices con `dr` local cacheado
(`pvr_surf.c:549-580`). Ojo: ese strip asume anillo de frontera convexo; el
agua es un fan con centro, y `pvr_surf.c:378-384` documenta que no debe
entrar por `PVR_EmitPoly`.

---

## 4. Reutilización con optimizaciones de BSP / MCBSP

### 4.1 Lo que NO se reutiliza directamente

- **Fusión de caras (`cook/fuse.py`)**: excluye explícitamente warp/sky
  (`cook/fuse.py:14,790`; las caras warp llevan `lightofs` señuelo y su
  geometría se reconstruye al subdividir). Además, en `power2` los 12 faces
  de cada `func_water` son caras de caja, no islas coplanares que fusionar;
  fusionar no reduciría el área ni, por tanto, el subdividido.
- **Limpieza de anillos (`_clean_ring_indices` en `cook/mcbsp.py:202-258`,
  espejo de `lab_clean_ring`)**: ya se aplica en el bake de MCBSP a las caras
  warp antes de subdividir (`cook/mcbsp.py:707`). Los subpolys generados por
  `R_SubdividePolygon` ya son quads/“pentágonos” limpios: centro + anillo +
  duplicado de cierre; el duplicado es intencional para el fan de GL.
- **Strip zig-zag de `PVR_EmitPoly`**: no es válido para un fan con centro
  (perdería el centro o cambiaría la triangulación/UV del warp).

### 4.2 Lo que SÍ se reutiliza

- **Maquinaria fan→strip de alias**: `models/fanstrip.c` (`FS_EmitFan`,
  `FS_Validate`) y su espejo `cook/fanstrip.py` (`_emit_fan`, `_is_degen`,
  `_tri_eq_rot`) convierten un fan en strip con vértices degenerados
  preservando exactamente los triángulos, con chunking y `lap`. El agua
  subdividida es exactamente un fan por poly.
- **Validador de equivalencia**: el patrón de `FS_Validate` / tests de
  `mcmd2lab/fanstrip_diff.py` se puede portar para comprobar que expandir el
  strip de cada poly de agua reproduce el mismo conjunto de triángulos que el
  fan original (`f` de `R_SubdividePolygon`).
- **Camino de carga compartido BSP/MCBSP**: ambos loaders llaman a
  `R_SubdivideSurface` (`r_bsp.c:305`, `r_mcbsp.c:528`). Cualquier cambio de
  layout/flags de agua hecho en carga aplica a `.bsp` crudos y a `.mcbsp` sin
  tocar el formato.
- **Estructura `glpoly_t`**: layout compartido con GL; `flags` tiene bits
  altos libres (los flags de superficie usan hasta `0x80`; PVR usa
  `POLY_CVX_VALID/CONVEX` en `0x100/0x200`, `pvr_local.h:266-273`). El layout
  de agua además se deduce de `numverts` (centro, `numverts-2` del anillo,
  duplicado de cierre), así que puede no hacer falta ni flag extra.
- **Emisor común PVR/clip**: `PVR_EmitPoly`, `PVR_EmitWaterPoly` y
  `PVR_ClipAndSubmitTriangle` duplican la lógica de `invw`, `VisMask`, `dr`
  local y commit. Extraer helpers compartidos beneficia agua, mundo/brush,
  glow, dlights y beam (viceversa: la mejora de agua alimenta una primitiva
  común).
- **Cooker MCBSP / validación**: si algún día se bakea agua o strips en
  MCBSP, `cook/mcbsp.py` ya replica la carga del motor y `cook/fanstrip.py`
  aporta la validación; el precedente de diseño es MCMD2 (strips bakeados) +
  fallback de carga `r_fanstrip` para assets sin cocer
  (`models/models.c:180,703`).

---

## 5. Plan de implementación (al retomarlo)

### Fase 0 — Confirmar el diagnóstico (antes de optimizar)

1. A/B barato sin código: en `power2` mismo punto/angles, cambiar
   `r_subdivide_size` 64 → 128 y medir `R_BrushEmit`. Si cae ~4×, confirma
   agua. Volver a 64 para el baseline real. Tener en cuenta que afecta a
   ambos renderers y a la estética del warp.
2. Si hace falta más certeza: añadir temporalmente un contador/timer de agua
   (p. ej. `R_WaterVerts/Tris` o split `R_BrushWater` dentro de
   `PVR_DrawBrushModel` solo en debug) o contar en log `r_speeds` qué bmodels
   entran por la rama `SURF_DRAWTURB`. Retirar o dejar solo en debug.
3. Confirmar que `pvr_lightmaps` está a 1 y no hubo fallback de atlas en la
   sesión, y que los brush entities visibles son los esperados (OP/TR).

### P1 — Fast path all-visible en `PVR_EmitWaterPoly` (prioridad alta, visual-neutro)

Objetivo: eliminar la repetición por triángulo en el caso normal (todos los
vértices delante del near-plane).

- Transformar `clip[i]` y construir `vismask` 64-bit una vez por poly
  (patrón de `PVR_EmitPoly`; `uint64_t`, `1ull << i`).
- Si `vismask == 0`, salir sin tocar estado/TA (hoy se descarta por triángulo).
- Si `vismask == allvis`:
  - precalcular `sx = clip.x * invw`, `sy = clip.y * invw`,
    `sz = invw + pvr_depth_bias` una vez por vértice único `0..n-1`
    (o directamente emitir guardando en arrays locales de 64);
  - emitir los triángulos del fan desde esas coordenadas cacheadas con
    `dr` local y `pvr_dr_commit`, sin volver a entrar en
    `PVR_ClipAndSubmitTriangle` ni repetir `PVR_FlushState`/`VisMaskTri`;
  - mantener `PVR_FlushState()` perezoso antes del primer vértice emitido
    (disciplina TA: nunca header huérfano);
  - conservar exactamente el orden de triángulos/winding del fan actual.
- Si no es `allvis` (straddle del near-plane): mantener el camino actual
  `(clip[0], clip[i], clip[i+1]) → PVR_ClipAndSubmitTriangle` bit a bit.
- Opcional en el mismo paso: integrar el warp de UV en la emisión o al menos
  evitar los arrays `uu/vv/col` (calcular por índice de vértice único;
  `col` es constante por superficie).
- Resultado esperado: n divisiones en vez de `3*(n-2)`; menos llamadas/copias;
  menos EOL/objetos TA si se combina con P2.

### P2 — Fan→strip exacto para subpolys de agua (prioridad alta, visual-neutro)

Objetivo: reducir vértices TA/objetos TA y aprovechar el emisor de strip.

- Opciones de dónde generar el orden:
  - **Recomendada:** derivar el patrón fan→strip en carga o en el emisor a
    partir de `numverts` (topología fija: centro 0, anillo 1..k, duplicado
    k+1). Cero cambios de formato, cero hunk extra, mismo camino para BSP y
    MCBSP.
  - Alternativa: flag en `glpoly_t.flags` (bit libre ≥ `0x400`) para marcar
    poly strip; GL debe seguir dibujando su fan (o adaptarse si se cambia el
    layout, con cuidado de no romper `R_SubdividePolygon`/GL).
  - Alternativa cara: bake en MCBSP (no hacer en P1; ver §5 P4).
- Reglas:
  - reutilizar la lógica de `FS_EmitFan` (secuencia greedy con degenerados
    y `lap`; chunking a 64 vértices si hiciera falta) o una tabla/patrón
    equivalente por `numverts` (los subpolys son pequeños, ~4-7 vértices);
  - validar con un expandidor de strip equivalente a `FS_Validate`: mismo
    conjunto de triángulos (mod rotación) y degenerados ignorados; probar
    todos los polys de agua de todos los `.mcbsp` de `gamedata/quake2/baseq2/maps`
    contra su fan original;
  - mantener EOL al final de cada strip y la disciplina de listas OP/TR;
  - medir `R_StripFast`/contadores de vértices TA y A/B visual con agua en
    movimiento, bordes y cruce de near-plane.
- Nota: si se emite strip con degenerados, el emitter P1 puede escribir los
  vértices precalculados repetidos sin recalcular invw; cachear por índice
  fuente (`n` únicos) y expandir a la secuencia strip.

### P3 — Rechazo por subpoly y limpieza del emisor (prioridad media)

- Con `clip[]` ya calculado, descartar el poly entero si todos los vértices
  están detrás del near-plane (ya cubierto por P1) y, con margen de guarda,
  si todos están fuera de pantalla en X/Y (`|x| > w`, `|y| > w` con margen)
  para no enviar subpolys fuera del viewport de aguas grandes que se salen
  de cámara. Validar que no aparecen bordes cortados ni popping en agua
  parcialmente visible.
- Evitar inicializar/copiar arrays de 64 entradas por poly si P1 ya calcula
  directo desde `verts[i]`; usar buffers mínimos o arrays de `n` lógico.
- No tocar la subdivisión/UV warp salvo que las medidas lo justifiquen.

### P4 — Opcional / posterior: teselación o bake en MCBSP (no prioritario)

Solo si tras P1-P3 sigue doliendo o se quiere controlar el coste por mapa:

- **Bake de agua en MCBSP**: añadir sección/formato con subpolys o metadatos
  de strip, con fallback de carga para `.bsp` crudo y validación byte-exacta
  de la subdivisión en `cook/mcbsp.py`. Problemas: `r_subdivide_size` es cvar
  archivable y cambia el resultado; habría que fijar tamaño en cook, guardar
  versión/parámetro y fallback si difiere; más formato y dos caminos que
  mantener. El coste de subdividir en carga es de una sola vez, no por frame.
- **Bajar teselación** (p. ej. `r_subdivide_size` 128 solo PVR o por defecto
  ajustado): ahorro grande (~4×) pero cambia la estética del warp; decidir
  con A/B visual, no como sustituto de P1.
- **Reusar fusión/limpieza**: si se fusionaran caras warp habría que manejar
  `lightofs` señuelo, UV warp por texinfo y validar en `cook/fuse.py`; ROI
  bajo frente a P1-P3.

### P5 — Menor: evitar escaneo doble de bmodels

`PVR_DrawBrushModel` recorre todas las superficies también en la pasada TR
aunque el bmodel no tenga ninguna `SURF_TRANS33/66`. Se podría marcar por
submodel si tiene caras TRANS (bit en `model_t` o campo libre) y salir antes
en la pasada TR. Coste actual: ~7 bucles de 6-18 caras; irrelevante frente al
agua, hacer solo si sobra margen.

---

## 6. Validación y medición

- **Benchmark:** `power2`, posición `-352 994 30`, angles `8 5 0`, mismo
  encuadre; medir `R_BrushEmit` (total y count), `R_DrawEntities`,
  `PVR_RegMs`/`RndMs`, `PVR_VtxBuf`, `R_World*`. Comparar también una vista
  sin agua para separar el coste de las puertas.
- **Contadores recomendados:** `R_StripFast`/`R_StripFan` existentes (añadir
  contador de agua si se instrumenta: polys, vértices únicos, triángulos,
  vértices emitidos, descartes near/offscreen).
- **Pruebas visuales:** agua en movimiento (scroll/warp), varias `func_water`
  en pantalla (power2 reactor/sewer), agua cruzando el near-plane (acercarse
  hasta que el fan se parta), bordes de pantalla, agua translúcida vs opaca,
  `r_subdivide_size` 64 y 128. Comparar con GL/PVR y con build previo.
- **Validación geométrica:** test automático (Python o C lab) que expande el
  strip de cada poly de agua de todos los mapas y compara triángulos contra el
  fan original; cero diferencias salvo degenerados.
- **Puertas de verificación:** `gcc -fsyntax-only` para TUs PC-compilables si
  aplica, `./mkdc lint` si se tocan macros vectoriales, revisión manual de
  TUs DC-only si no hay toolchain, y validación final usuario con
  `./mkdc dc` + `cdi --update-bin` en HW/Flycast. Release no debe llevar
  métricas nuevas costosas; si se añade instrumentación, gate `ENABLE_METRICS`.

---

## 7. Riesgos / notas de implementación

- **Disciplina TA:** todo strip termina en `PVR_CMD_VERTEX_EOL`; no salir del
  bucle con vértices ya commiteados sin EOL. Mantener flush perezoso
  (`PVR_FlushState` solo antes del primer vértice emitido) para no dejar
  header sin vértices si el poly se descarta.
- **Near-plane:** no inventar un fast path para straddle; delegar en
  `PVR_ClipAndSubmitTriangle` actual. Verificar que `vismask` usa `w >= z +
  PVR_NEAR_CLIP_EPSILON` y `uint64_t`/`1ull` (PVR_MAX_POLY_VERTS = 64).
- **Layout del fan:** `n = p->numverts` es `orig_ring + 2`; `verts[0]` es el
  centro, `verts[1..n-2]` el anillo, `verts[n-1]` duplicado de `verts[1]`.
  No confundir con anillo de frontera de `PVR_EmitPoly`.
- **Winding:** el strip con degenerados debe conservar el winding de cada
  triángulo del fan; validarlo con el expandidor (no solo visual).
- **Float/double:** todo `float` en render; evitar introducir `double` en
  funciones con FTRV/FIPR (FPSCR.PR=0).
- **Memoria/hilo:** no añadir allocs por frame en el camino de agua; si se
  cachea algo, que sea estático/por poly en carga o stack acotado.
- **GL:** no romper el fan que dibuja GL sobre los mismos `glpoly_t`; si se
  cambia el layout solo para PVR, aislar por flag/renderer o derivar el strip
  sin tocar `verts[]`.

---

## 8. Pendiente / detalle abierto al retomar

> Punto anotado por el usuario al cerrar esta sesión: **surgió un detalle que
> tenemos que revisar antes de implementar**. Dejarlo escrito aquí al retomar
> (qué detalle, si afecta a la causa raíz, a la geometría de power2 o al plan).

Cosas a confirmar primero al retomar:

1. Reproducir el dump de `power2` en el mismo punto y mirar también
   `R_BrushSetup`, `R_DrawWorld`, `R_WorldLightmap`, `PVR_VtxBuf` y el log de
   atlas/lightmaps; confirmar el reparto real del tiempo y entidades.
2. Confirmar si el detalle nuevo cambia el diagnóstico de agua (p. ej. si hay
   otro bmodel grande, un caso de `pvr_lightmaps 0`/atlas, o un artefacto
   visual que apunte a otro camino).
3. Decidir si el alcance es solo agua de **brush entities** o también agua del
   mundo (comparten `R_SubdivideSurface` y `PVR_DrawWaterSurface*`); el plan
   P1/P2 sirve para ambos porque la emisión es la misma.

---

## 9. Referencias rápidas

- Diagnóstico/metrics: `src/client/cl_metrics.c:46-66`;
  `src/backends/metrics/metrics.c:443, 550-590`.
- Brush/agua: `src/backends/video/pvr/pvr_surf.c:2095-2309`
  (`PVR_DrawBrushModel`, rama agua 2221-2249);
  `src/backends/video/pvr/pvr_warp.c:40-180`;
  `src/backends/video/pvr/pvr_clip.c:86-193`;
  `src/backends/video/pvr/pvr_alias.c:2143-2145, 2188-2205`.
- Emit mundo/brush: `src/backends/video/pvr/pvr_surf.c:378-641`
  (`PVR_EmitPoly`, strip convexo 549-580).
- Subdivisión: `src/backends/video/refresh/r_warp.c:20-35, 122-261`;
  llamadas en `refresh/r_bsp.c:305` y `refresh/r_mcbsp.c:528`.
- Fan→strip alias: `src/backends/video/models/fanstrip.c`
  (`FS_EmitFan` 132, `FS_Validate` 415);
  `stuff/tools/python/cook/fanstrip.py`; tests en
  `stuff/experiments/mcmd2lab/fanstrip_diff.py`.
- Cook MCBSP/BSP: `stuff/tools/python/cook/mcbsp.py:202-258, 649-735`;
  `stuff/tools/python/cook/fuse.py:14, 790`.
- Investigación de transferencia:
  `IA/investigacion-optimizaciones-render-transferencia-2026-12-21.md`
  §3.3 y §8.4.
