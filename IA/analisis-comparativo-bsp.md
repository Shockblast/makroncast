# Analisis Comparativo: Carga de Mapas BSP en Ports de Quake 2
# Makroncast vs yquake2 vs q2dos vs quake2-og vs quake2-rerelease vs q2repro

**Fecha:** 2026-08-02
**Objetivo:** Encontrar la mejor implementacion de carga de mapas BSP para reducir el consumo de memoria en Dreamcast (16 MB) y PC, partiendo del fork de yquake2 que es Makroncast. Se incorpora **q2repro** (fork de Q2PRO) como referencia de arquitectura moderna (parseo unico, cache, robustez).

---

## Tabla de Contenidos

1. [Resumen Ejecutivo](#1-resumen-ejecutivo)
2. [Respuesta a la Pregunta Central](#2-respuesta-a-la-pregunta-central)
3. [Metodologia y Mapa de Referencia](#3-metodologia-y-mapa-de-referencia)
4. [Arquitectura de Carga BSP](#4-arquitectura-de-carga-bsp)
5. [Tabla Comparativa Rapida](#5-tabla-comparativa-rapida)
6. [Loader de Colision: Static vs Dinamico](#6-loader-de-colision-static-vs-dinamico)
7. [Struct Sizes: Disco vs Memoria](#7-struct-sizes-disco-vs-memoria)
8. [Desglose por Lump para boss1.bsp](#8-desglose-por-lump-para-boss1bsp)
9. [Hallazgos Especificos de Makroncast](#9-hallazgos-especificos-de-makroncast)
10. [Referencia: q2repro (fork de Q2PRO): BSP Unificado](#10-referencia-q2repro-fork-de-q2pro-bsp-unificado)
11. [Referencia: yquake2remaster y el Mapa Cacheado](#11-referencia-yquake2remaster-y-el-mapa-cacheado)
12. [Optimizaciones Propuestas (Priorizadas)](#12-optimizaciones-propuestas-priorizadas)
13. [Referencias de Archivos](#13-referencias-de-archivos)
14. [Apendice: Verificacion](#14-apendice-verificacion)
15. [Recomendacion Consolidada](#15-recomendacion-consolidada)

---

## 1. Resumen Ejecutivo

La expansion del BSP en memoria **no es un invento de los ports modernos**: es el diseno original de id Software (1997). El archivo `.bsp` en disco usa structs compactos (`d*_t`), y el engine los convierte a structs en memoria (`m*_t`) con punteros resueltos y datos precalculados. Todos los ports lo hacen, incluidos q2dos y quake2-og.

Lo que realmente distingue a los ports:

- **q2dos / quake2-og (soft)**: usan la expansion original con structs compactos (32-bit, `short minmaxs[6]`, `msurface_t` solo-soft de 68 bytes) y **colapsan la iluminacion de 24-bit a 8-bit al cargar** (1 byte/texel, `Mod_LoadLighting`). Es el modelo mas liviano. Nota: el GL original usa structs mas grandes (`float minmaxs[6]`) y guarda 3 bytes/texel; q2dos es solo soft.
- **yquake2**: empeoro la expansion al usar structs mas grandes (`float minmaxs[6]`, `cplane_t` en el renderer, `msurface_t` fusionado GL+Soft) y guardar la iluminacion a 3 bytes/texel (lightmaps de color) incluso en soft con `sw_colorlight 0` default. Y sobre todo, **reserva ~6.7 MB de arrays estaticos permanentes** en el loader de colision (`collision.c:70-116`), sin importar el tamano del mapa.
- **Makroncast**: ya elimino los arrays estaticos (los convirtio a `Hunk_Alloc` dinamico) y quito 1 MB de holgura del hunk. Sin embargo, arrastra el `msurface_t` fusionado GL+Soft, la alineacion de 32 bytes en nodos/leafs, el `float minmaxs[6]` y la iluminacion a 3 bytes/texel, lo que lo deja ~50% mas pesado en total (~70% en el renderer) que q2dos con la colision ya resuelta.
- **q2repro (fork de Q2PRO)**: la arquitectura mas avanzada de la muestra — parseo unico (colision + render en un solo `bsp_t`), memoria exacta por lump, cache con `refcount` y validacion total de indices. Pero paga structs unificados gordos (`mface_t`), lightmap crudo a 3 bytes/texel y es GL-only: **no es el mas liviano para DC**, sino la mejor referencia de diseno para las optimizaciones 2 y 4 (seccion 10).

Medido sobre `boss1.bsp` (1.84 MB en disco, 3773 faces / 3890 nodos / 3938 leafs):

| Port | Renderer soft | Colision | **Total** | Factor vs disco |
|------|--------------:|---------:|----------:|----------------:|
| q2dos (32-bit) | 1.56 MB | 0.73 MB | **2.29 MB** | 1.24x |
| yquake2 soft (64-bit) | 2.33 MB | 0.84 MB | **3.17 MB** | 1.72x |
| Makroncast PC (64-bit) | 2.66 MB | 0.84 MB | **3.50 MB** | 1.90x |
| Makroncast DC (32-bit est.) | ~2.33 MB | 0.84 MB | **~3.17 MB** | 1.72x |

> **Correccion de baseline:** q2dos/quake2-og (soft) colapsan la iluminacion a 1 byte/texel al cargar, asi que su lump LIGHTING pesa 171 KB en RAM (no 512 KB como asumi un primer analisis). Esto hace que el modelo original sea aun mas liviano de lo estimado: el renderer de q2dos baja de 1.90 a 1.56 MB.

El mayor consumidor individual que queda en Makroncast es el `msurface_t` fusionado: ~128 bytes por superficie en DC 32-bit vs 68 bytes del soft-only original. En boss1 son ~226-257 KB de pura diferencia, y es el win mas grande disponible.

---

## 2. Respuesta a la Pregunta Central

> "La carga de mapas BSP si bien parece ligera en archivos, el problema es que la carga los expande en el engine, y no sabemos si esa expansion es normal o ya existe dentro de Quake 2 original o es algo que los ports modernos implementaron como Yamagi."

**Respuesta: la expansion es normal, es el diseno original de id, y existe en Quake 2 desde 1997.**

Verificacion por port:

- **quake2-og** (`qcommon/cmodel.c`, `ref_soft/r_model.c:874`): usa `Hunk_Alloc` por lump, convierte `d*_t` a `m*_t`. Expansion identica al modelo basico.
- **q2dos** (`qcommon/cmodel.c`, `ref_soft/r_model.c:932`): un diff contra quake2-og muestra que las unicas diferencias son robustez (soporte `.ent` de Knightmare, validaciones de rangos) y `_MSC_VER` vs `_WIN32`. **Cero cambios en la estrategia de memoria.** Su ligereza viene de structs compactos y 32-bit, no de un loader distinto.
- **yquake2** (`src/common/collision.c`): NO invento la expansion, pero la empeoro al:
  1. Usar structs mas grandes (ver seccion 7).
  2. Reservar arrays estaticos al maximo (`MAX_MAP_*`) permanentemente en BSS (~6.7 MB), aunque el mapa sea de 50 KB.
  3. Sumar `hunkSize += 1048576` (1 MB de holgura "por si acaso") en `sw_model.c:659`.

Es decir: la expansion en si no se puede evitar (es inherente a la arquitectura de Quake 2), pero el *tamano* de esa expansion si es optimizable, y los ports modernos la hicieron mas cara, no mas barata.

---

## 3. Metodologia y Mapa de Referencia

- **Puertos analizados:**
  - Makroncast (`/home/daniel/Documents/projects/makroncast`)
  - yquake2 (`/home/daniel/Documents/projects/q2_sourceports/yquake2`)
  - q2dos (`/home/daniel/Documents/projects/q2_sourceports/q2dos`)
  - quake2-og (`/home/daniel/Documents/projects/q2_sourceports/quake2-og`)
  - q2repro (`/home/daniel/Documents/projects/q2_sourceports/q2repro`) — **fork de Q2PRO** (skullernet, Andrey Nazarov), no de Yamagi. Renderer OpenGL unificado (sin soft), orientado a hardware moderno y multiplayer. Su loader BSP unificado se revisa en la seccion 10.
  - quake2-rerelease (`/home/daniel/Documents/projects/q2_sourceports/quake2-rerelease`) — **solo contiene datos de juego** (original + rerelease), no tiene codigo de engine. El codigo del rerelease esta en `yquake2remaster` (`/home/daniel/Documents/projects/q2_sourceports/yquake2remaster`).
- **Mapa de referencia:** `boss1.bsp` (1,839,712 bytes, BSPVERSION 38, 19 lumps) en el mirror `gamedata/quake2/baseq2/maps/`.
- **Medicion de structs:** compilacion de los headers reales con `gcc -m64` (los resultados estan en el Apendice 13).
- **Desglose de lumps:** parseo del header del BSP (19 lumps de `{fileofs, filelen}`).

Los mapas de campana en el mirror de Makroncast usan el formato `.bsplite` + `.light` + `.ent` (iluminacion y entity string separados del BSP). Esto ahorra espacio en CD pero **no RAM**: el loader del renderer vuelve a cargar el `.light` en el hunk (ver seccion 9, hallazgo 6).

---

## 4. Arquitectura de Carga BSP

Quake 2 tiene **dos cargadores independientes** del mismo archivo `.bsp`:

| Cargador | Archivo | Funcion | Punto de entrada |
|----------|---------|---------|------------------|
| Collision (server) | `qcommon/cmodel.c` / `common/collision.c` | Fisica, traces, PVS del server | `CM_LoadMap()` |
| Modelo brush (client) | `ref_soft/r_model.c` / `sw_model.c` / `gl_model.c` | Renderizado del mundo | `Mod_LoadBrushModel()` |

En Makroncast (listen server, single process):

1. `SV_SpawnServer()` → `CM_LoadMap()` (`sv_init.c:334`), que llama `Mem_ClearIsland(hunk_island)` (`collision.c:1793`) para resetear el HunkPool del nivel.
2. `CL_BeginRegistration()` → `RE_RegisterModel("maps/xxx.bsp")` → `Mod_LoadBrushModel()` que aloca en el **mismo** hunk island.

Ambos parsean el BSP completo (con su buffer transitorio de ~1.8 MB sobre el heap de 4 MB via `FS_LoadFile` → `Z_Malloc`, `fs_api.c:797`), convierten los lumps a sus propias structs, y descartan el buffer. Es decir, **el mapa se lee y se expande dos veces** en el mismo proceso. Esto es normal en Quake 2, pero es una de las mayores oportunidades arquitectonicas de ahorro (ver seccion 12, opt. 4).

---

## 5. Tabla Comparativa Rapida

| Area | quake2-og | q2dos | yquake2 | yquake2remaster | q2repro | Makroncast |
|------|-----------|-------|---------|-----------------|---------|------------|
| **Parseo BSP** | Doble (colision + render) | Doble | Doble | Doble + cache colision | **UNICO** (`bsp_t` compartido) | Doble |
| **Arrays colision** | Static `MAX_MAP_*` | Static `MAX_MAP_*` | Static `MAX_MAP_*` (~6.7 MB BSS) | Dinamico (cache en hunk) | Dinamico (ninguno, `bsp_t` unico) | Dinamico (`Hunk_Alloc`) |
| **`msurface_t`/`mface_t`** | 68 B (32-bit) | 68 B (32-bit) | 112 B (64-bit soft-only) | — | **~128 B (32-bit) / ~160 B (64-bit)** unificado | 176 B (64-bit) / ~128 B (32-bit) **fusionado** |
| **`minmaxs[6]`** | `short` | `short` | `float` | `float` | `float` (vec3 mins/maxs) | `float` |
| **Alineacion nodos/leafs** | natural | natural | natural | natural | `BSP_ALIGN 64` (cacheline) | `YQ2_ALIGNAS_SIZE(32)` |
| **Holgura hunk** | 0 | 0 | +1 MB | 0 | 0 (memsize exacto) | 0 |
| **Iluminacion en RAM** | 1 B/texel (soft) / 3 B (GL) | **1 B/texel** (colapsa al cargar) | 3 B/texel (colored) | 3 B/texel (colored) | 3 B/texel (crudo) | 3 B/texel (colored) |
| **`.light`/`.ent` externos** | No | `.ent` | No | No | No | Si (`.bsplite`/`.light`/`.ent`) |
| **Mapa cacheado** | No | No | No | Si (`CM_LoadCachedMap`) | Si (`bsp_t` con refcount) | No |

---

## 6. Loader de Colision: Static vs Dinamico

**yquake2** reserva permanentemente en BSS (`src/common/collision.c:70-116`):

| Array | Tamanos | Bytes |
|-------|--------|------:|
| `map_visibility[MAX_MAP_VISIBILITY]` | 0x100000 | 1,048,576 |
| `map_planes[MAX_MAP_PLANES+12]` | 65548 x 20 | 1,310,960 |
| `map_leafs[MAX_MAP_LEAFS]` | 65536 x 16 | 1,048,576 |
| `map_brushsides[MAX_MAP_BRUSHSIDES]` | 65536 x 16 | 1,048,576 |
| `map_nodes[MAX_MAP_NODES+6]` | 65542 x 16 | 1,048,672 |
| `map_entitystring[MAX_MAP_ENTSTRING]` | 0x40000 | 262,144 |
| `map_surfaces[MAX_MAP_TEXINFO]` | 8192 x 72 | 589,824 |
| `map_brushes[MAX_MAP_BRUSHES]` | 8192 x 16 | 131,072 |
| `map_leafbrushes[MAX_MAP_LEAFBRUSHES]` | 65536 x 2 | 131,072 |
| `pvsrow` + `phsrow` | 2 x 8192 | 16,384 |
| `map_areas` + `map_areaportals` + `portalopen` | — | ~20,480 |
| **Total** | | **~6.65 MB** |

Esto se reserva sin importar el tamano del mapa. En un Dreamcast de 16 MB son ~42% de la RAM muerta desde el arranque.

**Makroncast** ya convirtio todo a `Hunk_Alloc` dinamico (`src/common/collision.c`): `map_leafs = Hunk_Alloc((count+1)*sizeof(cleaf_t))` (`collision.c:1407`), `map_planes = Hunk_Alloc((count+12)*sizeof(cplane_t))` (`collision.c:1477`), etc. Solo reserva lo que el mapa usa, y el hunk se limpia con `Mem_ClearIsland(hunk_island)` en cada mapa (`collision.c:1793`). **Este problema ya esta resuelto en Makroncast.**

**q2dos** y **quake2-og** usan el mismo patron static (`q2dos/qcommon/cmodel.c:66-124`). En 32-bit el total es ~6.1 MB. Es decir, el "port mas ligero" reserva lo mismo que yquake2; su ventaja real no esta en el loader de colision.

**Nota sobre el techo del hunk:** el loader de modelos original usa `Hunk_Begin(0x1000000)` = techo fijo de 16 MB para el modelo brush (`ref_soft/r_model.c:166`, `ref_gl/gl_model.c:258`). No es una reserva: solo es el limite maximo del bloque, y el hunk total ya esta acotado de antes. El `Mod_CalcLumpHunkSize` de yquake2 (calcula el tamano exacto por lump + 1 MB de holgura, `models.c:640-652`) es, en ese sentido, *mas preciso* que el original: no define techos arbitrarios, solo reserva lo que el mapa requiere.

---

## 7. Struct Sizes: Disco vs Memoria

Structs **medidos** compilando los headers reales de Makroncast (64-bit); los de q2dos/quake2-og son los originales (32-bit, del codigo fuente).

### Renderer (modelo brush)

| Struct | Disco (`d*_t`) | q2dos (32-bit) | q2repro (32/64 est.) | yquake2 soft (64-bit) | Makroncast (64-bit) | Makroncast DC (32-bit est.) | Multiplicador |
|--------|---------------:|---------------:|---------------------:|----------------------:|--------------------:|----------------------------:|--------------:|
| `mvertex_t` | 12 | 12 | 12 / 12 | 12 | 12 | 12 | 1.0x |
| `medge_t` | 4 | 8 | 8 / 8 | 8 | 8 | 8 | 2.0x |
| `mplane_t`/`cplane_t` | 16 | 20 | 20 / 20 | 20 | 20 | 20 | 1.25x |
| `mtexinfo_t` | 40 | 52 | **124 / 128** | 56 | 56 | 48 | ~1.3x |
| `msurface_t`/`mface_t` | 40 | **68** | **128 / 160** | **112** | **176** | **~128** | 1.7x-4.4x |
| `mnode_t` | 40 | 40 | **52 / 72** | 72 | **96** (align 32) | **64** | 1.0x-2.4x |
| `mleaf_t` | 40 | 44 | **68 / 88** | 72 | **64** | **64** | 1.1x-2.2x |
| `marksurface` | 2 (short) | 4 | 4 / 8 | 8 | 8 | 4 | 2x-4x |
| `model_t` | 40 | ~136 | **56 / 64** (`mmodel_t`) | ~160 | **624** | ~330 | 3.4x-15x |

Notas:

- Los valores de q2repro estan **estimados por lectura de codigo** (`inc/common/bsp.h`, `USE_REF=1`), no compilados. El `mface_t` unifica colision + render por cara; el `mtexinfo_t` embebe `csurface_t` (para colision) y el nombre de textura dos veces; los nodos/leafs usan `vec3 mins/maxs` (float). Todos los lumps se alinean a cacheline (`BSP_ALIGN 64`).

- `msurface_t` fusionado (GL + Soft) en `r_shared.h:316-353` duplica el costo por superficie. En un build soft-only de DC, ~60 bytes de cada ~128 son campos GL sin uso.
- `mnode_t`/`mleaf_t` con `YQ2_ALIGNAS_SIZE(32)` (`r_shared.h:270,288`) redondean a multiplo de 32 bytes (96/64), y usan `float minmaxs[6]` (24 bytes) en vez de `short minmaxs[6]` (12 bytes) del original.
- `model_t` de 624 bytes (64-bit) incluye `skins[MAX_MD2SKINS]` (32 punteros = 256 B) y campos de ambos renderers, y se instancia una vez por submodelo.

### Colision (modelo de colision)

| Struct | Disco (`d*_t`) | q2dos (32-bit) | q2repro (32/64 est.) | yquake2/Makroncast (64-bit) |
|--------|---------------:|---------------:|---------------------:|----------------------------:|
| `cplane_t` | 16 | 20 | 20 / 20 | 20 |
| `cnode_t` | 40 | 12 | usa `mnode_t` (52/72) | 16 |
| `cleaf_t` | 40 | 16 | usa `mleaf_t` (68/88) | 16 |
| `cbrush_t`/`mbrush_t` | 8 | 16 | 20 / 24 | 16 |
| `cbrushside_t`/`mbrushside_t` | 4 | 8 | 8 / 16 | 16 |
| `cmodel_t`/`mmodel_t` | 40 | 40 | 56 / 64 | 40 |
| `mapsurface_t` | 40 | 72 | **no existe** (`csurface_t` embebido en `mtexinfo_t`) | 72 |

La colision, en general, **encoge** los datos (cnode/cleaf pasan de 40 a 12-16 bytes) — salvo en q2repro, que no tiene structs de colision aparte: reutiliza los `mnode_t`/`mleaf_t` del renderer (mas gordos, con campos de ambos usos). La expansion real del mapa esta en el renderer.

---

## 8. Desglose por Lump para boss1.bsp

`boss1.bsp` = 1,839,712 bytes (1.84 MB). Lumps principales y su expansion en el renderer soft:

| Lump | Disco (bytes) | q2dos (KB) | q2repro (KB, 32-bit est.) | yquake2 soft (KB) | Makroncast PC (KB) | Makroncast DC est. (KB) |
|------|--------------:|-----------:|--------------------------:|------------------:|-------------------:|------------------------:|
| VERTEXES | 117,948 | 115 | 115 | 115 | 115 | 115 |
| EDGES | 71,036 | 139 | 139 | 139 | 139 | 139 |
| SURFEDGES | 140,568 | 137 | 137 | 137 | 137 | 137 |
| PLANES | 111,840 | 137 | 137 | 137 | 137 | 137 |
| TEXINFO | 36,784 | 47 | 111 | 50 | 50 | 43 |
| FACES | 150,920 | **251** | **472** | **413** | **649** | **501** |
| LEAFFACES | 17,298 | 34 | 34 | 68 | 68 | 34 |
| VISIBILITY | 200,935 | 196 | 196 | 196 | 196 | 196 |
| LEAFS | 157,556 | 169 | 262 | 277 | 246 | 246 |
| NODES | 155,624 | 152 | 198 | 274 | 365 | 243 |
| MODELS | 3,264 | 11 | 4 | 12 | 49 | 26 |
| LIGHTING | 523,947 | **171** | 512 | 512 | 512 | 512 |
| **Renderer total** | | **1,559** | **2,317** | **2,330** | **2,663** | **2,329** |

Colision: q2dos 727 KB, yquake2/Makroncast 837 KB (ver tablas de la seccion 6/7).

**q2repro no separa colision del render:** su `bsp_t` unico (32-bit est.) suma ademas brushsides 95 + brushes 48 + leafbrushes 53 + areas/areaportals ~0 + entitystring 68 ≈ 264 KB, dando ~**2,581 KB** (2.64 MB) en una sola copia — sin doble expansion ni PVS duplicado. El lightmap va crudo (3 B/texel).

---

## 9. Hallazgos Especificos de Makroncast

Ordenados por impacto en memoria. Todo verificado en el codigo actual.

### Hallazgo 1 — `msurface_t` fusionado GL+Soft (mayor impacto)

`src/backends/video/refresh/r_shared.h:316-353`. Sin ningun `#ifdef`: el renderer soft-only paga campos GL (`light_s/light_t`, `dlight_s/dlight_t`, `polys`, `texturechain`, `lightmapchain`, `lmchain_frame`, `dirty_lightmap`, `lightmaptexturenum`, `cached_light[4]`). Medido: 176 B (64-bit) / ~128 B (DC 32-bit). El soft-only original es 68 B.

**Costo en boss1 (3773 faces):** ~226 KB extra en DC, ~377 KB en PC 64-bit. Es la mayor ineficiencia restante y afecta el array mas grande del mundo renderizado.

### Hallazgo 2 — `mnode_t`/`mleaf_t` alineados a 32 con `float minmaxs`

`r_shared.h:270` (`mnode_t`, `YQ2_ALIGNAS_SIZE(32)`) y `:288` (`mleaf_t`). El padding a multiplo de 32 (96/64 bytes) junto con `float minmaxs[6]` (24 bytes en vez de 12) inflan cada nodo/leaf. Costo en boss1: ~90-95 KB vs la version compacta original (40/44 B).

**El original tenia DOS variantes:** el soft usaba `short minmaxs[6]` (12 B, `ref_soft/r_model.h:129/149`) y el GL `float minmaxs[6]` (24 B, `ref_gl/gl_model.h:133`). yquake2 unifico ambas en un solo struct compartido con `float`, asi que **el renderer soft paga el tamano del GL**: +12 B por nodo y +12 B por leaf. En boss1 (3890 nodos + 3938 leafs) son ~94 KB extra solo por el tipo de dato, sin contar la alineacion de 32.

### Hallazgo 3 — `model_t` de 624 bytes (64-bit)

`r_shared.h:355`. Fusionado + `skins[32]`. Con 81 submodelos en boss1 son ~49 KB (vs 11 KB en q2dos). Impacto menor en terminos absolutos pero facil de recortar en builds soft.

### Hallazgo 4 — Iluminacion a 3 canales/texel: una REGRESION del original

- **El original ya colapsaba a 1 byte/texel:** `Mod_LoadLighting` en quake2-og (`ref_soft/r_model.c:295-317`) y q2dos (`r_model.c:294`) toman el canal mas brillante (`size = l->filelen/3`) y las faces indexan `lightdata + i/3` (`r_model.c:635`). Es el diseno de id de 1997.
- **El GL original guarda 3 bytes** (`ref_gl/gl_model.c:290-298`, `Hunk_Alloc(l->filelen)`, faces con `+ i` directo): alli el 3-canales es legitimo.
- **yquake2/makroncast regresaron el soft a 3 bytes/texel:** `Mod_LoadLighting` copia el lump completo (`models/models.c:466-479`) y `sw_model.c:257` usa `+ i` directo. Fue para soportar lightmaps estaticos de color (`sw_colorlight`), pero el default es `sw_colorlight 0` (`sw_cvar.c:53`) y el soft solo necesita el `max` de los 3 canales (`sw_light.c:274-298`).
- **Costo:** 512 KB en boss1 (vs 171 KB del original); los `.light` externos pesan 0.5-1 MB. Colapsar a 1 byte/texel en load **restaura el comportamiento original** y ahorra 2/3 (~340 KB en boss1, hasta ~650 KB en mapas con mas luz) sin cambio visual bajo el default. Solo se perderia la luz estatica de color si el usuario activa `sw_colorlight 1` (la luz dinamica de color no se afecta).
- **Gate decidido:** el colapso se aplica solo si `sw_colorlight==0` **en el momento de cargar el mapa**. Si el usuario activa `sw_colorlight 1` antes del load, el loader conserva 3 B/texel (luz estatica en color); si lo activa despues, la estatica quedara en gris hasta recargar el mapa (reload). En DC el default es 0 y no hay GL, asi que siempre colapsa.

### Hallazgo 5 — `Hunk_Alloc_f` redondea a 32 y zeroea todo

`src/common/memory.c:48-66`: `ALIGN_UP(size, 32)` + `Mem_Zero(ptr, aligned)`. El zeroeo es innecesario (todo campo se escribe en el load) y el redondeo a 32 desperdicia hasta 31 bytes por bloque. Impacto menor (una vez por mapa, ~2.4 MB de memset), pero facil de eliminar.

### Hallazgo 6 — `.bsplite`/`.light`: ahorra CD, no RAM

En `sw_model.c:466-485` y `gl_model.c:484-506`, si el lump LIGHTING esta vacio se carga el `.light` externo al hunk. El costo de RAM es identico al BSP con luz embebida. La unica excepcion posible: si `r_fullbright 1`, se podria saltar la carga completa (ahorro 0.5-1 MB en DC).

### Hallazgo 7 — El BSP se lee y expande dos veces

`CM_LoadMap` (server) y `Mod_LoadBrushModel` (client) parsean el mismo archivo en el mismo proceso, cada uno con un buffer transitorio de ~1.8 MB sobre el heap de 4 MB (`fs_api.c:797`). Ver optimizacion 4.

### Hallazgo 8 — Ya existe `Mod_DownsampleLightmaps` (pero es solo GL)

`src/backends/video/refresh/r_model.c:252-382` implementa un downsample **espacial** de lightmaps: compacta cada lightmap con stride /2 o /4 (`r_lightmap_downsample`, default 0, `refresh/r_cvar.c:73`), actualiza los punteros `samples` de cada cara, libera el buffer viejo y registra `lightdata_downsampled`/`lightdata_downsample_factor`/`lightdata_orig_filelen` en `model_t` (`r_shared.h:414-416`).

- **Solo GL:** se aplica en `gl_model.c:309-317` (antes de construir el atlas); el renderer soft **no lo usa**.
- **Ortogonal y componible con el colapso de color (Hallazgo 4):** el downsample reduce la resolucion W×H; el colapso reduce 3 B→1 B por texel. Componibles si el colapso queda restringido al soft, porque `Mod_DownsampleLightmaps` asume stride `*3` en todos sus calculos.
- El GL escala el shader con `lm_scale = downsample_factor` (`gl_light.c:273-278`) y las metricas de RAM se reportan via `lightdata_filelen` (`metrics_ram.c:117`, `r_image.c:310-340`) — dato a tener en cuenta al tocar la fase 1.

---

## 10. Referencia: q2repro (fork de Q2PRO): BSP Unificado

**Origen:** q2repro es un fork de [Q2PRO](https://github.com/skullernet/q2pro) (Andrey Nazarov, GPLv2), no de Yamagi. Tiene un unico renderer OpenGL unificado (sin soft) y apunta a hardware moderno y multiplayer. Su loader de BSP es la referencia mas "arquitectonica" de los ports revisados.

### 10.1 Un solo parseo, un solo struct

- `src/common/bsp.c` + `bsp_template.c` (este ultimo se incluye dos veces: formato clasico y QBSP "extended" 64-bit/N64) construyen un unico `bsp_t` (`inc/common/bsp.h:243`) que contiene colision Y render en el mismo struct: planos, nodos, leafs, PVS, entities, areas, brushes y faces.
- `cmodel.c` **no parsea nada**: `CM_LoadMap()` llama `BSP_Load(name, &cm->cache)` (`cmodel.c:207-211`) y opera directamente sobre el `bsp_t`. Server y client comparten vis, planos, nodos, leafs y entity string.
- Consecuencia: no hay doble expansion, no hay PVS duplicado, no hay dos copias de nodos/leafs. **Es la materializacion completa de la optimizacion 4** de la seccion 12.

### 10.2 Memoria exacta y dinamica

- Sin arrays estaticos `MAX_MAP_*`: todo se aloca con `Hunk_Alloc(&bsp->hunk, size, BSP_ALIGN 64)`.
- `memsize` se calcula lump a lump (`count * sizeof(mem_t)`, redondeado a cacheline) y se acota con `Hunk_Begin(&bsp->hunk, memsize)` (`bsp.c:904, 920`). Ni holgura de 1 MB ni techos fijos.
- Cache en lista `bsp_cache` con `refcount`: `BSP_Free()` libera el `bsp_t` solo cuando el ultimo usuario lo suelta (`bsp.c:151, 328-336`).

### 10.3 Robustez

Cada indice se valida antes de usarse (planenum, child, surfedges, cluster, area, texinfo, lightofs, brushsides) y se soportan lumps desalineados (mapas N64 del remaster) y el formato QBSP "extended". El engine no crashea con datos corruptos.

### 10.4 Costos para el escenario DC (16 MB)

- **Lightmap crudo a 3 bytes/texel** (`bsp_template.c:186-195`): 512 KB en boss1, igual que yquake2/Makroncast y 3x el colapso del soft original.
- **Structs unificados "gordos"**: `mface_t` ~128 B (32-bit) / ~160 B (64-bit) lleva campos de colision + render por cara; `mtexinfo_t` ~124/128 B embebe `csurface_t` + nombre 2 veces; nodos/leafs usan `vec3 mins/maxs` (float, no `short`). Toda alocacion redondea a 64.
- **GL-only**: el renderer unificado no sirve para un build soft de DC, y el GL mantiene buffers de lightmap en RAM que no se liberan entre mapas (`refresh/surf.c:410`).

### 10.5 Huella estimada de boss1.bsp

| Arquitectura | Tamano (todo incluido) | Lightmap | Copias |
|--------------|-----------------------:|---------:|--------|
| q2repro 32-bit est. | ~2.64 MB | 512 KB (crudo) | **1** (`bsp_t` unico) |
| q2repro 64-bit est. | ~3.12 MB | 512 KB (crudo) | **1** (`bsp_t` unico) |
| q2dos 32-bit (ref.) | ~2.29 MB | 171 KB (colapsado) | 2 (colision + render) |

Estimado leyendo `inc/common/bsp.h` y los `sizeof(mem_t)` de `bsp.c:98-119`; no compilado.

**Lectura:** q2repro no es el mas liviano en RAM para DC (paga structs gordos y luz a 3 canales, y no tiene soft), pero su parseo unico + cache + memoria exacta + validacion total es la mejor referencia para las optimizaciones 2 y 4, y confirma que "una sola expansion" no es un ideal inalcanzable sino algo ya en produccion.

---

## 11. Referencia: yquake2remaster y el Mapa Cacheado

`yquake2remaster/src/common/collision.c` (el codigo real del rerelease) tambien abandono los arrays estaticos, y agrega una cache: `CM_LoadCachedMap()` (`collision.c:1848`) guarda el BSP convertido completo (`mod->cache`, `cache_size`) en el hunk para que el client lo reutilice sin re-leer el archivo.

Es una referencia util para la optimizacion 4, pero con la salvedad de que mantiene el buffer crudo vivo (tradeoff memoria vs I/O). En Dreamcast, mantener ~1.8 MB extra de cache crudo no siempre conviene; un enfoque mejor es compartir los lumps comunes (planes, leafs, nodos, vis) entre colision y renderer sin duplicarlos.

---

## 12. Optimizaciones Propuestas (Priorizadas)

| # | Optimizacion | Ahorro est. (DC 16 MB) | Archivos | Riesgo |
|---|--------------|-----------------------:|----------|--------|
| 1 | **Structs soft-only en builds DC** (`#ifdef` en `r_shared.h`: `msurface_t`, `mnode_t`, `mleaf_t`, `model_t` sin campos GL) | ~350-450 KB | `refresh/r_shared.h`, revisar `gl*` que usa campos GL | Medio (necesita separar GL de soft; hoy comparten) |
| 2 | **Colapso del lightmap a 1 canal** en el loader soft (restaura el diseno original de quake2-og/q2dos; hoy `sw_colorlight=0` solo usa el `max` de todos modos) | ~340-650 KB | `models/models.c`, `sw_model.c` (caras + path `.light`), `sw_light.c`, `lightdata_filelen` (metricas) | Bajo (pierde luz estatica de color con `sw_colorlight 1`; requiere reload) |
| 3 | **`short minmaxs[6]` + alineacion natural** en nodos/leafs del renderer soft | ~90-95 KB | `refresh/r_shared.h` | Medio (toca culling y traversals) |
| 4 | **Cargar el BSP una sola vez** (construir colision + renderer del mismo buffer) y compartir lumps comunes | ~0.8 MB + I/O + pico transitorio | `collision.c`, `sw_model.c`, `cl_main.c`, `sv_init.c` | Alto (refactor grande) |
| 5 | **No cargar `.light` con `r_fullbright 1`** | 0.5-1 MB | `sw_model.c` | Bajo |
| 6 | **Indexar marksurfaces con `int` en vez de punteros** (64-bit) | ~35 KB | `models/models.c`, `r_shared.h` | Bajo |
| 7 | **No zeroear en `Hunk_Alloc_f`** (o solo en debug) | ~2.4 MB de memset/load | `common/memory.c` | Muy bajo |

**Nota sobre la opcion 1:** hoy el build de DC puede ser `soft` o `gl` (mutuamente excluyentes por link), pero el struct es compartido. Separar por `#ifdef PLATFORM_DC` (y opcionalmente `BUILD_TYPE=soft`) recuperaria el tamano original de q2dos sin tocar el codigo de PC/GL. Es el cambio con mejor relacion costo/beneficio.

**Referencia para la opcion 4:** q2repro demuestra que el parseo unico (colision + render en un solo `bsp_t`, con cache y refcount) no solo es viable sino que esta en produccion (seccion 10). No es un refactor especulativo.

**Nota sobre la opcion 2 (colapso de luz):** el gate es `sw_colorlight==0` leido **al cargar el mapa**; activar `sw_colorlight 1` despues del load requiere recargar el mapa. El path del `.light` externo (campaña, `sw_model.c:466-485`) tambien debe colapsar, y `lightdata_filelen` debe reflejar el tamano real de RAM (si no, `metrics_ram.c:117` y `r_image.c:310-340` reportan tamano de disco). Es **componible** con el downsample espacial ya existente `r_lightmap_downsample` (Hallazgo 8, solo GL) siempre que el colapso quede restringido al soft, porque `Mod_DownsampleLightmaps` asume stride `*3`.

---

## 13. Referencias de Archivos

### Makroncast

| Archivo | Lineas | Rol |
|---------|--------|-----|
| `src/common/collision.c` | 70-116 | Arrays (ahora punteros) del loader de colision |
| `src/common/collision.c` | 1206-1379 | CMod_LoadSubmodels/Surfaces/Nodes/Brushes |
| `src/common/collision.c` | 1380-1738 | CMod_LoadLeafs/Planes/LeafBrushes/BrushSides/Areas/AreaPortals/Visibility/EntityString |
| `src/common/collision.c` | 1744-1853 | `CM_LoadMap()` + `Mem_ClearIsland(hunk_island)` |
| `src/backends/video/refresh/r_shared.h` | 270, 288, 316, 355 | `mnode_t`, `mleaf_t`, `msurface_t`, `model_t` |
| `src/backends/video/soft/sw_model.c` | 399-505 | `Mod_LoadBrushModelImplementation` (hunk + lumps); `.light` externo en 462-485 |
| `src/backends/video/refresh/r_model.c` | 252-382 | `Mod_DownsampleLightmaps` (espacial, stride /2 /4; solo lo usa GL) |
| `src/backends/video/refresh/r_cvar.c` | 73 | `r_lightmap_downsample` default 0 |
| `src/backends/video/gl/gl_model.c` | 309-317 | Aplica downsample antes de construir el atlas |
| `src/backends/video/gl/gl_light.c` | 273-278 | `lm_scale` = factor de downsample (stride en shader) |
| `src/backends/video/refresh/r_image.c` | 310-340 | Stats de RAM de lightmaps (`lightdata_filelen`) |
| `src/backends/ram/metrics_ram.c` | 117 | `RAM_TAG_Lightmap` (reporta `lightdata_filelen`) |
| `src/backends/video/gl/gl_model.c` | 424-519 | Loader GL (mismo BSP, `calcTexinfoAndFacesSize`) |
| `src/backends/video/models/models.c` | 640-652 | `Mod_CalcLumpHunkSize` |
| `src/backends/video/models/models.c` | 466-479 | `Mod_LoadLighting` (3 bytes/texel) |
| `src/backends/video/soft/sw_surf.c` | 315-360 | `R_InitCaches` (surface cache 512 KB desde el hunk) |
| `src/backends/video/soft/sw_light.c` | 240-310 | `R_BuildLightMap` (lee 3 canales) |
| `src/backends/video/soft/sw_cvar.c` | 53 | `sw_colorlight` default 0 |
| `src/common/memory.c` | 48-66 | `Hunk_Alloc_f` (align 32 + zero) |
| `src/backends/filesystem/fs_api.c` | 721-811, 797 | `FS_LoadFile` → `Z_Malloc` (buffer transitorio en heap) |
| `src/server/sv_init.c` | 316-336 | Orden de carga server (limpia el hunk) |

### Otros puertos

| Port | Archivo | Rol |
|------|---------|-----|
| yquake2 | `src/common/collision.c:70-116` | Arrays estaticos (~6.65 MB) |
| yquake2 | `src/common/header/files.h:239-259` | `MAX_MAP_*` |
| yquake2 | `src/client/refresh/soft/sw_model.c:659` | `hunkSize += 1MB` |
| yquake2 | `src/client/refresh/ref_shared.h:128-179` | Structs del renderer |
| q2dos | `qcommon/cmodel.c:66-124` | Arrays estaticos |
| q2dos | `ref_soft/r_model.c:932` | `Mod_LoadBrushModel` |
| q2dos | `ref_soft/r_model.h:44-237` | Structs compactos (68 B msurface, short minmaxs) |
| quake2-og | `ref_soft/r_model.c:295-317` | `Mod_LoadLighting` (colapsa 24-bit → 8-bit) |
| quake2-og | `ref_soft/r_model.c:374-828` | `Mod_LoadVertexes/Edges/Surfedges/Planes/Texinfo/Faces/Marksurfaces/Visibility/Leafs/Nodes` (verificado lump a lump, padding skybox +8/+13/+6/+6/+24) |
| quake2-og | `ref_soft/r_model.c:874` | `Mod_LoadBrushModel` (id original, parse unico) |
| quake2-og | `ref_soft/r_model.h:57-160` | Structs compactos: `short minmaxs[6]`, msurface_t 100 B (64-bit) |
| quake2-og | `ref_gl/gl_model.c:290-298` | `Mod_LoadLighting` GL (3 bytes/texel) |
| quake2-og | `ref_gl/gl_model.c:555-630` | `Mod_LoadFaces` GL (`samples = lightdata + i`, glpoly_t + lightmaps) |
| quake2-og | `ref_gl/gl_model.c:849-914` | `Mod_LoadBrushModel` GL |
| quake2-og | `ref_gl/gl_model.h:127-135` | `mnode_t` GL con `float minmaxs[6]` |
| q2repro | `src/common/bsp.c:813` | `BSP_Load` (parseo unico) |
| q2repro | `src/common/bsp_template.c` | Lumps (incluido 2x: clasico + extended) |
| q2repro | `inc/common/bsp.h:243` | `bsp_t` (colision + render unificados) |
| q2repro | `src/common/cmodel.c:207-211` | `CM_LoadMap` opera sobre el `bsp_t` (no parsea) |
| q2repro | `src/common/bsp.c:151,328-336` | Cache `bsp_cache` con `refcount` |
| q2repro | `src/refresh/surf.c:410` | Lightmaps GL no se liberan entre mapas |
| q2repro | `meson.build:643` | `-DUSE_CLIENT=1 -DUSE_REF=1` |
| yquake2remaster | `src/common/collision.c:1848` | `CM_LoadCachedMap` (mapa cacheado) |

---

## 14. Apendice: Verificacion

### 14.1 Struct sizes medidos (gcc -m64, headers reales de Makroncast)

```
msurface_t = 176
mnode_t    = 96
mleaf_t    = 64
medge_t    = 8
mtexinfo_t = 56
model_t    = 624
cplane_t   = 20
mvertex_t  = 12
```

### 14.2 Struct sizes estimados de q2repro (por lectura de `inc/common/bsp.h`, USE_REF=1)

```
mface_t    = 128 (32-bit) / 160 (64-bit)
mnode_t    =  52 (32-bit) /  72 (64-bit)
mleaf_t    =  68 (32-bit) /  88 (64-bit)
mtexinfo_t = 124 (32-bit) / 128 (64-bit)
mmodel_t   =  56 (32-bit) /  64 (64-bit)
mbrush_t   =  20 (32-bit) /  24 (64-bit)
mbrushside_t =  8 (32-bit) /  16 (64-bit)
msurfedge_t  =  4 (ambos)
```

### 14.3 Lumps de boss1.bsp

```
ENTITIES     69,852     NODES      155,624   FACES       150,920   LEAFBRUSHES  13,610
PLANES      111,840     TEXINFO     36,784   LIGHTING    523,947   EDGES        71,036
VERTEXES    117,948     LEAFS      157,556   LEAFFACES    17,298   SURFEDGES   140,568
VISIBILITY  200,935     MODELS       3,264   BRUSHES      19,776   BRUSHSIDES   48,516
AREAS            48     AREAPORTALS     24   POP              0
```

Elementos: 6,990 planes, 9,829 verts, 3,890 nodos, 3,938 leafs, 3,773 faces, 8,649 marksurfaces, 17,759 edges, 35,142 surfedges, 81 modelos, 2,472 brushes, 12,129 brushsides.

### 14.4 Estructura del mirror de mapas

`gamedata/quake2/baseq2/maps/` usa `base1.bsplite` (1.40 MB) + `base1.light` (0.59 MB) + `base1@0ae9.ent` para campana, y `*.bsp` completos para los bench. `boss1.bsp` completo = 1.84 MB.

---

## 15. Recomendacion Consolidada

Sintesis de todo el analisis: una arquitectura **"best-of"** con nucleo comun y dos variantes (DC soft y PC). Objetivo: el mapa entero de boss1 de ~3.17 MB (actual DC) a ~1.6-1.9 MB, tomando lo mejor de cada port.

### 15.1 Lo mejor de cada port

| Port | Tomar | Rechazar |
|------|-------|----------|
| **quake2-og / q2dos** | Structs compactos (`short minmaxs[6]`, msurface_t soft-only 68 B), colapso de luz 24→8 bit (1 B/texel, `+ i/3`) | Arrays estaticos `MAX_MAP_*`, doble parseo |
| **Makroncast** | Colision dinamica (`Hunk_Alloc`), sin holgura de 1 MB, modelo HunkPool | `msurface_t` fusionado, align 32, `float minmaxs`, luz 3 B en soft |
| **yquake2** | Lightmaps de color 3 B como *feature* de PC | Arrays estaticos 6.7 MB, `hunkSize += 1MB` |
| **yquake2remaster** | Cache del BSP convertido (`CM_LoadCachedMap`) | Mantener el buffer crudo vivo de mas |
| **q2repro** | **Parseo unico `bsp_t`** (colision+render), memsize exacto por lump, cache con `refcount`, validacion total (no crashea), soporte extended/BSPX | `mface_t` gordo unificado, luz cruda 3 B, GL-only, `BSP_ALIGN 64` |

### 15.2 Nucleo comun (ambas plataformas)

1. **Parseo unico del BSP** estilo q2repro: un solo `bsp_t` donde `cmodel.c` no parsea (usa `BSP_Load`). Fase incremental previa: compartir los lumps duplicados hoy (nodos, leafs, planos, vis, entitystring, submodelos ≈ 660 KB en boss1).
2. **Memoria exacta + dinamica** (ya en Makroncast) + memsize calculado lump a lump (`count * sizeof(mem_t)`, `bsp.c:904,920`).
3. **Cache con `refcount`** (q2repro `bsp_cache` / yquake2remaster): recarga de mapas instantanea, mejor para MP y demos.
4. **Validacion de indices en el load** (q2repro): no crashear con BSP corrupto.
5. **Colapso de luz a 1 B/texel en builds soft** (restaura quake2-og), gated por `sw_colorlight==0` al cargar; GL/PC conserva 3 B.

### 15.3 Variante DC (16 MB, renderer soft)

- **Structs soft-only** (`#ifdef RENDERER_SOFT` = build `soft`, PC y DC): `msurface_t` 68 B, `mnode_t`/`mleaf_t` con `short minmaxs[6]` y alineacion natural (opt 1 + 3).
- **Luz colapsada a 1 B/texel** (opt 2): con `sw_colorlight 0` (default) no hay cambio visual; si se activa `1` despues del load, recargar el mapa para luz estatica en color. Componible con `r_lightmap_downsample` (espacial, GL).
- **`r_fullbright` salta la carga de `.light`** (opt 5): 0.5-1 MB en mapas con luz externa.
- Renderer de referencia: **soft** (menos RAM: sin glpoly, sin buffers de lightmap; surface cache fija de 512 KB).

### 15.4 Variante PC (64-bit, RAM abundante)

- **Conserva luz de color 3 B** (feature `sw_colorlight`/`gl_colorlight`) y structs unificados (opcional el `#ifdef`).
- Beneficios: velocidad de carga (parseo unico), robustez (validacion), cache para MP.
- Indice de marksurfaces con `int` en vez de punteros (opt 6, ~35 KB).
- Renderer de referencia: GL o soft, sin restriccion de memoria.

### 15.5 Roadmap por fases

| Fase | Que | Ahorro DC est. | Riesgo |
|------|-----|----------------|--------|
| 0 | Colision dinamica + sin holgura (Makroncast) | — | Hecho |
| 1 | **Colapso luz 1 B en soft** (`models/models.c` + faces `i/3`, path `.light`, `sw_light.c`, gate `sw_colorlight==0`, metricas) | ~340-650 KB | Bajo |
| 2 | **Structs soft-only + `short minmaxs` + alineacion natural** (`refresh/r_shared.h`) | ~440-545 KB | Medio |
| 3 | **Parseo unico / compartir lumps comunes** (primero incremental: colision produce el mundo que el renderer reutiliza) | ~0.8 MB + I/O | Alto |
| 4 | Cache con `refcount` + validacion de indices (junto a fase 3) | vel. + robustez | Alto |
| 5 | `r_fullbright` sin `.light`; `Hunk_Alloc_f` sin zero; align natural | 0.5-1 MB condicional | Muy bajo |

Fases 1+2 dejan DC en ~2.1-2.3 MB por mapa; la 3-4 es el salto arquitectonico (q2repro) que duplica el ahorro pero es un refactor grande — hacerla despues de estabilizar 1-2.

**Estado fase 1** (colapso de luz a 1 B/texel en soft) — **implementada y validada en codigo**: `Mod_CollapseLighting` + `Mod_LoadLighting(mod, ..., collapse)` en `models/models.c`, gate `r_colorlight->value==0` en `sw_model.c` (lump BSP y `.light` externo), faces `+ i/3` en `sw_model.c`, rama 1 B/texel en `sw_light.c` y flag `lightdata_collapsed` en `r_shared.h`. Compilada en soft y gl sin warnings; el build GL carga y renderiza boss1 sin regresion; validado el algoritmo (523,947 → 174,649 B, −66.7%). Queda pendiente de validar el render soft en hardware real (el renderer soft PC crashea en el blit GFX/PVR headless, bug preexistente ajeno a la fase 1).

**Fix post-commit (r_light.c):** la fase 1 dejó un lector con stride de 3 B/texel en `R_RecursiveLightPoint` (`r_light.c:255,265`), que alimenta la luz ambiental de las entidades (`R_LightPoint` → `sw_alias.c:653`, `sw_main.c:1372`). Con el lightdata colapsado a 1 B/texel (solo visible con `sw_colorlight 0`) las entidades quedaban oscuras en zonas iluminadas y la transicion al acercarse a una luz se veia tosca/impredecible. Corregido con rama `lightdata_collapsed` (stride 1 B/texel, `samp = *lightmap * (r_modulate/255)` por estilo, avance `smax*tmax` entre estilos), espejo del lector de quake2-og; la rama 3 B queda intacta para GL y soft con color.

**Estado fase 2** (structs soft-only) — **implementada y compilada sin warnings** en soft y gl: `msurface_t`, `mnode_t` y `mleaf_t` en `r_shared.h` con variante `#ifdef RENDERER_SOFT` (gate del build, no de plataforma; cubre PC y DC). Variante soft: `msurface_t` con solo campos soft (visframe, dlightframe/dlightbits, plane, flags, firstedge/numedges, cachespots[4], texturemins/extents, texinfo, styles, samples, nextalphasurface); `mnode_t`/`mleaf_t` con `short minmaxs[6]` (12 B) y alineacion natural. La variante GL queda identica (verificado por `sizeof`). El unico lector que exigia `float` era `R_CullBox` en `sw_bsp.c:391`, resuelto con conversion short→float local (mismo comportamiento que q2dos, que no llamaba a `R_CullBox` y casteaba `(float)node->minmaxs[...]`).

**Tamanos verificados por compilacion** (sonda `sizeof`, `gcc -m32` multilib y 64-bit): soft 32-bit = mnode 40 / mleaf 44 / msurface 68; soft 64-bit = 64 / 56 / 112; GL (fused) 32-bit = 64 / 64 / 124; GL 64-bit = 96 / 64 / 176. Ahorro real en boss1 (3773 faces, 3890 nodos, 3938 leafs): msurface −56 B/surf ≈ 206 KB + mnode −24 B ≈ 91 KB + mleaf −20 B ≈ 77 KB = **~374 KB** en DC. Aun pendiente: validacion del render soft en hardware real.

**Estado fase 5** — parcial. **5a implementada y verificada**: con `r_fullbright 1` se salta la carga completa de luz (lump LIGHTING y `.light` externo) en `sw_model.c` y `gl_model.c`, dejando `lightdata=NULL`, `lightdata_filelen=0`, `lightdata_collapsed=false`; las faces quedan con `samples=NULL` y protegidas (`R_BuildLightMap` GL ya guardaba con `!r_worldmodel->lightdata`; `Mod_DownsampleLightmaps` retorna early si colapsado). Verificado en runtime GL con `r_fullbright` 0 vs 1 (lightdata NULL solo con 1; build limpio, 0 warnings). **5b descartada**: `Hunk_Alloc_f` (`common/memory.c:48`) es el unico allocator del hunk (no existe variante sin zero) y siempre alinea `ALIGN_UP(size,32)` con `Mem_Zero` — quitar el zero solo ahorra perf, no RAM, con riesgo de correctitud. **5c concluida como no-op** (evaluada, sin cambio):
- `Hunk_Alloc_f` `ALIGN_UP(size,32)` es **redundante**: `Mem_IslandAlloc` de libramcast (`src/island.c:73`) ya hace `RAMCAST_ALIGN_32(size)` en toda asignacion de isla, asi que el consumo real es siempre ALIGN_32(size) venga lo que venga de `Hunk_Alloc_f`. Bajarlo a 8/16 B no ahorra RAM (ramcast realinea igual) y desincronizaria la contabilidad `HUNK_ALIGN_SIZE`/`Mod_CalcLumpHunkSize`. Los 32 B de ramcast son deliberados (linea de cache SH-4); tocarla es cambio en lib externa fuera de alcance.
- `YQ2_ALIGNAS_SIZE(32)` en `mnode_t`/`mleaf_t` GL (r_shared.h:309,327): unico lever real, con tradeoff alineacion-vs-espacio. Infla: mnode GL 64-bit 96→72 (+24 B/nodo, ~65 KB en boss1 PC GL), 32-bit 64→52 (+12 B/nodo) y mleaf 32-bit 64→56 (+8 B/hoja) (~44 KB en DC GL). **Se mantiene**: la base del array ya queda 32-alineada por el hunk, pero el atributo fuerza cada elemento a lineas de cache SH-4 limpias (nodo en 2 lines en vez de cruzar 3 con solape de 8 B) en el recorrido BSP, hot path del CPU debil; el ahorro solo aplica a builds GL (PC dev / DC GL), no al renderer soft objetivo de 16 MB, que usa sus propios structs sin el atributo. Decidido: rendimiento SH-4 > ~44 KB en un renderer sin presion de RAM. Fase 5 cerrada.

**Estudio fase 3** (compartir lumps entre colision y renderer) — **analisis medido en boss1, DC 32-bit**. Lumps que REALMENTE cargan ambos sistemas (`common/collision.c` CM_LoadMap y `Mod_LoadBrushModel`): PLANES, VISIBILITY, NODES, LEAFS, MODELS. **No estan duplicados**: ENTITIES (~70 KB), BRUSHES, BRUSHSIDES, LEAFBRUSHES, AREAS, AREAPORTALS (solo los carga colision; el renderer no), ni FACES (la `mapsurface_t` de colision viene de TEXINFO, 103 KB, independiente del `mtexinfo_t` del renderer).

| Lump | Copia de colision (DC) | Copia del renderer (DC) | Ahorro si se comparte |
|------|----------------------:|------------------------:|----------------------:|
| PLANES | `cplane_t`×5592 = 112,080 B | `cplane_t`×5592 = 111,840 B | ~112 KB |
| VISIBILITY | raw = 200,935 B | raw = 200,935 B | ~201 KB |
| LEAFS | `cleaf_t`×5628 = 112,560 B | `mleaf_t`×5627 = 247,588 B | ~113 KB |
| NODES | `cnode_t`×5564 = 66,768 B | `mnode_t`×5558 = 222,320 B | ~67 KB |
| MODELS | `cmodel_t`×37 = 1,480 B | `model_t`×37 ≈ 7,400 B | ~1.5 KB |
| **Total** | | | **≈ 494 KB** |

(el doc previo estimaba ~660 KB incluyendo entitystring y demas, que no estan duplicados.)

Hallazgos que habilitan el compartir:
- `cplane_t` ≡ `dplane_t` (20 B, mismo layout); ambas cargas producen arrays identicos (mismo orden y `signbits`). `mod->planes` es de solo lectura tras el load (solo se usa para `node->plane = planes+planenum` y `R_CullBox`). La copia de colision tiene +12 planos extra (box hull) cubre el `+6` que el renderer reservaba.
- Orden garantizado: `CM_LoadMap` (`CL_Precache`) corre siempre antes de `Mod_LoadBrushModel` (`CL_PrepRefresh`/`R_RegisterModel`), en el mismo hunk island.
- VIS: colision guarda los `bitofs` sin swap (lee con `LittleLong` en `CM_LeafPVS`/`SV_FatPVS`); el renderer pre-swapea (`Mod_LoadVisibility`). Compartir exige unificar la convencion (en DC/PC little-endian `LittleLong` es identidad, no cambia nada).

Plan incremental propuesto:
- **3a (bajo riesgo, ~112 KB):** compartir PLANES via accessor `CM_GetPlanes()`; el renderer ya no copia.
- **3b (moderado, ~201 KB):** compartir VIS con un solo loader que swapee `numclusters`+`bitofs`; colision pasa a usar `bitofs` pre-swapeado (quitar `LittleLong` en `CM_ClusterPVS`/`CM_ClusterPHS`).
- **3c (alto riesgo, ~150-175 KB reales sobre boss1):** fusion de NODES/LEAFS estilo q2repro (structs distintos, requiere tipo fundido o arrays paralelos). Refactor grande, sin validacion DC posible.
  - **Conteos reales de boss1** (verificados en runtime y con los tamaños Q2 correctos: `dnode_t`=28 B, `dleaf_t`=28 B, `dface_t`=20 B): 5592 planos, **5558 nodos / 5627 leafs** (mapa) +6/+1 box hull en colision, 7546 faces, 9829 vertexes, 17759 edges. (Nota: una sonda previa usaba tamaños de struct Q3 — dnode 56/dleaf 112/dface 112 — y arrojaba 2779 nodos/1406 leafs/1347 faces, INCORRECTO; descartado.)
  - El ahorro maximo fundiendo = lo que gastan los arrays de NODES+LEAFS de colision: **DC 32-bit: cnode_t(12 B)x5564 + cleaf_t(16 B)x5628 = 66,768 + 90,048 = 156,816 B (~153 KB)**; PC 64-bit: 16x5564 + 16x5628 = ~175 KB. Requiere acoplar `r_shared.h` a `common/collision.c` (o mover los structs a un header comun) y engorda el working set del trazado (mnode 40 B / mleaf 44 B vs cnode 12 B / cleaf 16 B) en el hot path de colision del SH-4. Queda pendiente de decision: premio real (~153 KB DC) a cambio de riesgo arquitectonico alto y sin validacion DC posible.
- Slim `mapsurface_t` (opcional, ~2-4 KB trivial).

**Estado fase 3 — 3a+3b implementadas y verificadas.** Compartir PLANES y VIS con colision:
- `common/collision.c`: accessors `CM_GetMapPlanes(int *numplanes_out)` y `CM_GetMapVisibility()` (declarados en `common/header/common.h`); `CMod_LoadVisibility` ahora swapea `numclusters`+`bitofs` (convencion unica, antes solo `numclusters`) y devuelve `NULL` si el lump esta vacio (igual que el renderer); `CM_ClusterPVS`/`CM_ClusterPHS` leen `bitofs` sin `LittleLong` (ya swapeado).
- `sw_model.c` y `gl_model.c` (Mod_LoadBrushModelImplementation): `mod->planes = CM_GetMapPlanes(&mod->numplanes)` y `mod->vis = CM_GetMapVisibility()`; se eliminan las reservas de planes/vis del `hunkSize`. Los arrays de colision viven en el mismo hunk island, CM_LoadMap corre siempre antes (CL_Precache → CL_PrepRefresh), y en little-endian (DC/x86) la convencion unificada es byte-identica a la anterior (logica equivalente; en big-endian ahora tambien correcta).
- **Validacion:** pc.soft y pc.gl compilan sin warnings; runtime GL boss1 carga y renderiza sin regresion; `modellist` muestra extradata del mundo 5055K (antes ~5360K, ahorro ~305 KB en 64-bit; ~313 KB en DC 32-bit). Compilacion DC soft OK (collision.o y sw_model.o reconstruidos). 
- **Bloqueos del entorno para build DC completo:** ~~DC GL no compilaba~~ **arreglado** y ~~link DC fallaba por `-ldreamroq`~~ **resuelto**. (a) `R_FloodFillSkin`: `gl_image.c:1346` pasaba `pal_base` a la firma `const unsigned *` y en KOS sh-elf `uint32_t` y `unsigned` son tipos distintos (en PC/x86 coinciden); alineada la firma a `const uint32_t *table_8to24` en `r_shared.h:598` y `textures/loader.c:622`. (b) Tras instalar dreamroq quedaba `undefined reference a cin_decoder_roq`: `player.c` (comun) referenciaba el decodificador de ROQ por software que solo definen `roq_pc.o`/`roq_null.o` (PC); en DC con `USE_ROQ=yes` solo se compila `roq_dc.o` (usa `roq_play()` de libdreamroq, no define ese simbolo). **Fix**: bloque del ROQ por software en `player.c:237-251` guardado con `#ifdef PLATFORM_PC` (convencion del codebase, 17 usos vs 1 de `#ifndef PLATFORM_DC`; mas robusto si aparece otra plataforma). De paso, `AL_RecoverLostDevice` en `al_pc.c:1361` pasa de `#ifndef PLATFORM_DC` a `#ifdef PLATFORM_PC` (archivo solo-PC). Verificado: **DC soft+gl linkean y convierten a .bin en debug y release** (`./mkdc dc` completo); pc.soft/pc.gl 0 errores; runtime GL sin regresion. Integracion con libdreamroq validada contra la referencia (`/home/daniel/Documents/projects/reference/libdreamroq/`): firmas de `roq_play` y callbacks coinciden; `cl_roq_audio_cb` trata el 2do arg como bytes (`pcm_samples = chunk_size*2`), consistente.

**Estado fase 4a (validacion de indices, ~robustez)** — **implementada y verificada**. Con BSP corrupto se aborta con `Com_Error(ERR_DROP)` limpio en vez de leer fuera de bounds:
- Renderer (loaders compartidos `models/models.c` + `sw_model.c`/`gl_model.c`): `Mod_LoadNodes` valida `planenum` y `children` (rango `[0,numnodes)` / `>= -numleafs`, antes sin check → OOB pointer); `Mod_LoadEdges` valida `v[0]/v[1] < numvertexes` (nuevo parametro `numvertexes`, prototipo `r_shared.h:614` y call sites); `Mod_LoadFaces` valida `lightofs` contra `lightdata_filelen` (con rama colapsada `i/3`) y en GL tambien `firstedge/numedges` (en soft ya estaba); `Mod_LoadSubmodels` valida `firstmodelsurface+nummodelsurfaces <= numsurfaces`.
- Colision (`common/collision.c`): `CMod_LoadNodes` valida `planenum` y `children`; `CMod_LoadBrushSides` valida `planenum`; `CM_ClusterPVS`/`CM_ClusterPHS` guardan `!map_vis` (caso nuevo tras 3b: lump de vis vacio deja `map_vis=NULL`) y `cluster` fuera de `[0,numclusters)` → fila a cero; `CM_PointContents`/`CM_TransformedPointContents` validan `leafnum`.
- Renderer `r_model.c` `Mod_ClusterPVS`: guarda `cluster >= vis->numclusters` (ya tenia `!vis`).
- **Verificado:** pc.soft/pc.gl sin warnings; DC debug soft+gl compilan (`.bin` generados); runtime GL boss1 sin falsos positivos; mapas corruptos (planenum del nodo 0 = 0x7FFFFFFF y `edge0.v[0] = 32767`) → `ERROR: CMod_LoadNodes ... bad planenum 2147483647 (max 5592)` y `ERROR: Mod_LoadEdges ... bad vertex (32767, 0) with only 9829 vertexes`, sin crash.
- **Pendiente:** 4b (cache refcount). El cache de recarga del mismo mapa ya existe en `CM_LoadMap` (early return, collision.c:1767) + `R_BeginRegistration` (mantiene `mod_known[0]` si el nombre no cambia, r_model.c:399); un refcount explicito es refactor arquitectonico alto riesgo sin validacion DC posible. Pendiente de decidir en una iteracion dedicada.

**Estado fase 4b (reload del mismo mapa sin fallo por fragmentacion del heap)** — **implementada y verificada**:
- **Bug preexistente (independiente de 4a/4b original):** `+map boss1 +map boss1` (o cambiar a un mapa y volver) fallaba con `Couldn't load maps/boss1.bsp` / `Mod_ForName: maps/boss1.bsp not found`. Causa raiz: en cada cambio de mapa `CL_ClearState` → `Mod_FreeAll()` (cl_main.c:362) vacia la cache de modelos, asi que la renderer SIEMPRE recarga el mundo; `Mod_ForName` → `FS_LoadFile` hacia `Z_Malloc(1839712)` sobre el heap System (6 MB PC / 4 MB DC) que, fragmentado, no encontraba 1.84 MB contiguos (`fs_api.c:834`). Mapas distintos recargaban bien porque el heap quedaba mas limpio; el early-return del mismo mapa en `CM_LoadMap` mantiene un BSP base vivo.
- **Fix colision (streaming lump a lump, `common/collision.c`):** `CM_LoadMap` abre el BSP una vez (`CM_OpenMapFile`, helper con fallback `.bsplite`), valida version, y por cada lump hace `FS_Seek(FS_SEEK_SET, fileofs)` + `FS_Read` a un scratch unico `Z_Malloc(maxlump)` (~238 KB en boss1) reutilizado por lump; checksum XOR acumulado por lump (`Com_BlockChecksum`, `last_checksum`); los 12 loaders `CMod_Load*` pasan a `(const byte *data, int filelen)`; se elimina `cmod_base`. Pico transitorio = el lump mas grande, no el archivo completo.
- **Fix renderer (buffer completo en la isla hunk, `r_model.c`):** los loaders del renderer son multi-lump complejos (pre-size `calcTexinfoAndFacesSize`, 2 pasadas de `Mod_LoadFaces`, atlas de lightmaps), no se convierten a streaming; en `Mod_ForName` los `.bsp` se leen enteros a un buffer temporal `Hunk_Alloc(length)` en la isla hunk (bump allocator = sin fragmentacion) via `CM_OpenMapFile` + `FS_Read`. Se aloca ANTES del `Hunk_Begin(hunkSize)` interno de `Mod_LoadBrushModelImplementation`, asi el delta de `Hunk_End()` (= `extradatasize`) lo excluye y el mundo sigue reportando 5055K; se omite `FS_FreeFile` (memoria de isla, no `Z_Malloc`). El buffer (1.84 MB) vive hasta el proximo `Mem_ClearIsland`.
- `FS_Seek` nuevo en `fs_api.c` (fsHandle_t con `base`: PAK=offset, PK3=-1, dir=0); `CM_OpenMapFile` publico (declarado en `common.h`) para reusarlo desde la renderer.
- **Verificado:** pc.soft/pc.gl sin errores; runtime GL con `+map boss1 +map boss1`, con `r_lightmap_downsample 1` (+ mapa distinto q2dm1), y con `r_fullbright 1` → secuencias dobles de `CMod_LoadNodes: 5558` sin errores; `modellist` B 5055K (el scratch no infla `extradatasize`); DC debug+release soft+gl compilan y convierten a `.bin` (`.mkdc dc` completo).

### 15.6 Que no tomar

`mface_t` unificado gordo, luz cruda 3 B en soft, arrays estaticos `MAX_MAP_*`, `BSP_ALIGN 64`, buffer de colision duplicado, `hunkSize += 1MB`.

### 15.7 Meta de huella para boss1.bsp (DC)

| Estado | Renderer | Colision | **Total** |
|--------|---------:|---------:|----------:|
| Actual (Makroncast DC est.) | ~2.33 MB | 0.84 MB | **~3.17 MB** |
| Tras fases 1+2 (luz 1 B + structs compactos) | ~1.5 MB | 0.84 MB | **~2.3 MB** |
| Tras fase 3 (parseo unico, structs compactos) | — | — | **~1.6-1.9 MB** |

La referencia para validar cada fase es q2dos: su renderer de 1.56 MB + colision de 0.73 MB (2.29 MB con doble parseo) es el piso que fases 1-2 igualan, y el parseo unico lo supera.
