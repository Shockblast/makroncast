# Análisis y plan: optimizaciones de assets — Quake II original vs Makroncast

Fecha: 2026-12-28.
Estado: **análisis estático; Fases 1.1 (model_t + registro de modelos),
1.2 (msurface_t PVR), 1.3 (fix análisis ADPCM), 1.4 (SFX largos por
bloques exactos), 1.5 (scratch alias dimensionado), 2.1
(mnode_t/mleaf_t sin padding), 2.2 (nombres compartidos), 2.3
(image_t PVR compacta) y 3.1 (árbol BSP compartido) implementadas el
2026-12-28**.
Ámbito: mapas, texturas, modelos y sonido.

Referencias:

- Original Quake II: `/home/daniel/Documents/projects/q2_sourceports/quake2-og/`
- Código actual: `src/` de Makroncast.
- Censo de mapas: 53 `.mcbsp` de `gamedata/minimal/baseq2/maps/`.
- Censo de modelos: 154 MD2 de `gamedata/minimal/baseq2/`.
- Censo de texturas: 3.175 `.pvr` de `gamedata/quake2/baseq2/textures/`.
- Herramientas existentes: `stuff/tools/python/cook/mapbudget.py`,
  `lmbudget.py`, `monster_census.py`.

> Las cifras de ahorro son estimaciones estáticas a partir de los tamaños de
> estructura en ILP32/SH-4 y del censo de assets. No sustituyen una medición
> en hardware real ni un `mapcycle` con métricas de pico.

---

## 0. Resumen ejecutivo

Makroncast ya resolvió las diferencias de formato más importantes frente al
Quake II original:

- **Mapas:** MCBSP streameado, planos y visibilidad compartidos entre colisión
  y renderer, lightdata RGB565, polígonos precalculados y sin buffer completo
  del `.bsp` en RAM.
- **Texturas:** PVR VQ en VRAM, sin mips en PVR, atlas UI y deduplicación
  `textures/cmon/`.
- **Modelos:** MD2 parseado in-place, fan→strip offline con fallback, MCMD2
  opcional.
- **Sonido:** ADPCM 4 bits decodificado por AICA en la SRAM de audio, stream
  para sonidos largos y mezcla fuera del SH-4.

Por tanto, las mayores ganancias restantes **no están en los formatos de
asset**, sino en estructuras runtime heredadas del fork de Yamagi/PC y en
presupuestos fijos dimensionados para el peor caso:

| Prioridad | Cambio | Ahorro estimado | Riesgo |
|---|---|---|---:|---|
| 1 | Sacar `skins`/`glowskins` de `model_t` y reducir el registro de modelos | ~200 KB de StaticPool + 15–46 KB/mapa | Bajo |
| 2 | Slim de `msurface_t` para PVR (campos muertos/GL-only + empaquetado) | ~200–350 KB/mapa inmediato; hasta ~520 KB/mapa compactando | Bajo/medio |
| 3 | Arena de SFX largos dimensionada por mapa | ~140 KB/mapa de media en mapas con streams | Bajo |
| 4 | Corregir el análisis PCM de ADPCM | Elimina lectura OOB y CPU de precarga | Muy bajo |
| 5 | `mnode_t`/`mleaf_t`: quitar `key` y revisar alineación a 32 B | ~118 KB/mapa de media | Medio (medir caché) |
| 6 | Scratch de alias dimensionado al máximo `num_xyz` real | ~50 KB de heap + ~4 KB estático | Bajo |
| 7 | Compartir nombres entre `mapsurface_t`, `texnames` y MCBSP | ~15–37 KB/mapa | Bajo/medio |
| 8 | Slim de `image_t` para PVR | ~30–45 KB de heap | Bajo |
| 9 | Fusionar árbol de colisión con el de renderer | ~100 KB/mapa | Alto |

La conclusión principal:

> Makroncast ya ganó la batalla de formatos de assets. Lo que queda caro es el
> modelo de datos runtime: `model_t` en StaticPool, `msurface_t` por superficie,
> el arena fijo de streams y buffers dimensionados por `MAX_MAP_LEAFS` /
> `MAX_VERTS` en vez de por el tamaño real.

---

## 1. Contexto: por qué el original gastaba menos memoria

El Quake II original estaba diseñado para equipos de 1997 y cuidaba de forma
agresiva el uso de RAM:

- WAL/PCX de 8 bits y lightmaps de 8 bits.
- PCM resampleado a 8 bits cacheado en Zone.
- Estructuras de render pequeñas, sin glow, sin atlas de texturas moderno, sin
  validadores de formato ni soporte de múltiples formatos de imagen.
- `model_t` pequeño, sin `glowskins`, sin máscaras de glow, sin tabla de
  nombres de texturas del modelo.
- El renderer cargaba y convertía el BSP en el hunk, pero el reparto de datos
  era mucho más compacto.

Yamagi modernizó el motor para PC (PNG/JPG/TGA/DDS, más metadatos, glow,
validación, soporte de mods, etc.). Makroncast heredó parte de esas
estructuras y las fue adaptando a Dreamcast, pero algunas siguen pagando el
coste de "PC moderno" en un presupuesto de 16 MB con islas separadas:

- **StaticPool:** 512 KB.
- **ManagedHeap:** 2,5 MB.
- **HunkPool:** el resto (~10–11 MB).

El StaticPool es especialmente crítico: `mod_known` solo ya ocupa más de la
mitad.

---

## 2. Mapas

### 2.1 `msurface_t` está inflada para PVR (alto impacto, bajo riesgo)

`msurface_t` está en `src/backends/video/refresh/r_shared.h:627-653` y ocupa
~128 bytes en ILP32.

Campos que **no se usan en ningún lado** (restos del renderer software):

- `nextalphasurface` (`r_shared.h:651`)
- `cachespots[4]` (`r_shared.h:652`) — 16 bytes

Campos exclusivos de GL que la build PVR no necesita:

- `lightmapchain` (`r_shared.h:632`)
- `lmchain_frame` (`r_shared.h:633`)
- `dirty_lightmap` (`r_shared.h:638`)

Solo quitar los 20 B muertos y los 12 B GL-only deja `msurface_t` en ~96 B.
Además se pueden estrechar/empaquetar:

- `flags`: `int` → `uint16_t` (los flags de superficie caben).
- `numedges`: `int` → `uint16_t` (un anillo de superficie es pequeño).
- `lightmaptexturenum`: `int` → `int16_t`/`uint16_t`.
- `styles[4]`: ya son 4 bytes.
- `cached_light[4]`: `float[4]` (16 B) → representación fija de 16 bits o
  bytes, si la precisión alcanza para `LM_StyleMoved` / `R_BuildLightMap`.
- `dirty_lightmap`: `qboolean` (4 B) → bit/byte.
- `entity`: se puede mantener; es usado por el path de dlights de entidades.

Estimación con los 53 `.mcbsp` de `gamedata/minimal/baseq2`:

| Métrica | Media | Máximo |
|---|---:|---:|
| Superficies por mapa | 6.373 | 11.189 |
| `msurface_t` actual (128 B) | ~815 KB | ~1,43 MB |
| Ahorro quitando 32 B (muertos + GL-only) | ~199 KB | ~350 KB |
| Ahorro compactando a ~80 B | ~299 KB | ~524 KB |

Notas:

- Los campos GL-only deben quedar bajo `#ifdef RENDERER_GL` o separados por
  renderer; la build PC/GL no debe perder funcionalidad.
- `light_s`/`light_t`/`dlight_s`/`dlight_t` sí los usa también PVR para el
  atlas de lightmaps; no tocarlos sin revisar `pvr_lightmap.c` y `pvr_surf.c`.
- `texturechain` sí lo usa PVR para las cadenas por textura.
- `samples` es usado por `PVR_LightVertex` y `r_light.c`; sigue haciendo falta
  mientras el mundo use lightdata en runtime.

### 2.2 `mnode_t` / `mleaf_t`: alineación a 32 bytes y campo muerto

`src/backends/video/refresh/r_shared.h:309` y `:327` declaran:

```c
typedef struct YQ2_ALIGNAS_SIZE(32) mnode_s { ... } mnode_t;
typedef struct YQ2_ALIGNAS_SIZE(32) mleaf_s { ... } mleaf_t;
```

En ILP32:

- `mnode_t`: 52 bytes reales → 64 bytes con alineación a 32.
- `mleaf_t`: 56 bytes reales → 64 bytes con alineación a 32.
- `mleaf_t.key` (`r_shared.h:343`) no se referencia en ningún sitio.

Quitar `key` y la alineación forzada deja ambos en 52 bytes. Estimación:

- Media: ~4.990 nodos + ~5.049 hojas por mapa.
- Ahorro medio: ~118 KB/mapa.
- Máximo: ~218 KB/mapa.

Advertencia: la alineación a 32 B puede haber sido puesta a propósito para
caché de SH-4 (línea de 32 B). Hay que medirlo A/B; si mejora el rendimiento,
mantener alineación y compensar por otro lado. Empezar por quitar `key` y
probar alineación natural, 8 y 16.

### 2.3 Nombres duplicados entre colisión, renderer y MCBSP

`mapsurface_t` (`src/common/header/shared.h:568`) contiene:

- `c.name[16]`: nombre truncado para colisión.
- `c.value`: sin uso fuera de `mapverify`.
- `rname[32]`: nombre completo.

El renderer guarda además `model->texnames` (32 B por texinfo). El `.mcbsp`
también lleva el nombre dos veces (`SEC_CMAPSURFACE` y `SEC_RTEXNAME`).

`rname` solo se usa para:

- Chequeo de descarga de mapas en `src/client/cl_download.c:691`.
- `mapverify` (`src/common/collision.c:2794`).

En DC single-player/offline no hay descarga de mapas. Propuesta:

- Una única tabla de nombres por mapa, compartida por colisión y renderer.
- `mapsurface_t` guarda un índice/offset a esa tabla en vez de `rname[32]`.
- Eliminar `c.value` si no se usa en runtime (o dejarlo solo en debug).

Ahorro estimado: ~15 KB/mapa de media y ~37 KB en el peor mapa, además de
reducir el tamaño del `.mcbsp`.

### 2.4 Duplicación del árbol BSP entre colisión y renderer (más invasivo)

**Estado: IMPLEMENTADO (2026-12-28).**
`mnode_t`/`mleaf_t` pasan a `common/header/shared.h`; `mleaf_t` añade
`firstleafbrush`/`numleafbrushes` (52→56 B). La colisión construye el
árbol sobre `mnode_t`/`mleaf_t` (punteros hijos, `CONTENTS_NODE`) y
elimina `cnode_t`/`cleaf_t`; el renderer MCBSP y el clásico reutilizan
esas mismas arrays vía `CM_GetBspTree()` y sólo rellenan sus campos
propios (`minmaxs`, `firstmarksurface`, `firstsurface`, `parent`,
`visframe`). `CM_InitBoxHull` y `mapverify` adaptados a punteros.
Ahorro medio medido sobre los 53 BSP: **~120 KB/mapa** (12 B/nodo +
12 B/hoja; p.ej. base1 125 KB, power2 178 KB). Compilado PC/DC release
y `--mcmd2`; `./mkdc lint` limpio; carga y cambio de mapa PC OK;
`mapverify` estático en base1: nodos/hojas `OK`.

MCBSP ya comparte planos y visibilidad, pero mantiene dos árboles:

- `cnode_t` (12 B) y `cleaf_t` (16 B) en `src/common/collision.c:31-59`.
- `mnode_t` y `mleaf_t` en el renderer.

La colisión podría reutilizar los nodos/hojas del renderer o, al menos, mover
`firstleafbrush`/`numleafbrushes` a `mleaf_t` y eliminar `cleaf_t`. Estimación
bruta:

- `cnode_t`: ~60 KB/mapa de media.
- `cleaf_t`: ~79 KB/mapa de media.
- Neto tras añadir campos a estructuras del renderer: ~100 KB/mapa.

Es más invasivo porque cambia el recorrido de colisión y el encoding de hijos
(índices negativos vs punteros). Dejarlo para una fase posterior.

### 2.5 Scratch MCBSP fijo de 64 KB

`MCB_CHUNK_BYTES` (`src/common/collision.c:2051`) y `MCBR_CHUNK_BYTES`
(`src/backends/video/refresh/r_mcbsp.c:45`) son 64 KB. `Mem_GetMCBScratch()`
(`src/common/memory.c:156-161`) los deja residentes para siempre en la zona
administrada.

Opciones:

- Bajar el chunk a 16 KB (ahorro ~48 KB de heap permanente, a cambio de más
  seeks/lecturas en GD-ROM).
- Mover el scratch a hunk alto temporal durante la carga del mapa (se libera
  al terminar `MCBSP_LoadFaces`).

Impacto medio; medir tiempo de carga antes/después.

### 2.6 Lightdata

Ya está en RGB565 (2 B/luxel frente a 3 B del BSP original) y sigue costando
0,4–1,0 MB/mapa. No hay una compresión sin pérdida sencilla que no encarezca
el muestreo por vértice en SH-4. Las alternativas de `cook/lmbudget.py`
(bake de superficies planas, atlas horneado, subdivisión para iluminación por
vértice) son cambios de algoritmo, no micro-optimizaciones. No entra en la
primera tanda salvo que el presupuesto de hunk lo exija.

---

## 3. Texturas

### 3.1 Estado actual: VRAM bien resuelta

En `gamedata/quake2/baseq2/textures/`:

- 3.175 `.pvr` totales (~12,4 MB en disco).
- 2.994 VQ.
- 181 raw (~0,41 MB en disco), principalmente 128×16 y algunos 64×64.
- `pics/`, `sprites/`, `players/`, `env/` y `models/` están prácticamente
  todos en VQ.

No hay una gran ganancia pendiente en VRAM. Los raw de 128×16 ocupan 4 KB;
convertirlos a un VQ cuadrado de 128×128 costaría más (~6 KB), así que
forzarlos a VQ no siempre compensa. Las únicas excepciones claras son
texturas como `comp2_d` (64×64 raw = 8 KB frente a VQ ~3 KB), pero son pocas.

### 3.2 `image_t` inflada (medio)

`image_t` (`src/backends/video/refresh/r_shared.h:72-101`) ocupa ~176 B en
ILP32. Con `MAX_RIMAGES 768` son ~132 KB en ManagedHeap
(`src/backends/video/refresh/r_image.c:45-47`).

En PVR no se usan:

- `pixels[4]` (16 B) y `mip_levels`.
- `texnum` (solo lo usa el chequeo común de validez; se puede cambiar a
  `pvr_vram` en la build DC).
- `scale_u`/`scale_v` (solo GL).

Se pueden empaquetar booleanos (`paletted`, `scrap`, `transparent`) y usar
`uint16_t` para dimensiones (máximo 2048). Estimación: ~30–45 KB de heap
liberados.

### 3.3 `PVR_UploadTexture` usa dos buffers temporales (bajo/medio)

`src/backends/video/pvr/pvr_image.c:326-360`:

1. `tmp = Z_Malloc(pixels * 4)` para aplicar gamma.
2. `buf = Z_Malloc(pixels * 2)` para empaquetar RGB565/ARGB4444.

Para una textura 512×512 son ~1 MB + 512 KB de pico simultáneo. Se puede
aplicar gamma y empaquetar en una sola pasada sobre `buf`. Hoy afecta sobre
todo a texturas no VQ, UI y generadas, no al caso común VQ, pero el cambio es
simple y elimina un pico de memoria.

### 3.4 Lectura completa del `.pvr`

`LoadPVR` hace `FS_LoadFile` del archivo completo (`src/backends/video/textures/pvr.c:218-219`)
antes de subirlo. Como los VQ rondan 2–18 KB, el pico es pequeño; no lo
priorizaría salvo que se quiera eliminar por completo el buffer temporal.

### 3.5 Retención de `it_pic`

`R_FreeUnusedImages` nunca libera `it_pic` (`r_image.c:478-480`). El atlas UI
crea unas 118 entradas `image_t` que comparten una única asignación de VRAM.
Es intencional para la UI, pero conviene tenerlo en cuenta para
`MAX_RIMAGES`; un `image_t` más pequeño ayuda doblemente aquí.

---

## 4. Modelos

### 4.1 `model_t` y el registro de modelos: ~274 KB de StaticPool (crítico)

`src/backends/video/refresh/r_model.c:80`:

```c
mod_known_buf = Mem_BufferCreate(globals_island, "model_registry",
    MAX_MOD_KNOWN * sizeof(model_t), TAG_MODEL);
```

Con `MAX_MOD_KNOWN = 512` y `sizeof(model_t) ≈ 548 B`:

- Registro: ~280.576 B ≈ **274 KB**.
- StaticPool total de DC: **512 KB**.
- Por tanto, solo `mod_known` ocupa más de la mitad del StaticPool.

`model_t` (`src/backends/video/refresh/r_shared.h:674-768`) incluye siempre:

- `skins[MAX_MD2SKINS]` → 32 punteros = 128 B.
- `glowskins[MAX_MD2SKINS]` → 32 punteros = 128 B.

Eso son **256 de los 548 bytes**, desperdiciados en:

- Slots libres del registro.
- Modelos brush.
- Todos los submodelos inline `*1..*N` (que copian `model_t` completo).

Datos del corpus stock:

- Máximo de skins reales en un MD2: **7**.
- `MAX_MD2SKINS` es 32 (`src/common/header/files.h:76`).
- 73 modelos tienen una sola skin; muchos tienen 1–2.
- Media de submodelos por mapa: ~59; máximo: 184.

Propuesta:

1. Sacar `skins`/`glowskins` de `model_t` a una estructura lateral asignada
   solo para modelos alias/sprite y dimensionada por `num_skins` real.
2. Reducir `MAX_MOD_KNOWN` (256 es holgado para el juego base) o hacer el
   registro dinámico.
3. Mantener `glowmask`/`texnames`/`texgen_resolved` donde corresponda; si se
   quiere más, hacer una unión de campos brush vs alias.

Números:

- `model_t`: ~548 B → ~292 B.
- Registro 512 slots: ~274 KB → ~146 KB (**~128 KB de StaticPool**).
- Registro 256 slots: ~73 KB (**~200 KB de StaticPool en total**).
- `MCBSP_LoadSubmodels` (`src/backends/video/refresh/r_mcbsp.c:785`) deja de
  copiar 256 B de punteros de skin por submodelo:
  - ~15 KB/mapa de media.
  - ~46 KB/máximo.

Es probablemente el cambio con mejor relación impacto/riesgo de todo el
análisis.

### 4.2 Scratch de alias dimensionado para 2048 vértices (medio, bajo riesgo)

`MAX_VERTS` es 2048 (`files.h:74`), pero el modelo stock más grande tiene
**936 vértices**.

`PVR_AliasScratch` (`src/backends/video/pvr/pvr_alias.c:76-113`) reserva en
ManagedHeap, de forma permanente:

- `s_lerp`: `4 * sizeof(float) * 2048` = 32 KB.
- `s_clip`: `sizeof(shz_vec4_t) * 2048` = 32 KB (+16 B).
- `s_scr`: `sizeof(pvr_alias_scr_t) * 2048` = 32 KB (+16 B).

Total: ~96 KB. Con 1024 vértices serían ~48 KB → **~48 KB de heap liberados**.

Además:

- `mcmd_chain` en StaticPool: `MCMD_MAX_VERTS * 4` = 8 KB
  (`src/backends/video/models/models.c:449`); con 1024 → 4 KB.
- `s_vis` y `s_maskseen`: 2 × 2048 B de BSS
  (`pvr_alias.c:646` y `:1637`); con 1024 → 2 KB.

Se puede dimensionar dinámicamente al máximo `num_xyz` de los modelos cargados
y mantener 2048 como fallback para mods.

### 4.3 Fallback BSP clásico: 512 KB temporales

`Mod_LoadNodes` (`src/backends/video/models/models.c:1394-1401`) hace:

```c
r_leaftovis = Mem_AllocTagged(MAX_MAP_LEAFS * sizeof(int), TAG_RENDER_TEMP);
r_vistoleaf = Mem_AllocTagged(MAX_MAP_LEAFS * sizeof(int), TAG_RENDER_TEMP);
```

`MAX_MAP_LEAFS` es 65536 → 512 KB de pico. Esto no se ejecuta en mapas MCBSP,
pero sí en el fallback de `.bsp` crudo (bench/dev o mapa sin cocer). Se puede
dimensionar por `numleafs` real (~5.000 hojas → ~40 KB) o eliminar el cálculo
si no se usa el resultado. No es crítico para el juego normal, pero evita un
OOM en el camino de fallback.

### 4.4 MCMD2: gran palanca, condicionada a CPU

El binario por defecto sigue siendo MD2-only y en el mirror no hay `.mcmd2`
cocinados. En los mapas analizados, los modelos son de media el **~45 % del
hunk** (2–3 MB por mapa, hasta ~5,5 MB contando modelos de armas).

MCMD2 ya está implementado y, según su diseño, reduce la residencia a ~65 %
del MD2, pero añade un pool de 12 slots por modelo (`mcmd2.h:22`,
`models.c:877`). Si se decide activar por defecto:

- Asignar `min(MCMD_POOL_SLOTS, max(2, num_frames))` en vez de 12 fijos.
  Hay 73 modelos de un solo frame y muchos de pocos frames.
- En el corpus stock, ese ajuste ahorraría ~0,24 MB si se cargaran todos los
  modelos, además de reducir el coste por modelo en mapas concretos.

No lo pondría como optimización automática sin medir el coste de decodificación
en SH-4. Es una decisión de build que depende del presupuesto de CPU y del
análisis ya existente en
`IA/investigacion-mcmd2-coste-cpu-ram-2026-12-27.md`.

---

## 5. Sonido

### 5.1 Análisis PCM de ADPCM: lectura fuera de límites (corregir ya)

`S_LoadADPCM` (`src/backends/sound/files/adpcm.c:24-32`) define:

```c
info->width = 1;
info->samples = size * 2;
```

Pero `S_LoadSound` (`src/client/sound/sound.c:623-628`) pasa `info.samples` y
`info.width` a `S_GetVolume` y `S_GetStatistics`, que están escritas para PCM
de 8/16 bits. Para ADPCM:

- `width == 1` → tratan cada byte como una muestra de 8 bits.
- `samples == size * 2` → recorren **`2 * size` bytes**.
- El buffer de `FS_LoadFile` es `size + 1` bytes.

Es decir, **leen aproximadamente el doble del buffer**, con lectura fuera de
límites, y calculan `begin/attack/fade/end` sobre datos comprimidos que no son
PCM. El mismo patrón aparece en `S_IsShortSilence` (`sound.c:164` y `:183`)
para los sonidos de disparo que pasan por ese filtro.

Ejemplo: un sonido largo de 88 KB de ADPCM (`lava1.wav`, 177.512 muestras)
provoca una lectura de ~177 KB sobre un buffer de ~88 KB.

Arreglo recomendado:

- Si `info.format == ADPCM_FORMAT`, **no llamar** a
  `S_GetVolume`/`S_GetStatistics`/`S_IsShortSilence` como PCM.
- Si se necesitan estadísticas de volumen/ataque/fade, precalcularlas en
  `cook --adpcm` y guardarlas como metadato, o decodificar una muestra reducida
  una sola vez.
- En cualquier caso, `S_IsShortSilence` debe usar el tamaño comprimido
  correcto.

Esto elimina una lectura OOB y bastante trabajo de CPU durante la precarga de
sonidos.

### 5.2 Arena de SFX largos fijo de 256 KB (alto impacto, bajo riesgo)

`src/backends/sound/sfx_stream.c:47`:

```c
#define SFXSTREAM_ARENA_SIZE (256 * 1024)
```

Y `arena_reserve()` hace `Hunk_Alloc(256 KB)` en cuanto se carga el primer
sonido largo (`sfx_stream.c:146`).

Con los datos de `mapbudget.py` sobre los 53 mapas:

- 38 mapas tienen al menos un sonido largo.
- El conjunto de streams por mapa promedia ~117 KB.
- El peor caso es ~229 KB (`mine1`).
- El arena fijo desperdicia de media **~139 KB de hunk/mapa** en los mapas
  que tienen streams.

Propuesta:

- En `S_EndRegistration`, sumar el tamaño de los sonidos ADPCM largos
  registrados (o usar un manifiesto por mapa generado en cook) y reservar esa
  cantidad redondeada a 32 B / 4 KB.
- Como todos los sonidos del mapa se registran antes de jugar, el tamaño se
  conoce en ese momento.
- Mantener el recorte LRU solo como fallback si se carga algo tarde.

Ahorro medio: **~140 KB de hunk/mapa**; mapas como `hangar2`/`command`/`space`
pasan de 256 KB a ~35 KB o 0.

### 5.3 Precarga completa en `S_EndRegistration` (medio, medir)

`S_EndRegistration` (`src/client/sound/sound.c:1167-1201`) recorre **todos** los
sonidos registrados y llama a `S_LoadSound`. El comentario de
`AICA_AddLoopSounds` habla de carga lazy, pero el bucle actual sigue
precargando todo.

En AICA esto llena la SRAM de 2 MB, fuerza subidas y puede expulsar sonidos
que luego se recargan desde GD-ROM. Una política híbrida ayudaría:

- Precargar persistentes, loops y sonidos de armas/UI.
- Cargar one-shots bajo demanda en `S_StartSound`.
- Medir con `soundinfo`/métricas de SRAM antes y después. El comentario indica
  que ya se probó y se revirtió, así que no darlo por hecho sin repetir la
  medición.

No ahorra RAM principal, pero reduce tiempo de carga y tráfico de CD.

### 5.4 Metadatos de sonido

- `known_sfx` reserva `MAX_SFX * sizeof(sfx_t)` = 512 × ~88 B ≈ **45 KB de
  StaticPool** (`sound.c:2138`). Igual que con modelos, se puede reducir
  `MAX_SFX` o usar un registro dinámico; en el peor caso ahorra ~20–30 KB de
  StaticPool.
- `sfxcache_t` guarda `speed` y `byte data[1]`, restos del mezclador software
  que ya no se usan en AICA/OpenAL. Es poco por sonido, pero se puede limpiar.

### 5.5 Buffers de stream

`SFXSTREAM_BUF_BYTES` es 8 KB por voz y hay 3 voces (`sfx_stream.c:49`), más
`scratch[4 KB]` por voz. Reducir el ring a 4 KB ahorraría ~12 KB de heap de
KOS y ~12 KB de BSS, pero conviene probar underrun con hitches de carga; no lo
pondría en la primera tanda.

---

## 6. Lo que ya está bien y no conviene tocar sin motivo

- **MCBSP:** el stream por secciones y el scratch de 64 KB ya evitan cargar el
  `.bsp` completo; los planos y la visibilidad ya se comparten entre colisión
  y renderer.
- **Lightdata RGB565:** ya ahorra un 33 % frente al BSP original. No hay una
  compresión sin pérdida barata para runtime.
- **Texturas PVR VQ + atlas + dedup:** la VRAM está bien optimizada; el trabajo
  restante es metadatos y picos temporales.
- **MD2 in-place + fanstrip:** el parseo ya no duplica el archivo en hunk y los
  glcmds ya vienen en strips del cook.
- **Sonido ADPCM + AICA + SFXStream:** ya es mucho mejor que el PCM cacheado
  del original. No volver a un mixer PCM en SH-4.

---

## 7. Plan de implementación

El plan está ordenado por impacto/riesgo. Cada fase debe dejar el árbol
compilando en PC y DC, pasar `./mkdc lint` y medir antes/después.

### Fase 0 — Baseline y guardrails

Objetivo: tener números reproducibles antes de tocar estructuras.

1. Guardar una línea base con los binarios actuales:
   - `./mkdc pc`
   - `./mkdc dc`
   - `./mkdc lint`
2. En hardware/Flycast, anotar por mapa representativo (`base1`, `power2`,
   `mine1`, `waste1`, `command`, `hangar2`):
   - `mem_stats` / `mem_peaks` / `mem_buffers` (StaticPool, ManagedHeap, Hunk).
   - `modellist`, `imagelist`, `soundinfo`.
   - `mapbudget.py` y, si aplica, `lmbudget.py`.
   - Tiempo de carga y FPS en un viewpoint fijo.
3. Confirmar que `mapverify` sigue siendo la referencia de equivalencia
   MCBSP vs BSP clásico.
4. No mezclar cambios de varias fases en el mismo commit.

Criterio de salida: tabla de baseline con StaticPool libre, heap libre, hunk
usado y tiempos de carga por mapa.

### Fase 1 — Victorias estructurales de bajo riesgo

#### 1.1 `model_t`: sacar `skins`/`glowskins` y reducir registro

**Estado: IMPLEMENTADO (2026-12-28).**
Resumen de lo aplicado:

- `model_t` pasa de arrays embebidos `skins[MAX_MD2SKINS]` /
  `glowskins[MAX_MD2SKINS]` a punteros + `numskins`.
- `Mod_ForName` carga primero las skins en un array local de 32 punteros y
  después reserva un único bloque en el hunk con `2 * numskins` punteros
  (mínimo 1) solo para alias/sprite.
- `MAX_MOD_KNOWN` baja de 512 a 256 (los submodelos inline `*N` viven en el
  hunk del mundo y no ocupan slot del registro).
- Los accesos de renderizado (`gl_mesh.c`, `pvr_alias.c`) y
  `Mod_TouchPersistentModels` quedan acotados por `mod->numskins`.
- Compilado PC/DC release y PC/DC `--mcmd2`; `./mkdc lint` limpio.

Archivos:

- `src/backends/video/refresh/r_shared.h` (`model_t`)
- `src/backends/video/refresh/r_model.c` (`Mod_Init`, `Mod_ForName`,
  `Mod_FreeAll`, `Mod_TouchPersistentModels`, `Mod_ResolveGlowSkins`)
- `src/backends/video/models/models.c` (`Mod_LoadMD2`, `Mod_LoadMCMD2`,
  `Mod_LoadSP2`, `Mod_ResolveGlowSkins`, `Mod_LoadGlowMask`)
- `src/backends/video/refresh/r_mcbsp.c` (`MCBSP_LoadSubmodels`)
- `src/backends/video/pvr/pvr_alias.c` y `gl/gl_mesh.c` (accesos a skins)

Trabajo:

1. Introducir una estructura `alias_skins_t` (o similar) con
   `skins[MAX_MD2SKINS]` y `glowskins[MAX_MD2SKINS]`.
2. En `model_t`, guardar solo un puntero `alias_skins` (o moverlo a
   `extradata`/estructura lateral) para alias/sprite; brush y submodelos
   quedan con NULL.
3. Asignar esa estructura solo para modelos que la usan, con capacidad
   dimensionada al `num_skins` real (mínimo 1; el stock máximo es 7).
4. Bajar `MAX_MOD_KNOWN` a 256 o hacerlo dinámico si se comprueba que el pico
   real queda holgado.
5. Asegurar que `Mod_TouchPersistentModels`, `Mod_RetryMissingSkins`,
   `R_ResolveBrushTextures` y glow siguen funcionando.

Verificación:

- `modellist` antes/después en mapas con monstruos y armas.
- `Mem_Buffer` de `model_registry` en StaticPool.
- `mapbudget.py` para submodelos.
- Prueba de `vid_restart` y cambio de mapa (skins/glows deben re-resolverse).

Ahorro esperado: ~128–200 KB de StaticPool y ~15–46 KB/mapa.

#### 1.2 `msurface_t` PVR: quitar campos muertos y GL-only

**Estado: IMPLEMENTADO (2026-12-28).**
Resumen de lo aplicado:

- Eliminados los campos muertos del renderer software
  (`nextalphasurface`, `cachespots[4]`).
- `lightmapchain`, `lmchain_frame` y `dirty_lightmap` quedan bajo
  `#ifdef RENDERER_GL`.
- Estrechados `flags` (`uint16_t`), `numedges` (`uint16_t`) y
  `lightmaptexturenum` (`int16_t`).
- `sizeof(msurface_t)` queda en ~92 B en PVR (antes ~128 B) y ~104 B en GL
  (antes ~128 B).
- Compilado PC/DC release y `./mkdc lint` limpio.

Archivos:

- `src/backends/video/refresh/r_shared.h`
- `src/backends/video/refresh/r_mcbsp.c`
- `src/backends/video/refresh/r_bsp.c`
- `src/backends/video/pvr/pvr_lightmap.c` / `pvr_surf.c` (si se estrechan
  campos)
- `src/backends/video/gl/*` (comprobar que los campos GL siguen disponibles)

Trabajo:

1. Eliminar `nextalphasurface` y `cachespots[4]` (no usados).
2. Encapsular `lightmapchain`, `lmchain_frame`, `dirty_lightmap` bajo
   `#ifdef RENDERER_GL` o moverlos a una estructura GL-only.
3. Opcional en la misma fase o en Fase 2: estrechar `flags`, `numedges`,
   `lightmaptexturenum`, `cached_light` y empaquetar booleanos hasta ~80 B.
4. Revisar alineación y orden de campos para no introducir penalizaciones en
   SH-4 (medir `R_DrawWorld_PVR` y FPS).

Verificación:

- Compilar PC y DC.
- `mapverify` y comparación visual de mapas con agua, sky, translúcidos y
  lightmaps dinámicos.
- `mem_stats` antes/después en `power2`, `base1`, `waste1`.

Ahorro esperado: ~200–350 KB/mapa inmediato; hasta ~520 KB/mapa si se
compacta a ~80 B.

#### 1.3 Corregir el análisis PCM de ADPCM

**Estado: IMPLEMENTADO (2026-12-28).**
`S_LoadSound` salta `S_IsSilencedMuzzleFlash`, `S_GetVolume` y
`S_GetStatistics` cuando `info.format == ADPCM_FORMAT`; ya no lee más allá
del buffer comprimido ni calcula `begin/attack/fade` sobre datos ADPCM.
**Decisión aceptada:** ADPCM no participa en haptics/estadísticas PCM
(`sc->volume` queda en 0; no hay rumble Puru-Puru desde ADPCM y el dB de
`soundinfo` no es significativo). Queda documentado en el código para
revisarlo si en el futuro `cook --adpcm` precalcula esos metadatos.
Compilado PC/DC release; `./mkdc lint` limpio.

Archivos:

- `src/client/sound/sound.c`
- `src/backends/sound/files/adpcm.c`
- opcional: `stuff/tools/python/cook/snd.py` si se precalculan estadísticas.

Trabajo:

1. En `S_LoadSound`, saltar `S_GetVolume`, `S_GetStatistics` y
   `S_IsSilencedMuzzleFlash` cuando `info.format == ADPCM_FORMAT`.
2. Si el haptic/estadísticas necesitan `begin/end/attack/fade`, calcularlos
   en cook y añadirlos al `.adpcm` (o dejar valores neutros documentados).
3. Añadir una prueba con `soundlist`/`play` de un sonido corto y uno largo.

Verificación:

- `./mkdc pc` + `./mkdc dc`.
- Carga de `mine1` (`lava1`, `comp_hum3`, etc.) sin lectura OOB.
- Comparar tiempos de `S_EndRegistration` antes/después.

Ahorro/beneficio: elimina lectura fuera de límites y reduce CPU de precarga.

#### 1.4 Arena de SFX largos dimensionada por mapa

**Estado: IMPLEMENTADO (2026-12-28).**
En lugar de un arena fijo de 256 KB, cada slot de `sfx_stream.c` tiene su
propio bloque de hunk asignado con `Hunk_Alloc` al tamaño real del ADPCM
(redondeado a 32 B), comprobando el espacio libre de la isla antes de
asignar. Se conservan los 12 descriptores y la política de reutilización/
evicción LRU sobre el bloque existente. Compilado PC/DC release; `./mkdc
lint` limpio.

Archivos:

- `src/backends/sound/sfx_stream.c`
- `src/client/sound/sound.c` (`S_EndRegistration`)
- opcional: manifiesto por mapa en `cook`/MCBSP.

Trabajo:

1. Calcular el total de bytes de sonidos ADPCM largos registrados para el
   mapa actual.
2. Sustituir `Hunk_Alloc(SFXSTREAM_ARENA_SIZE)` por una reserva del tamaño
   calculado (redondeado y con margen pequeño).
3. Mantener el recorte LRU y el fallback si el hunk no tiene hueco.
4. Validar mapas sin streams (`space`), con uno (`hangar2`/`command`) y con
   varios (`mine1`, `bunk1`).

Verificación:

- `SFXStream_Info` y `mem_stats` en los mapas anteriores.
- Reproducir ambientes largos y comprobar que no hay silencios.
- Comparar `hunk` antes/después con `mapbudget.py`.

Ahorro esperado: ~140 KB/mapa de media en mapas con streams.

#### 1.5 Scratch de alias según `num_xyz` real

**Estado: IMPLEMENTADO (2026-12-28).**
`PVR_AliasScratch(nverts)` asigna inicialmente para 1024 vértices
(stock max 936) en lugar de `MAX_VERTS=2048`, y crece bajo demanda con
`Mem_BufferResize` hasta 2048 para mods. `s_vis`/`s_maskseen` van en la
cola del buffer de `s_scr` (sin arrays BSS permanentes). `mcmd_chain`
pasa a buffer dinámico dimensionado al `num_xyz` real (4 KB stock en vez
de 8 KB StaticPool). Compilado PC/DC release y con `--mcmd2`; `./mkdc
lint` limpio.

Archivos:

- `src/backends/video/pvr/pvr_alias.c`
- `src/backends/video/models/models.c` (`mcmd_chain`)
- `src/common/header/files.h` (si se decide bajar `MAX_VERTS` o solo como
  documentación)

Trabajo:

1. Calcular el máximo `num_xyz` de los modelos cargados o usar un máximo
   conocido (1024 para el corpus stock) con fallback a 2048.
2. Asignar `s_lerp`, `s_clip`, `s_scr` con ese tamaño.
3. Ajustar `mcmd_chain` y los arrays BSS `s_vis`/`s_maskseen` si se reduce
   el máximo.
4. Verificar con modelos de 900+ vértices (`boss1`, `boss2`) y mods con
   modelos más grandes.

Verificación:

- `modellist`/`imagelist` + FPS en `base1` con monstruos.
- Prueba de modelo custom >1024 vértices (debe seguir funcionando o caer al
  fallback de 2048).

Ahorro esperado: ~48 KB de ManagedHeap, ~4 KB de StaticPool/BSS.

### Fase 2 — Ajustes medios

#### 2.1 `mnode_t`/`mleaf_t`: quitar `key` y revisar alineación

**Estado: IMPLEMENTADO (2026-12-28).**
Eliminado `mleaf_t.key` y retirada la alineación forzada a 32 B de
`mnode_t`/`mleaf_t` (alineación natural, ambos 52 B). Pendiente medir FPS
en hardware/Flycast para confirmar que no hay regresión de caché.
Compilado PC/DC release; `./mkdc lint` limpio.

1. Eliminar `key` de `mleaf_t` (no usado).
2. Probar alineación natural (4/8/16) frente a 32.
3. Medir FPS y tiempo de `R_MarkLeaves`/`R_RecursiveWorldNode` en mapas
   grandes (`power2`, `space`, `city3`).
4. Si la alineación a 32 da rendimiento, mantenerla y considerar empaquetar
   `minmaxs` a `int16_t` como alternativa más adelante.

Ahorro: ~118 KB/mapa de media si se quita la alineación; ~4 B/hoja si solo
se quita `key` (se materializa al quitar el padding).

#### 2.2 Nombres compartidos entre colisión, renderer y MCBSP

**Estado: IMPLEMENTADO (2026-12-28).**
`mapsurface_t` cambia `rname[32]` por un puntero a una única tabla de
nombres contigua de 32 B/propiedad en el hunk de colisión. El renderer
(MCBSP y clásico) la toma prestada vía `CM_GetSurfaceNames()` y no
asigna su propio `texnames`; `MCBSP_CalcFacesSize` deja de contar esa
copia cuando se comparte. No requiere re-cocinar `.mcbsp`. Compilado
PC/DC release; `./mkdc lint` limpio.

1. Diseñar una tabla única de nombres en MCBSP (por ejemplo, extender
   `SEC_RTEXNAME` o añadir offsets).
2. Cambiar `mapsurface_t` para usar un offset/índice en vez de `rname[32]`.
3. Ajustar `cl_download` si se mantiene soporte PC; en DC offline no hace
   falta.
4. Actualizar `mapverify` para comparar nombres resueltos.

Ahorro: ~15–37 KB/mapa y reducción del `.mcbsp`.

#### 2.3 `image_t` PVR más pequeña

**Estado: IMPLEMENTADO (2026-12-28).**
Bajo `RENDERER_PVR`, `image_t` usa una disposición compacta de 120 B en
ILP32 (antes ~172 B): sin `texnum`, `pixels[4]`, `mip_levels`,
`scale_u`/`scale_v` ni `fmt` enum de 4 B; dimensiones en `uint16_t` y
flags en bytes. Se conservan `sl/tl/sh/th` (atlas UI PVR) y el
`scrap` inactivo para el código compartido. Ahorro: ~52 B × 768 slots
≈ 39 KB de ManagedHeap. Compilado PC/DC release; `./mkdc lint` limpio.

1. Separar campos GL-only/PVR-only con `#ifdef`.
2. Empaquetar booleanos y dimensiones.
3. Verificar `imagelist`, atlas UI, skins y texturas dinámicas de lightmap.

Ahorro: ~30–45 KB de ManagedHeap.

#### 2.4 `PVR_UploadTexture` en una pasada

1. Eliminar `tmp` de 4 B/píxel.
2. Aplicar gamma + empaquetado mientras se recorre el RGBA de entrada.
3. Verificar imágenes UI, partículas, sprites y texturas generadas con
   `imagelist`/captura.

Ahorro: elimina un pico de 4 B/píxel; 512×512 ≈ 1 MB menos de pico.

#### 2.5 Scratch MCBSP de 16 KB

1. Bajar `MCB_CHUNK_BYTES` y `MCBR_CHUNK_BYTES` a 16 KB.
2. Medir tiempo de carga de mapas grandes (`power2`, `mine1`) y comparar
   seeks/lecturas.
3. Si el coste de GD-ROM es alto, revertir o mover el scratch a hunk alto
   temporal.

Ahorro: ~48 KB de ManagedHeap permanente, a cambio de más I/O.

### Fase 3 — Cambios grandes / decisiones de build

#### 3.1 Fusionar árbol de colisión y renderer

**Estado: IMPLEMENTADO (2026-12-28)** (ver §2.4).

- Mover `firstleafbrush`/`numleafbrushes` a `mleaf_t` y eliminar `cleaf_t`.
- Estudiar si la colisión puede recorrer `mnode_t`/`mleaf_t` directamente
  (hijos puntero, `contents` para distinguir hoja) y eliminar `cnode_t`.
- Mantener `mapverify` como prueba de equivalencia.

Ahorro estimado: ~100 KB/mapa. Riesgo alto; solo si las fases anteriores no
dejan suficiente hunk.

#### 3.2 Decidir MCMD2 por defecto o no

- Si el presupuesto de CPU lo permite: cocinar `.mcmd2`, activar
  `WITH_MCMD2`, ajustar el pool por modelo a `min(12, max(2, num_frames))`.
- Si no: mantener MD2 y aceptar que los modelos son ~45 % del hunk; atacar
  solo `model_t`/submodelos y no meter CPU extra de decodificación.

#### 3.3 Lightdata / iluminación de mundo

Solo si tras las fases anteriores el hunk sigue siendo el cuello de botella:

- Evaluar `lmbudget.py` para superficies planas o atlas horneado.
- Es un cambio de algoritmo con coste en VRAM/calidad; no mezclar con el
  resto del plan.

---

## 8. Criterios de verificación globales

Antes de cerrar cada fase:

1. `./mkdc pc` y `./mkdc dc` compilan sin warnings nuevos.
2. `./mkdc lint` limpio.
3. `mapverify` sin diferencias en mapas representativos (`base1`, `power2`,
   `mine1`, `waste1`, `command`, `hangar2`).
4. `imagelist` / `modellist` / `soundinfo` / `mem_stats` sin errores ni
   slots corruptos.
5. Prueba de cambio de mapa (`map <nombre>` o `mapcycle`) sin fugas de VRAM,
   hunk ni StaticPool.
6. Prueba de `vid_restart` (imágenes, skins, atlas, lightmaps).
7. Prueba de audio:
   - sonidos cortos, loops, armas, monstruos;
   - sonidos largos (`lava1`, `comp_hum3`, `quake`);
   - cambio de mapa sin voces colgadas.
8. Medición en hardware/Flycast de FPS y tiempos de carga antes/después.
9. No dejar cambios de una fase en el working tree de otra.

---

## 9. Riesgos y notas

- **No tocar `model_t` sin revisar todos los callers de skins/glow.** Hay
  accesos en `gl_mesh.c`, `pvr_alias.c`, `r_model.c` y `models.c`.
- **Los ahorros de `msurface_t`/`mnode_t` pueden afectar al rendimiento de
  caché en SH-4.** Medir siempre FPS y no asumir que menos bytes es más
  rápido.
- **El StaticPool es el recurso más escaso.** Cualquier estructura nueva
  permanente debería ir a ManagedHeap o Hunk salvo que sea mínima.
- **El bug de ADPCM es independiente de las optimizaciones:** corregirlo
  primero evita que las mediciones de carga de sonido estén contaminadas.
- **MCMD2 no es una optimización gratuita:** reduce RAM pero añade CPU de
  decodificación; la decisión debe basarse en métricas de mapa lleno de
  monstruos.
- **No repetir lazy-load de sonidos sin medir AICA:** ya hubo una prueba
  revertida; usar `soundinfo` y contadores de evicción/subida antes de
  cambiar la política.

---

## 10. Resumen de archivos a tocar por fase

| Fase | Archivos principales |
|---|---|
| 1.1 `model_t` | `refresh/r_shared.h`, `refresh/r_model.c`, `models/models.c`, `refresh/r_mcbsp.c`, `pvr/pvr_alias.c`, `gl/gl_mesh.c` |
| 1.2 `msurface_t` | `refresh/r_shared.h`, `refresh/r_mcbsp.c`, `refresh/r_bsp.c`, `pvr/pvr_surf.c`, `pvr/pvr_lightmap.c`, `gl/*` |
| 1.3 ADPCM stats | `client/sound/sound.c`, `backends/sound/files/adpcm.c` |
| 1.4 SFX arena | `backends/sound/sfx_stream.c`, `client/sound/sound.c` |
| 1.5 alias scratch | `pvr/pvr_alias.c`, `models/models.c`, `common/header/files.h` |
| 2.1 nodes/leafs | `refresh/r_shared.h`, `refresh/r_mcbsp.c`, `models/models.c` |
| 2.2 nombres | `common/header/shared.h`, `common/collision.c`, `refresh/r_mcbsp.c`, `refresh/r_model.c`, `client/cl_download.c` |
| 2.3 `image_t` | `refresh/r_shared.h`, `refresh/r_image.c`, `textures/pvr.c`, `pvr/pvr_image.c`, `gl/gl_image.c` |
| 2.4 upload PVR | `pvr/pvr_image.c` |
| 2.5 scratch MCBSP | `common/collision.c`, `refresh/r_mcbsp.c`, `common/memory.c` |
| 3.1 árbol BSP | `common/collision.c`, `refresh/r_shared.h`, `refresh/r_mcbsp.c` |
| 3.2 MCMD2 | `models/models.c`, `models/mcmd2.h`, build/cook/sync |

---

## 11. Cinemáticas CIN: comparación Makroncast vs Quake II original

Referencias:

- Original: `/home/daniel/Documents/projects/q2_sourceports/quake2-og/client/cl_cin.c`
- Makroncast: `src/backends/video/cin/player.c`, `cin.c`, `roq_pc.c`,
  `roq_dc.c` (y `roq_null.c`).
- Assets CIN censados en `gamedata/assets/video/`: 11 `.cin` (320×240, 8 bpp,
  frame = 76.800 B; máximo comprimido 56.811 B en `ntro.cin`; máximo audio
  por frame 6.300 B en 22 kHz estéreo 16-bit). En el mirror DC los vídeos se
  sirven como `.roq`; el camino `.cin` queda como fallback/compatibilidad.

### Arquitectura

| | Original (`cl_cin.c`) | Makroncast (`cin/`) |
|---|---|---|
| Formatos | `.cin` + `.pcx` | `.cin`, `.roq` (DC bloqueante / PC pull), imágenes `.pcx/.jpg/.png/.dds` |
| Estructura | `cinematics_t` + `cl_cin.c` monolítico | `player.c` común + interfaz `cin_decoder_t` (`cin_decoder_cin`, `cin_decoder_roq`) |
| Huffman | `hnodes1[int]` 512 KB; `SmallestNode1` O(n²) | `hnodes1[short]` 256 KB + `huff_lut1` 128 KB (LUT de 8 bits); min-heap O(n log n) |
| Descompresión | bit a bit, nodos `int` | bit buffer `uint64_t` + LUT, nodos `short` (más rápida) |
| Compressed/audio | stack `compressed[128 KB]` + `samples[6,3 KB]` (~137 KB de stack) | `comp_buf` 128 KB + `snd_buf` 48 KB en ManagedHeap (`TAG_CINEMATIC`/`TAG_SOUND`) |
| Frame buffers | 2 frames `Z_Malloc(count)` por frame (`pic` + `pending`) | 3 buffers fijos alineados 32 B, preasignados (`buffers[0..2]`) |
| Fin de vídeo | `nextserver` al servidor | `nextserver` local/Cbuf + `killserver` terminal; fin común con RoQ |
| Robustez | `Com_Error` si compressed >128 KB | retorna NULL/salta el vídeo; clamp de `count` a `width*height` |

### Memoria durante un `.cin` de 320×240 (stock)

| Bloque | Original | Makroncast |
|---|---:|---:|
| Tabla Huffman | 524.288 B (`int`) | 262.144 B (`short`) + 131.072 B (LUT) |
| Buffer comprimido | 131.072 B (stack) | 131.072 B (heap) |
| Buffer audio | 6.300 B (stack) | 49.152 B (heap) |
| Frames | 2 × ~76.800 B | 3 × 76.832 B (alineados) |
| Pico apertura | incluye stack | +65.536 B temporales en `huff_init` |

- El original usaba **~137 KB de stack por frame** (`SCR_ReadNextFrame`):
  inviable en el stack de 32 KB del hilo de juego DC; pasarlo a heap/zone es
  una mejora obligada, no un lujo.
- Makroncast mueve todo a heap, pero cambia el reparto: **~804 KB de heap
  durante reproducción** frente a ~678 KB de heap + ~137 KB de stack del
  original (en total queda ~11 KB por debajo, sin contar overhead del
  allocator), y añade un pico temporal de 64 KB en `huff_init`.
- La LUT de 128 KB es el intercambio explícito memoria↔velocidad; `hnodes1`
  `short` ya ahorra 256 KB respecto al `int` original.
- Stock observado: `max(compressed + audio)` = 56.811 + 6.300 = 63.111 B, muy
  por debajo de los 128 KB de `comp_buf`.

### Hallazgos / diferencias a revisar

1. **Precarga de 3 frames y desfase A/V en `.cin`.** `player.c` lee tres
   frames al abrir (`pic`, `pic_pending`, `pic_pending2`) e incrementa
   `cl.cinematicframe` tres veces, pero `SCR_RunCinematic` sigue comparando
   `frame <= cl.cinematicframe`. El primer frame queda ~3 periodos (≈214 ms
   extra respecto al original) y el audio de los 3 frames se encola al
   inicio; el original precargaba solo 1 frame. Es un candidato claro a bug
   de reproducción `.cin` (poco visible en DC porque se usa RoQ).
2. **`cin_restart_sound` es código muerto.** El original cambiaba `s_khz`
   a 22 kHz y reiniciaba el sonido; Makroncast nunca activa el flag y pasa
   `rate` a `S_RawSamples` (los backends actuales lo consumen). Limpieza
   pendiente o confirmar que todos los backends aceptan 22050 Hz.
3. **Doble apertura del archivo `.cin`.** `SCR_PlayCinematic` abre
   `cl.cinematic_file` y después `cin_decoder_cin.open()` abre otro handle
   (`fh`). `cl.cinematic_file` no se usa para leer; se mantiene por el check
   de `cl_console.c`/OpenAL. Se puede reutilizar el handle o eliminarlo.
4. **`snd_buf` sobredimensionado.** 48 KB para un máximo stock de 6.300 B
   (22 kHz, 16-bit, estéreo, 14 fps). En little-endian se puede pasar
   directamente `comp_buf + sz` a `S_RawSamples` (sin copia ni swap) o, si se
   quiere mantener el swap, usar un buffer de 8 KB. Ahorro: **40–48 KB**.
5. **Tercer frame buffer.** Pasar de 3 a 2 buffers ahorra **76,8 KB** y
   además permite volver al ritmo de precarga original (1 frame), corrigiendo
   el punto 1. Si se quiere lookahead, habría que desacoplar el contador de
   frame leído del mostrado en vez de reutilizar `cl.cinematicframe`.
6. **`huff_init` reserva 64 KB temporales** para leer la tabla completa; el
   original leía 256 bytes por fila. Leer 256 B por iteración elimina el pico
   de 64 KB y el riesgo de fallo de alloc en heap fragmentado.
7. **Límite combinado `sz + ss <= 128 KB`.** El original permitía 128 KB de
   comprimido más el audio aparte; Makroncast reduce el margen en ~6 KB con
   audio 22 kHz estéreo. No afecta al stock (máx. 63 KB), sí a `.cin`
   personalizados con frames muy comprimidos.
8. **Bug de paleta en imagen estática (`load_hicolor`).** Asigna
   `*pal = Z_Malloc(768)` pero no copia el contenido de `pal_in` antes de
   liberarlo; afecta a `.pcx` mostrados por `SCR_PlayCinematic`, no al vídeo
   `.cin`. Además `pic` estático no se libera en `SCR_StopCinematic`
   (`load_hicolor` usa `Mem_AllocTagged` y `SCR_StopCinematic` solo pone el
   puntero a NULL): fuga por cada imagen estática reproducida.
9. **Ventajas reales de Makroncast:** tabla Huffman a la mitad de tamaño,
   init O(n log n) frente a O(n²), decodificación con LUT/bit-buffer mucho
   más rápida, sin stack de 137 KB, buffers alineados para DMA/render y
   clamp contra `count` corruptos del contenedor.

### Optimizaciones aplicadas (2026-12-28)

| Cambio | Ahorro | Estado |
|---|---:|---|
| Quitar `snd_buf` y pasar `comp_buf+sz` directo a `S_RawSamples` | ~48 KB | Implementado |
| 2 frames en vez de 3 + volver a precarga/ritmo de 1 frame | ~77 KB | Implementado |
| `huff_init` leyendo filas de 256 B sin tabla temporal | 64 KB de pico | Implementado |
| Reutilizar `cl.cinematic_file` como único handle (sin doble open) | handle FS | Implementado |
| Corregir copia de paleta y fuga de `pic` en imagen estática | fuga por imagen | Implementado |
| Limpiar `cin_restart_sound` muerto | código | Implementado |
| Quitar `huff_lut1` (volver a bit-walk) | 128 KB | Pendiente (coste CPU) |

Estado de memoria de CIN tras los cambios (320×240, 8 bpp):

- Heap de reproducción: `hnodes1` 256 KB + LUT 128 KB + `comp_buf` 128 KB +
  2 frames alineados ~150 KB = **~678 KB** (similar al heap del original).
- Stack de decodificación: **~0 KB** (antes ~137 KB).
- Pico de apertura sin tabla temporal de 64 KB.
- Verificado en PC: `idlog.cin` se reproduce completo y termina limpiamente
  (el servidor recibe `killserver`); compilación PC/DC release y lint OK.
