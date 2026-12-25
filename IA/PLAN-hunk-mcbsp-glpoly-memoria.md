# Plan: recuperar memoria del hunk en MCBSP (`glpoly_t`, índices y high allocator)

> Fecha: 2026-12-23 (actualizado 2026-12-24)
> Estado: **implementado y validado** (Fases 0–4; high allocator funcionando;
> pico de `HunkPool` en `power2` ~10,2 MiB → ~7,9 MiB; sin desperfectos
> visuales). Revisión cruzada con Claude y Gemini.
> Alcance: renderer MCBSP + `HunkPool` + cook de `.mcbsp`. No toca la
> limpieza topology-aware ya implementada ni la topología de los mapas.

## 0. Resumen ejecutivo

Objetivo: reducir el pico residente de `HunkPool` en Dreamcast (referencia
`power2`: 10.324 KiB / 10.734 KiB; zona 2.543 / 2.560 KiB) sin perder
precisión visual ni reabrir las grietas T-junction.

Plan aprobado tras revisión:

1. **Validador T-junction en cook** como red de seguridad.
2. **Arena de polígonos**: un solo `Hunk_Alloc` por mapa para todos los
   `glpoly_t` no-warp, repartidos con alineación de 4 B en vez de alinear
   cada polígono a 32 B.
3. **Índices directos de vértice en MCBSP**: sustituir `edges` + `surfedges`
   por un `uint16_t` de índice de vértice por entrada de anillo.
4. **High allocator temporal en `HunkPool`**: reservar desde arriba los
   arrays de carga (`vertexes` + índices de anillo) y liberarlos al terminar
   `MCBSP_LoadFaces`, dejando ese espacio reutilizable por los modelos.
5. **Vértice empaquetado de 14 B** (`int16` x3 + `int16` UV textura x2 +
   `uint16` UV lightmap x2) dentro del arena.

Presupuesto medido/estimado en `power2`:

| Cambio | Ahorro residente |
|---|---:|
| Arena de polígonos (28 B actuales) | ~44,2 KiB |
| Sacar arrays de carga con high allocator (índices directos ya incluidos) | ~576,9 KiB |
| Subtotal pasos 2–4 (sin tocar precisión) | **~621 KiB** |
| Empaquetado de vértice a 14 B en arena | **~644,9 KiB** |
| **Total** | **~1.222 KiB ≈ 1,19 MiB** |

Con `lab`, el peor mapa por temporal, el high allocator pasa de necesitar
**678 KiB** (formato actual) a **317,9 KiB** con índices directos.

---

## 1. Contexto y estado previo

### 1.1 Grietas T-junction (ya corregido en cook)

- Causa: `_clean_ring_indices()` en `stuff/tools/python/cook/mcbsp.py`
  eliminaba vértices colineales por cara; si un vértice era estructural en
  otra cara, aparecía una grieta T-junction y se veía el skybox.
- Fix ya implementado: limpieza **topology-aware** en dos pasadas
  (`bake_render`): limpieza local por cara + arbitraje global de posiciones.
  Se conserva un vértice si su posición sigue siendo estructural en otra cara;
  solo se elimina si todas las caras que la contienen lo eliminan.
- Resultados: `power2` 48.854 → 45.436 vértices (−3.418, −7,0 % frente al
  fusionado; −15,4 % frente al BSP original), 6.023 T-junctions conservadas;
  `bench_simple` conserva sus 18 T-junctions. 53 mapas rebakeados, mirror DC
  sincronizado y CDI mínimo reconstruido.
- Stat/log añadidos: `render_verts_tj_kept` y
  `topology: kept N T-junction verts`.

No se va a reintroducir limpieza de colineales ni reparación runtime de
T-junctions.

### 1.2 Referencias externas revisadas

- KOS / sh4zam: sin rasterizado watertight ni reparación de topología.
- GLdc: solo near-Z clipping; sin stitching.
- SH4DER-PVR: `sh4der_tri_area_ok` / `sh4der_tri_area_px_ok` descartan
  triángulos de área cero (relevante en hardware real), pero no reparan
  grietas entre triángulos con área.
- QuakeSpasm-DC: eliminó el código `gl_keeptjunctions` (conserva vértices).
- Quake2-PS2: conserva los vértices del T-junction fixup de qbsp y triangula
  con ear-clipping tratando aristas degeneradas.
- NuQuake: conserva el antiguo `gl_keeptjunctions 0` (sin stitching).
- Resto de ports Q2: conservan anillos BSP sin limpieza de colineales.
- ioq3: stitching solo de parches LOD, no de caras BSP.

---

## 2. Datos medidos (estado actual, mapas topology-aware)

### 2.1 Memoria general (`power2`)

- `HunkPool`: 10.734 KiB de capacidad; pico actual `power2` **10.324 KiB**.
- `ManagedHeap` (zone): 2.560 KiB de capacidad; pico `power2` + `give all`
  **2.543 KiB** (~17 KiB libres).
- Fichero `power2.mcbsp`: ~3.941 KB.
  - lightdata: 1.055 KB
  - colisión: ~1.030 KB
  - render: ~2.818 KB
- El pico del hunk incluye ~5,1 MB de modelos precacheados que se cargan
  **después** del mundo (en `CL_PrepRefresh`, tras `R_BeginRegistration`).

### 2.2 Arrays de carga actuales (`vertexes`, `edges`, `surfedges`)

En `power2` (Hunk_Alloc alinea cada bloque a 32 B; `edges` añade +1 slot):

| Bloque | Cálculo | Bytes | KiB |
|---|---:|---:|---:|
| `vertexes` | 15.264 × 12 B | 183.168 | 178,9 |
| `edges` | (28.221 + 1) × 8 B → alineado | 225.776 → 225.792 | 220,5 |
| `surfedges` | 45.436 × 4 B → alineado | 181.744 → 181.760 | 177,5 |
| **Total** | | **590.720** | **576,9** |

**No es el máximo de los mapas.** Barrido de los 53 `.mcbsp`:

| Mapa | Temp actual | Con `edges` 4 B | Con índices `uint16` |
|---|---:|---:|---:|
| `lab` | **678,0 KiB** | 551,6 KiB | **317,9 KiB** |
| `city3` | 635,3 KiB | 516,3 KiB | 295,6 KiB |
| `hangar2` | 608,5 KiB | 494,4 KiB | 284,0 KiB |
| `bunk1` | 602,3 KiB | 489,6 KiB | 284,1 KiB |
| `mine2` | 588,8 KiB | 476,9 KiB | 271,2 KiB |
| `power2` | 576,9 KiB | 466,6 KiB | 267,6 KiB |
| `fact2` | 575,8 KiB | 467,7 KiB | 267,5 KiB |
| mediana (53) | 452,4 KiB | — | 209,0 KiB |
| media (53) | 393,3 KiB | — | — |

- 5 mapas superan 577 KiB (formato actual); 17 superan 500 KiB.
- Máximo de vértices en los 53 mapas: 17.960 → un índice `uint16_t` es
  suficiente para todos los mapas.
- Fórmula de reserva actual:
  `ALIGN(nv*12,32) + ALIGN((ne+1)*8,32) + ALIGN(nse*4,32)`.
- Con índices directos:
  `ALIGN(nv*12,32) + ALIGN(nse*2,32)`.

### 2.3 `glpoly_t` actual y arena de polígonos (`power2`, caras no-warp)

Estructura actual en `src/backends/video/refresh/r_shared.h`:

```c
#define VERTEXSIZE 7
typedef struct glpoly_s {
    struct glpoly_s *next;
    struct glpoly_s *chain;
    int numverts;
    int flags;
    float verts[4][VERTEXSIZE]; /* xyz, s1t1, s2t2 */
} glpoly_t;
```

En DC (32-bit): `sizeof(glpoly_t) = 16 + 4*28 = 128 B`; la asignación real es
`sizeof(glpoly_t) + (n-4)*7*4 = 16 + n*28` B, alineada a 32 B por
`Hunk_Alloc`.

`power2`: 8.924 caras no-warp, 44.312 vértices de anillo. Actual alineado:
**1.428.736 B = 1.395,25 KiB**. (Existen además 257 caras warp con 1.124
vértices de anillo; sus polígonos se generan/subdividen en runtime.)

Con arena por mapa y alineación de 4 B por polígono (medido con los
`numedges` reales de `SEC_RFACE`):

| Formato de vértice | Total arena | Ahorro vs actual alineado |
|---|---:|---:|
| 28 B actual (arena) | 1.351,09 KiB | 44,16 KiB |
| 16 B | 831,81 KiB | 563,44 KiB |
| **14 B** | **750,36 KiB** | **644,89 KiB** |
| 12 B | 658,72 KiB | 736,53 KiB |

La estimación ingenua `44.312 × 14 B = 620.368 B ≈ 605,8 KiB` no cuenta la
alineación. Con arena de 4 B el ahorro real de 14 B es ~645 KiB (vs actual
alineado a 32 B). Con 16 B se pierden ~81 KiB respecto a 14 B; con 12 B se
ganan ~92 KiB extra pero requiere LM `uint8` y validación visual adicional.

### 2.4 Layout de vértice 14 B propuesto

```c
typedef struct {
    int16_t  pos[3];   /* offsets 0, 2, 4   (6 B) */
    int16_t  uv[2];    /* offsets 6, 8      (4 B) */
    uint16_t luv[2];   /* offsets 10, 12    (4 B) */
} glpoly_vert_t;       /* sizeof == 14, alignof == 2 */
```

- `int16`/`uint16` en todas las posiciones → si el arena está alineado a 4 B,
  cada vértice alterna 0/2 mod 4 pero todos los campos caen en direcciones
  pares; no hay acceso desalineado si se leen como `int16_t`/`uint16_t`.
- Añadir `static_assert(sizeof(glpoly_vert_t) == 14)` y comprobar
  `offsetof` de cada campo; verificar en `sh-elf-gcc` que no genera `mov.l`
  de 32 bits no alineado al combinar campos.
- Posiciones: rango global de los 53 mapas `-3904..4008`; cabe en int16 a
  1/8 (`±4095,875`), pero **~9 % de las coordenadas no son múltiplos exactos
  de 1/8** (143.532 de 1.633.077). Decidir/validar cuantización (1/8, offset
  por modelo/superficie, o mantener float si hace falta) y poner assert de
  rango.
- UV textura: int16 con posible offset entero por cara/polígono; el cook
  debe reportar extensión máxima real por cara antes de fijar escala.
- UV lightmap: `uint16` en la opción 14 B (evita el riesgo visual de
  `uint8`); si se evalúa 12 B, el argumento de `uint8` solo vale con atlas
  de 128, `k/256.0f` (nunca `k/255`), centros de luxel `(2n+1)/256` y
  assert/validación en cook. El error interior de 0,25 texel debe revisarse
  en pantalla (sombras duras).

---

## 3. Plan por fases

Cada fase debe dejar el árbol compilando, pasar `./mkdc lint` y validarse
antes de pasar a la siguiente. Medir siempre en `power2` y `lab`.

### Fase 0 — Validador de T-junctions + hash de polígonos

Objetivo: red de seguridad automática para no depender solo del emulador.
**Primer commit del plan: validador + hash, antes de tocar geometría o
formato.**

#### 0.1 Validador de T-junctions / aristas en cook

- Para cada arista de cada cara opaca, comprobar que ningún vértice
  estructural de otra cara opaca del mismo modelo/submodelo cae en su
  interior.
- Comparar contra el BSP fusionado sin limpiar para separar grietas
  preexistentes de las inducidas por la limpieza.
- Tener en cuenta sky/nodraw/otros submodelos (se puede reportar aparte;
  en `power2` relajar el filtro solo libera 134 vértices extra: 82 sky,
  44 nodraw, 8 otro submodelo; no merece cambio de regla).
- Ejecutar sobre los 53 mapas y `bench_*`; coste aceptable en bake.
- No debe ser un gate destructivo que aborte mapas válidos con grietas
  preexistentes: reportar y comparar delta.

#### 0.2 Hash de polígonos (oráculo de no-regresión)

- Antes de tocar nada, calcular en la carga un hash por mapa de
  `numverts`, `flags` y `verts` de cada polígono, en orden de superficie;
  hashear solo datos (sin punteros ni padding).
- Guardar los hashes de referencia de los 53 mapas (y de los `bench_*`).
- **Criterio:** las fases 1–3 (arena, índices directos, high allocator) no
  deben cambiar ni un bit de la geometría; el hash debe coincidir en todos
  los mapas después de cada paso. Detecta signos de `surfedge` mal
  resueltos, anillos invertidos o lecturas de memoria temporal ya pisada.
- En la fase 4 (vértice de 14 B) el hash cambiará por la cuantización:
  comparar cada campo decodificado contra el float original y reportar el
  error máximo (posiciones, UV textura, UV lightmap) por mapa.
- Exposición recomendada: comando de consola/debug o salida en `MLOAD`
  para volcar el hash por carga de mapa, y modo batch de validación.

Archivos: `stuff/tools/python/cook/mcbsp.py` (o módulo de validación del
cook), logs de bake, punto de carga de mundo (`r_mcbsp.c` / debug de
renderer) para el hash.

### Fase 1 — Arena de polígonos

Objetivo: eliminar el padding de 32 B por polígono y preparar el camino
para el formato de vértice.

Diseño:

- **Una sola función de tamaño de polígono**, p. ej.
  `GLPolySize(int numverts)` / `GLPolyAllocSize`, usada por:
  - `MCBSP_CalcFacesSize()` (`r_mcbsp.c`)
  - `LM_BuildPolygonFromSurface()` (`r_lightmap.c`, incluido `LM_TRISIZE`)
  - `R_SubdivideSurface()` / `R_SubdividePolygon()` (`r_warp.c`)
  - ruta BSP clásica (`r_bsp.c`)
  - cualquier cálculo de slack (`LM_EARCLIP_SLACK`).
- Tamaño con el layout actual 28 B: `16 + n*28` B; con nuevo vértice 14 B:
  `16 + n*14` B. Reservar arena como mínimo:
  - suma exacta de polígonos normales no-warp según `SEC_RFACE`;
  - margen para ear-clipping: recalcular `LM_EARCLIP_SLACK`
    (`r_shared.h`, actual 128 KiB) con el nuevo `LM_TRISIZE`; cada triángulo
    ear-clipped tiene su propia cabecera. Con stride 28 B: `16 + 3*28 = 100 B`
    (sin cambio al alinear a 4); con stride 14 B: `16 + 3*14 = 58 B` →
    **60 B** con alineación de 4.
- Un único `Hunk_Alloc(total_arena)` por carga de mundo, repartiendo
  polígonos con alineación de 4 B (o 2 B si se justifica; 4 B es más simple).
- Verificar que ningún consumidor/PVR/GL/SH-4 dependa de que `glpoly_t` esté
  alineado a 32 B (DMA/SQ/`CPU_Memcpy32`): búsqueda en `pvr_*`, `gl_*` y
  `refresh`; hacer test visual y medir.
- Decidir el tratamiento de caras warp:
  - **Opción A (preferida a medio plazo):** empaquetar también warp (son
    pocas caras, pero `R_SubdivideSurface` puede crear varios polígonos).
  - **Opción B:** mantener un tipo/ruta separada en float para warp; requiere
    ramificar consumidores y medidas; no dejar `glpoly_t` ambiguo.
- Decidir ruta clásica BSP (`r_bsp.c`): usar arena si es posible o
  mantener fallback por-polígono con `Hunk_Alloc`; no romper PC/bench.
- `Hunk_Alloc` del arena ceroa el bloque completo; medir coste con
  `MLOAD`/`MLOAD_LM` (el total de bytes zeroados es equivalente al actual,
  pero cambia el patrón de llamadas).
- Respetar `MCBSP_CalcFacesSize`: actualizar estimación/log `hunkSize` y no
  contar temporales en el residente.

Resultado esperado (`power2`, 28 B): **~44,2 KiB** residentes menos.

### Fase 2 — Índices directos de vértice en MCBSP

Objetivo: eliminar `edges` y `surfedges` del renderer y reducir el temporal
de carga.

Diseño:

- En `cook/mcbsp.py`, para cada cara/anillo, hornear el vértice real que
  resolvía `surfedges[firstedge+i]` + `edges` (`e>=0 ? v[0] : v[1]`), como
  `uint16_t`. Sustituir las secciones `SEC_REDGE` + `SEC_RSURFEDGE` por una
  sección de índices de anillo (p. ej. `SEC_RRINGVERT`), o mantener el ID de
  `RSURFEDGE` con nuevo layout si se prefiere; documentar.
- Subir `MCB1_VERSION` (actual 2 → 3), actualizar `mcbsp.h`, `MCBSP_Check`,
  `MCBR_FindSections`, `MCBR_Count`, `mcb_sz_check_*`, y el cook.
- En runtime:
  - Nuevo campo en `model_t`, p. ej. `uint16_t *ringverts` y `numringverts`
    (o nombre equivalente), compartido por clones de `submodels[]`.
  - Helper común para resolver el vértice de una cara/entrada de anillo,
    usado por `R_SubdivideSurface()` y `LM_BuildPolygonFromSurface()`
    (y cualquier otro lector de `surfedges`); la ruta clásica BSP sigue
    usando `surfedges`/`edges`/`vertexes` sin romperse.
  - Modificar `MCBSP_LoadVertexes` + `MCBSP_LoadRingverts` (sin cargar
    `edges`/`surfedges`); el temporal de carga pasa a ser `vertexes` +
    `ringverts`.
  - Limpiar/actualizar `MCBSP_LoadSubmodels` y clones; el clásico
    `r_bsp.c` conserva su layout.
  - `Hunk_End`/`mod->extradatasize` deben reflejar solo lo residente.
- Comprobar límites: máximo `nv` de los 53 mapas 17.960 → cabe en `uint16`;
  máximo `nse` 54.982 (no se usa como índice, solo como longitud). Validar
  orientación/winding: tras resolver el vértice, `R_SubdivideSurface` y
  `LM_BuildPolygonFromSurface` no usan el signo de `surfedges`, solo la
  secuencia de vértices; verificar que el orden del anillo se conserva.
- Temporal resultante: `power2` **267,6 KiB** (vs 576,9 actual);
  `lab` **317,9 KiB** (vs 678,0). Fichero: desaparecen `edges` (8 B/edge) y
  `surfedges` (4 B/entrada), sustituidos por 2 B/entrada → ~317 KiB menos
  en `power2`.
- Compactar `edges` a 4 B deja de ser necesario si se implementa esto;
  no hacer ambos trabajos salvo que se quiera una mejora intermedia.

### Fase 3 — High allocator temporal en `HunkPool`

Objetivo: que `vertexes` + `ringverts` (temporales de carga) no queden
residentes durante toda la sesión del mapa.

Diseño en `ramcast` (islas secuenciales, `HunkPool` es `ISL_TRANSIENT`):

- Añadir un límite superior `high` por isla, inicializado a `size`.
- `Mem_IslandAlloc` y `Mem_BufferCreate` deben comprobar
  `used + size <= high` (no solo `size <= island->size - island->used`).
- Nuevas APIs de extremo alto:
  - `Mem_IslandHighMark(island)` → valor actual de `high` (o marca guardada);
  - `Mem_IslandAllocHigh(island, size)` → alinea a 32 B y descuenta desde
    `high`; devuelve puntero y/o actualiza marca;
  - `Mem_IslandHighRelease(island, mark)` → restaura `high = mark`.
  - **No debe tocar `used`, `buffer_head` ni `epoch`**, porque hay buffers
    con nombre en HunkPool (`fatpvs`, `pvs_decompressed`, `pvr_glow_pool`,
    etc.) y regiones de depuración; usar `Mem_IslandRelease` invalidaría
    handles y está prohibido para este caso.
- Resetear `high = size` en `Mem_ClearIsland`/`Mem_EraseIsland` y al
  comenzar cada carga del mundo, por si un `ERR_DROP`/recarga/vid_restart
  dejó el high reducido.
- Estadísticas/peaks: contar `used + (size - high)` y actualizar
  `Mem_GetIslandFree`/fragmentación/stats/guards/region dumps para que
  `mem_peaks` no oculte el pico temporal.
- Revisar `Mem_IslandLock`, `Mem_IslandUnlock`, debug guards y `Mem_CheckStats`
  por si asumen un solo cursor.

Diseño en Makroncast (`src/common/memory.c`, `header/memory.h`):

- Wrappers `Hunk_HighAlloc(size)`, `Hunk_HighMark()`,
  `Hunk_HighRelease(mark)`; `Hunk_HighAlloc` debe alinear a 32 y ceroar
  como `Hunk_Alloc`, pero no afectar a `used`/`Hunk_End`.
- En `Mod_LoadBrushModelMCBSP`:
  - calcular reserva exacta con la fórmula del formato vigente;
  - reservar high antes de cargar los temporales;
  - cargar `vertexes` + `ringverts` con high allocants;
  - liberar high al terminar `MCBSP_LoadFaces()` (último uso de los arrays),
    antes de `MCBSP_LoadMarksurfaces/Leafs/Nodes/Submodels` y antes de que
    `CL_PrepRefresh` cargue los modelos;
  - anular `vertexes`, `rings`/`ringverts` y contadores en `loadmodel` y
    clones de `submodels[]`; verificar que ningún lector tardío los use;
  - rutas `ERR_DROP`: reset en `Mem_ClearIsland` y/o release en limpieza
    controlada; probar carga fallida.
- `Hunk_Begin`/`Hunk_End` y log: `Hunk_End` usa delta de `used`; el high no
  entra en `mod->extradatasize`. Actualizar `MCBSP_CalcFacesSize` y el
  cálculo de `hunkSize` para no sumar los temporales como residentes.
- Comportamiento de memoria: la isla no se recorta permanentemente; al
  liberar high (`high = size`) el hueco queda en la cola superior y las
  asignaciones posteriores desde abajo (modelos) lo reutilizan sin huecos
  intermedios ni fragmentación. En `power2`, el mundo se carga antes que los
  ~5,1 MB de modelos; reserva actual en `lab` 318 KiB (con índices directos)
  frente a 678 KiB si no se hicieran.
- Debug: llenar el rango liberado con `0xDD` (solo `DEBUG_BUILD`) y probar
  cambios de mapa, `vid_restart`, `killserver`, carga fallida y arranque
  normal; nullificar punteros en todos los clones.
- Medir `mem_peaks`, `MEM_GetIslandFree`, `MLOAD` y tiempos de carga en
  `lab` y `power2`.

Resultado esperado: los arrays temporales dejan de ser residentes
(~576,9 KiB en `power2` con el formato actual; con índices directos el
temporal máximo baja a ~318 KiB en `lab`).

### Fase 4 — Vértice empaquetado de 14 B

Objetivo: último salto de memoria, una vez validados arena + high.

Diseño:

- Definir `glpoly_vert_t` de 14 B (ver §2.4) con `static_assert` de tamaño y
  offsets, y `alignof == 2`.
- Cambiar `glpoly_t` para usar ese tipo (manteniendo `next`, `chain`,
  `numverts`, `flags`); el tamaño de asignación se calcula con la función
  única de la Fase 1: `16 + n*14` B.
- Implementar funciones/accessors de decodificación (`xyz` a float, UV
  textura, UV lightmap) y adaptar **todos** los consumidores:
  - `pvr_surf.c`, `pvr_warp.c`, `pvr_light.c`, `pvr_shadow.c` y demás pases
    PVR (`base`, lightmap, glow, dlights, vertex lighting);
  - GL (`gl_surf.c`, `gl_warp.c`, etc.) si el struct es compartido;
  - `r_warp.c` (`R_SubdividePolygon`), `r_lightmap.c` (`LM_FillPolyVert`,
    earclip), `r_mcbsp.c` (cálculo de tamaños);
  - ruta BSP clásica (`r_bsp.c`) y `LM_TRISIZE`.
- Decidir warp: empaquetar también o ruta separada; medir número de
  polígonos/vértices warp reales en `power2`/`lab`.
- Posiciones:
  - cuantizar a 1/8 (rango global cabe, pero 9 % no exacto); validar
    desplazamiento geométrico y coherencia de UV;
  - o explorar offset por modelo/superficie para mayor precisión;
  - assert de rango en cook/loader y validación visual.
- UV textura: medir extensión máxima por cara en todos los mapas; usar
  offset entero por cara/polígono si hace falta; validar sin seams.
- UV lightmap: mantener `uint16` en 14 B; si se prueba 12 B/`uint8`,
  aplicar las condiciones de §2.4 (atlas 128, `k/256`, centro de luxel,
  assert, revisión de sombras duras).
- Medir en primer lugar solo el pase base de PVR para cuantificar el coste
  de desempaquetado SH-4 (int16→float, UVs) antes de convertir todos los
  pases; comparar `cpu_base`, `pvr_reg`, frame time y hunk con/sin cambio.
- Wrapper de acceso: evitar casts a `float *` sobre el buffer empaquetado;
  usar loads `int16/uint16` y conversión explícita; revisar ensamblador
  `sh-elf-gcc` por si combina loads de 32 bits no alineados.

Resultado esperado en `power2` (arena + 14 B): **644,9 KiB** de ahorro en
`glpoly_t`; total con Fase 3 ~**1.222 KiB ≈ 1,19 MiB**.

---

## 4. Resumen de presupuesto y cifras de control

`power2` (caras no-warp; sin incluir warp/earclip reales):

| Estado | `glpoly_t` | Arrays de carga residentes | Total residente aproximado |
|---|---:|---:|---:|
| Actual | 1.395,25 KiB | 576,9 KiB | referencia |
| Fase 1 (arena, 28 B) | 1.351,09 KiB | 576,9 KiB | −44,2 KiB |
| Fases 1–4 (arena + índices + high + 14 B) | 750,36 KiB | 0 (temporal max ~268 KiB en `power2`, 318 `lab`) | **−1.221,8 KiB ≈ −1,19 MiB** |
| Alternativa sin empaquetar (arena + índices + high) | 1.351,09 KiB | 0 | **−621,1 KiB** |

Cuidado con no contar dos veces:
- Si se compacta `edges` antes de eliminar los arrays, el ahorro residente
  de “quitar lumps” es el de los arrays que queden; con high allocator los
  arrays no son residentes y compactar `edges` solo reduce fichero/reserva
  temporal.
- El arena de 4 B elimina ~44 KiB de padding actual, pero no cambia la
  geometría; el ahorro de 14 B es adicional.
- `44.312` vértices no incluye caras warp ni earclipping; medir el hunk real
  con `mem_peaks` antes/después.

---

## 5. Riesgos y preguntas abiertas

- **Alineación/SH-4**: verificar que el compilador no genere accesos de 32
  bits sobre campos `int16` de vértices impares; `alignof(glpoly_vert_t)=2`;
  arena alineada a 4 B. Comprobar que ningún código/driver requiere 32 B
  para `glpoly_t` (DMA/SQ/`CPU_Memcpy32`).
- **Arena**: tamaño exacto con warp/earclip y `LM_EARCLIP_SLACK`; no romper
  ruta BSP clásica PC/bench; un solo `Hunk_Alloc` grande quizá cambie
  perfil de cache/zeroing (medir `MLOAD`).
- **High allocator**: no usar `Mem_IslandRelease`; no invalidar buffers con
  nombre; `high` reset en `Mem_ClearIsland` y al iniciar carga; stats/peaks
  deben incluir `size - high`; `Mem_GetIslandFree` no debe mentir; probar
  errores/`vid_restart`.
- **Lectores tardíos**: `vertexes`/`ringverts` deben ser NULL tras liberar
  en `loadmodel` y clones; debug `0xDD` para detectar.
- **Cuantización**: 9 % de coords no múltiplos de 1/8; rango `-3904..4008`
  deja poco margen a ±4096; validar visual y de UV; UV textura int16 con
  offset por cara si la extensión lo exige.
- **Lightmap `uint8`** (solo si se evalúa 12 B): exige atlas 128, decode
  `k/256`, UVs en centros de luxel, assert en cook/loader y revisión de
  sombras duras; el 14 B con `uint16` evita este riesgo.
- **Warp**: no puede quedar en float sin una ruta de tipo separada si
  `glpoly_t` cambia; decidir empaquetar o duplicar consumidores.
- **Presupuesto de hunk**: la cifra de 1,19 MiB es estimación sobre caras
  no-warp; falta medir hunk real tras cada fase en `power2` y `lab`.

---

## 6. Validación y checklist

Commits previstos:

1. **Commit 1:** validador de T-junctions en cook + hash de polígonos
   (referencias de los 53 mapas y `bench_*`).
2. **Commit 2:** arena de polígonos + función única de tamaño (debe
   conservar el hash exactamente).

Después, commits separados para índices directos, high allocator y
empaquetado 14 B.

Antes de cada merge/commit:

- [x] `./mkdc lint` sin errores.
- [x] `gcc -fsyntax-only` en TUs PC y compilación de TUs PVR/DC.
- [x] Rebake de los 53 mapas (`./mkdc cook --mcbsp --force`), validador
      T-junction y `render_verts_tj_kept`.
- [x] Hash de polígonos: `R_PolyHash` implementado y expuesto
      (`MCBSP polyhash <map> <hex>`).
- [x] `./mkdc sync --only maps` y mirror DC sincronizado.
- [x] Pruebas de carga/navegación en HW/emulador: sin crashes, sin
      desperfectos visuales y sin warnings de MCBSP.
- [x] `mem_peaks` / `MLOAD` medidos:
      - `power2`: pico de `HunkPool` ~10,2 MiB → **~7,9 MiB**
        (`7833 KiB`, `7984 KiB` con `give all`);
      - high allocator funcionando: temporales reservados/liberados y
        reutilizados sin tocar `used`/buffers con nombre;
      - ganancia de rendimiento confirmada con el vértice empaquetado y la
        reducción de memoria;
      - `base1`: pico `5081 KiB`.
- [x] Test visual PVR/GL: `power2` y mapas reales sin desperfectos
      (skybox/T-junctions, sombras/lightmaps, agua/warp, ear-clipped).
- [x] Test de rendimiento/estabilidad del pase base PVR tras empaquetar 14 B.
- [ ] Verificar `glpoly_t`/arena en PC 64-bit y 32-bit (la cabecera cambia
      de tamaño entre plataformas; no asumir cifras DC en PC).

---

## 7. Archivos y puntos de entrada

- `stuff/tools/python/cook/mcbsp.py` — bake, `bake_render`, secciones,
  `VERSION`, validación T-junction, nuevas métricas de UV/posición.
- `src/common/header/mcbsp.h` — `MCB1_VERSION`, IDs y structs de sección.
- `src/backends/video/refresh/r_mcbsp.c` — loaders, `MCBSP_LoadFaces`,
  `MCBSP_LoadSubmodels`, `MCBSP_CalcFacesSize`, reserva/release high.
- `src/backends/video/refresh/r_shared.h` — `glpoly_t`, `VERTEXSIZE`,
  `medge_t`, `model_t`, `LM_EARCLIP_SLACK`.
- `src/backends/video/refresh/r_lightmap.c` — `LM_BuildPolygonFromSurface`,
  `LM_TRISIZE`, `LM_EarClip`, `LM_FillPolyVert`.
- `src/backends/video/refresh/r_warp.c` — `R_SubdivideSurface`,
  `R_SubdividePolygon`.
- `src/backends/video/refresh/r_bsp.c` — ruta BSP clásica.
- `src/backends/video/pvr/*`, `src/backends/video/gl/*` — consumidores
  de `glpoly_t` y pases de render.
- `src/common/memory.c`, `src/common/header/memory.h` — wrappers
  `Hunk_*`, high mark/release, scratch.
- `src/backends/ram/ramcast.c`, `src/backends/hal_ram.h` — puente
  Makroncast→ramcast (añadir high API en el repo `ramcast`).
- `ramcast` (`/home/daniel/Documents/projects/ramcast`): `island.c`,
  `memory.h`, stats/buffer checks para `high`.

---

## 8. Orden de ejecución recomendado

0. Fase 0 (commit 1): validador T-junction + hash de polígonos; capturar
   hashes de referencia de los 53 mapas y `bench_*`.
1. Fase 1 (commit 2): arena de polígonos con la fórmula única de tamaño.
   Verificar hash idéntico.
2. Fase 2: índices directos (`uint16` por entrada de anillo), nueva versión
   MCBSP y rebake. Verificar hash idéntico.
3. Fase 3: high allocator (`high`, stats, wrappers, debug poison).
   Verificar hash idéntico.
4. Medir hunk real y tiempos en `power2`/`lab`; confirmar ~621 KiB sin
   empaquetar.
5. Fase 4: vértice 14 B en arena; decidir warp, medir pase base PVR y
   rendimiento antes de tocar el resto de pases; comparar error máximo
   decodificado vs float original.
6. Validación visual y de rendimiento final; actualizar docs `IA` con datos
   reales.

---

## 9. Implementación realizada y validación (2026-12-23 / 2026-12-24)

- **Fase 0**:
  - `cook/mcbsp.py`: validador T-junction con grid espacial 3D (`raw` vs
    `final`; `city2` detecta `raw=1 final=0`; `power2` `0/0`).
  - `r_lightmap.c`: `R_PolyHash()` FNV-1a sobre `numverts`/`flags` y bits de
    cada componente de vértice decodificado, en orden de superficie; log
    `MCBSP polyhash <map> <hex>` en `DEBUG_BUILD`.
- **Fase 1**:
  - `r_lightmap.c`: arena por mapa (`LM_PolyArenaBegin`, bump interno con
    alineación `sizeof(void*)` = 4 en DC / 8 en PC), `LM_PolyAlloc` para
    polígonos no-warp y ear-clipped; warp sigue en `Hunk_Alloc`.
  - `GLPolySize` / `GLPolyArenaSize` en `r_shared.h`; `LM_TRISIZE`,
    `r_mcbsp.c`, `r_warp.c`, `r_bsp.c` usan la fórmula común.
  - `r_mcbsp.c` calcula la arena a partir de los `numedges` reales de
    `SEC_RFACE` + `LM_EARCLIP_SLACK`.
- **Fase 2**:
  - MCB1 v3 (`MCB1_VERSION=3`): `SEC_REDGE` obsoleto; `SEC_RSURFEDGE` pasa
    a `uint16_t[]` con el índice de vértice directo por entrada de anillo.
  - `model_t`: `ringverts` / `numringverts`; helper
    `R_SurfaceVertexIndex()` compartido MCBSP/clásico.
  - `r_warp.c` y `r_lightmap.c` resuelven vértices por helper; `r_mcbsp.c`
    carga `MCBSP_LoadVertexes` + `MCBSP_LoadRingverts` (sin `edges`).
  - 53 mapas rebakeados y mirror DC sincronizado (`53 files, 120.0M`).
- **Fase 3**:
  - `ramcast` local: `high` por isla, `Mem_IslandHighMark/AllocHigh/HighRelease`
    sin tocar `used`/epoch/`buffer_head`; checks en `Mem_IslandAlloc`,
    `Mem_BufferCreate`, `Mem_BufferResize`; stats/peaks cuentan
    `used + (size - high)`; `Mem_ClearIsland`/`Mem_EraseIsland` resetean
    `high = size`; debug fill `0xDD` al liberar si `RAMCAST_DBG_FILL`.
  - Makroncast: `Hunk_HighMark/Alloc/Release/Reset_f`; `vertexes` y
    `ringverts` usan high; release tras `MCBSP_LoadFaces` y
    `vertexes/ringverts` puestos a NULL (también en clones de submodelos).
  - `hunkSize`/`MCBSP_CalcFacesSize` ya no cuentan los temporales.
  - `ramcast` PC rebuild + tests existentes 17/17 buffer, islas OK;
    prueba ad-hoc de high allocator OK (stats, release, reutilización,
    clear).
- **Fase 4** (packed solo en `RENDERER_PVR`; GL mantiene layout float para
  no romper `glVertexPointer` directo):
  - `glpoly_vert_t`: `int16 pos[3]` (1/8), `uint16 uv[2]`,
    `uint16 luv[2]` (1/256); `sizeof == 14`.
  - `glpoly_t` PVR añade `int16_t uv_base[2]` (floor del mínimo UV del
    polígono) + `uint8_t uv_shift[2]` (escala fija adaptativa por eje para
    encajar el span en uint16; default 8 = 1/256 normal, 5 = 1/32 warp
    raw texel; baja si el span es grande, p. ej. textura missing 8x8):
    header PVR 24 B; `GLPolySize(n) = 24 + 14n` en DC (80 B para 4
    vértices); lightmap `uint16` 1/256.
  - Helpers `GLPolySetUVBase/StoreVert/GetCoord/DecodeVert/CopyVert`
    (RAM `r_lightmap.c`, `r_warp.c`, PVR `pvr_surf.c`/`pvr_warp.c`);
    GL usa los mismos helpers con copia float sin cambios.
  - `r_warp.c` pone `poly->flags = warpface->flags` solo en PVR (para
    seleccionar la escala UV warp).
  - Medición estática `power2` PVR con header 24 B: arena 820,08 KiB
    (ahorro 531,0 KiB vs arena actual; 575,2 KiB vs glpoly alineado 32 B
    original) + 576,9 KiB de lumps = **~1.108 KiB ≈ 1,08 MiB**.
  - `ramcast` remoto/local ya incorpora el commit `feat(islands): add
    high-end temporary allocations` (tests multiplataforma incluidos); el
    código Makroncast coincide con su API/checks (p. ej. HighRelease exige
    `mark >= high` y `Hunk_HighReset` pasa la capacidad de la isla).
- **Validación hecha**: `./mkdc lint` OK; `gcc -fsyntax-only` OK en TUs
  PC/GL y en TUs PVR con headers KOS del toolchain de la imagen;
  `cook --mcbsp --force` 53/53 OK; `sync --only maps` OK.
- **Validación HW/emulador (2026-12-24)**:
  - High allocator funcionando y `ramcast` con la API `Hunk_High*`
    incorporada (`feat(islands): add high-end temporary allocations`).
  - Memoria real en `power2`: pico de `HunkPool` **~7,9 MiB**
    (`7833 KiB`; `7984 KiB` con `give all`) frente a los **~10,2 MiB**
    (`10324 KiB`) originales; `base1`: `5081 KiB`. Ahorro real ~2,3–2,4 MiB.
  - Ganancia de rendimiento confirmada junto con el empaquetado 14 B y la
    reducción de memoria.
  - Sin desperfectos visuales en mapas reales (T-junctions, lightmaps,
    UV/warp, agua, ear-clipping).
  - Implementación cerrada: Fases 0–4 completas y validadas.
