# PLAN — Flares v2: formato 16 B/entrada + RAM dinámica + sin .flare vacíos

Fecha: 2026-12-17 · Estado: **implementado**
Ámbito: DC (RAM y tamaño de fichero) + PC (`FLARE_EDITOR`, `EDITOR=1`)
Fuente de verdad de autoría: `stuff/q2stuff/flares/maps/*.json` (**no cambia**)

---

## 1. Objetivo

Tres ganancias, todas sin tocar el hot path de render (los floats de
`mk_flare_entry_t` siguen decodificados en RAM):

1. **Fichero `.flare` v2 de 16 B/entrada** (hoy 32 B): −50% en staging/mirror/CDI
   y en el buffer temporal de `FS_LoadFile` durante la carga del mapa.
2. **RAM runtime dimensionada al mapa actual** en vez de fija a `MAX_FLARES`:
   elimina 13 KiB de BSS permanente y 32 KiB de heap permanente, sustituidos
   por un único bloque de `45 × count` bytes por mapa (0 B si el mapa no tiene
   flares) que se libera al cambiar de mapa.
3. **No emitir ni leer `.flare` con `flares: []`**: el cook no escribe el fichero
   (y borra el existente obsoleto); el motor no asigna nada y ni siquiera copia
   entradas cuando `count == 0`.

La ganancia prioritaria es la de BSS→HunkPool (ver `IA/PLAN-bss-optimization.md`:
cada KiB que sale de BSS entra 1:1 en el HunkPool, que es el recurso apretado
en mapas reales).

---

## 2. Inventario actual (medido 2026-12-17)

### 2.1 Formato en disco (`cook/bsp_flares.py:19-28,478-495`)

Header 16 B (`<4sIII`: magic `MCFL`, version, count, reserved) + entradas de
32 B (`<3f4B3f2H`):

| Campo | Bytes | Uso runtime |
|---|---:|---|
| `origin` | 12 (3×f32) | posición billboard + inicio trace LOS |
| `color` + `size` | 4 (4×u8) | color y tamaño billboard |
| `normal` | 12 (3×f32) | fin del trace LOS (`origin - 1*normal`) y editor |
| `cluster` + `flags` | 4 (2×u16) | `cluster` PVS; `flags` = variante glow/lens (0..3) |

Totales sobre los 47 JSONs curados (8.435 entradas):

- `.flare` actuales: **270.672 B (264,3 KiB)**; máximo **15.568 B** (`space`, 486
  flares); en `gamedata/minimal` hay 13 ficheros = 38,2 KiB, de los cuales
  **6 son `bench_*.flare` vacíos de 16 B** (header con `count = 0`).
- JSON fuente: 2,5 MB, solo se embarca en vista PC (`flare_json=True`); en DC
  no se copian.
- Muestras de precisión: `origin` ∈ [−3841,1, 3514,0] (todos los mapas),
  `normal` ∈ [−1, 1], `cluster` máx 2375, `variant` siempre 0 hoy.

### 2.2 RAM actual (`src/backends/video/refresh/r_flare.c`)

Permanente desde el primer `R_InitFlares()` (todo el tiempo, cualquier mapa,
incluidos mapas sin flares):

| Buffer | Tamaño | Dónde |
|---|---:|---|
| `r_flares` (`Z_TagMalloc(1024 * 32, TAG_RENDERER)`, línea 55) | **32.768 B (32 KiB)** | heap, nunca se libera |
| `r_flarefade[1024]` (`float`, línea 26) | 4.096 B | BSS |
| `r_flarehide[1024]` (`uint8_t`, línea 27) | 1.024 B | BSS |
| `s_flare_target[1024]` (`float`, línea 35) | 4.096 B | BSS |
| `s_flare_target_frame[1024]` (`int`, línea 36) | 4.096 B | BSS |
| **Total residente** | **46.080 B (45 KiB)** | 32 KiB heap + **13 KiB BSS** |

Además, en `R_LoadMapFlares()` hay un buffer temporal de `FS_LoadFile` de hasta
15.568 B (fichero v1 del mapa más grande). Pico durante carga en `space`:
~61 KiB entre residente + buffer.

`r_flarefade` / `r_flarehide` se indexan desde `gl/gl_flare.c`,
`pvr/pvr_flare.c` y el editor PC (`src/editor/ed_cmd.c`, `ed_json.c`,
`ed_pick.c`). `R_FlareOcclusionTarget` y `R_FlareUpdateFade` usan
`MAX_FLARES` como cota (`r_flare.c:280,444`).

### 2.3 Ficheros vacíos

`write_flare_bin_file()` escribe siempre el header aunque `flares == []`; hay
6 `bench_*.flare` de 16 B en `gamedata/{minimal,quake2}/baseq2/maps/`.
`R_LoadMapFlares()` hace `FS_LoadFile` + `R_InitFlares()` (que ya aloca 32 KiB)
antes de saber siquiera si el fichero existe o está vacío.

---

## 3. Formato `.flare` v2 (16 B + header 8 B)

### 3.1 Header (8 B, little-endian, sin padding)

```c
typedef struct {
    char     magic[4];    // "MCFL"
    uint8_t  version;     // 2
    uint8_t  reserved;    // 0
    uint16_t num_flares;  // 0..MAX_FLARES (u16 sobra para 1024)
} mk_flare_header_v2_t;   // 8 B  -> Python: '<4sBBH'
```

`MK_FLARE_MAGIC` se mantiene; `MK_FLARE_VERSION` pasa a `2`.

### 3.2 Entrada (16 B, little-endian, layout natural sin padding)

```c
typedef struct {
    int16_t  origin[3];   // offset 0..5   punto fijo 1/4 unidad
    uint16_t cluster;     // offset 6..7   cluster PVS
    uint8_t  color[3];    // offset 8..10
    uint8_t  size;        // offset 11
    int8_t   normal[3];   // offset 12..14 normal cuantizada (×127)
    uint8_t  flags;       // offset 15     variante glow/lens (u8)
} mk_flare_entry_v2_t;    // 16 B  (2-align) -> Python: '<3hH4B3bB'
```

`MK_FLARE_VERSION 2`; header/entrada en el cook: `struct.pack('<4sBBH', ...)` y
pack de cada entrada.

### 3.3 Cuantización (solo en disco; el JSON sigue en float completo)

- **origin**: `q = clamp(round(v * 4), -32768, 32767)`; decodificación
  `v = q * 0.25f`. Rango ±8192, error máximo ±0.125 unidades
  (el flare ya va desplazado 2 unidades de la pared; profundidad desactivada
  en el render; imperceptible). Se descarta 1/8 que daría ±4096 (máx observado
  3841, margen insuficiente).
- **normal**: `q = clamp(round(v * 127), -127, 127)`; decodificación
  `n = q / 127.0f` y renormalizar con `sqrtf` (si el vector queda ~0, usar
  `(0,0,1)`). Error máximo medido con los 47 JSONs: **0.0035** (el vector solo
  se usa para terminar el trace 1 unidad dentro de la pared y para el dot del
  editor). No hace falta precisión completa.
- **color/size/cluster/flags**: exactos (`flags` cabe en u8; `MAX_FLARE_TEX=4`;
  clamp a 255 en cook y decodificación a `uint16_t` en el struct runtime).

### 3.4 Decodificación en el motor

- `R_LoadMapFlares()` valida header v2, `count`, tamaño exacto
  `8 + count * 16`, y solo entonces aloca el bloque runtime `count` y decodifica
  cada entrada al `mk_flare_entry_t` de 32 B (floats), que **no cambia**:
  los renderers, el trace LOS y el editor siguen leyendo los mismos campos.
- Leer campos con `memcpy`/lectura por bytes o struct empaquetado + `memcpy`
  por entrada (SH-4 little-endian, pero evitar casts alineados dependientes de
  layout; coste 486 entradas × pocas ops = despreciable en carga de mapa).
- El buffer de `FS_LoadFile` se libera tras decodificar, como hoy.
- Sin soporte v1 en runtime: si llega un v1, se rechaza con el
  `Com_DPrintf` de versión incompatible (no rompe nada; no se usan `.flare`
  viejos). El cook version-aware (§5) regenera todo sin `--force`.

---

## 4. RAM runtime dinámica (bloque único por mapa)

### 4.1 Diseño

Eliminar los dos bloques estáticos de `r_flare.c` y sustituirlos por **una sola
asignación por mapa**, dimensionada a `count` (no a `MAX_FLARES`):

```
bloque = Mem_Alloc(count * 45)  (alineado al inicio; offsets alineados a 4)
  [0 .. 32*count)            mk_flare_entry_t entries[count]   (32 B c/u)
  [32c .. 36c)               float  fade[count]                (4 B c/u)
  [36c .. 40c)               float  target[count]              (4 B c/u)
  [40c .. 44c)               int    target_frame[count]        (4 B c/u)
  [44c .. 45c)               uint8_t hide[count]               (1 B c/u)
```

Layout natural: `entries` 32c es múltiplo de 4, `fade`/`target`/`target_frame`
arrancan alineados a 4, `hide` al final (sin padding). Total **45 B por flare**.

- Punteros públicos/estáticos apuntan a las porciones:
  `r_flares` (ya `mk_flare_entry_t *`), `r_numflares`; en `r_flare.h`
  `r_flarefade` y `r_flarehide` pasan de arrays a punteros:
  `extern float *r_flarefade; extern uint8_t *r_flarehide;`
  (gl/pvr siguen indexando igual; sólo cambia el tipo extern).
- `r_flare.c`: guarda `s_flare_block` + `s_flare_capacity`. Los
  `s_flare_target`/`s_flare_target_frame` dejan de ser arrays BSS y pasan a
  `static float *` / `static int *` apuntando dentro del bloque.
- `R_ClearFlares()`: libera el bloque (`Z_Free`/`MEM_Free`), pone todos los
  punteros a `NULL`, `r_numflares = 0`, `capacity = 0`. `R_InitFlares()` deja
  de alocar nada (sólo `R_ClearFlares()` o se mantiene como alias seguro para
  el arranque).
- `R_LoadMapFlares(mapname)`: `R_ClearFlares()` al entrar; si no hay
  fichero/está vacío/versión mala → retorna con punteros NULL y 0 B. Si es
  válido y `count > 0` → aloca `count` entradas exactas, decodifica, inicializa
  `fade = 0.0f` (arranque oculto, como el `R_ClearFlares` anterior: evita el
  flash inicial de flares lejanos/ocultos), `hide = 0`, `target = 1.0f`,
  `target_frame = -1000000` (equivalente a hoy, pero sólo para `count`).
- Guardas ya existentes en gl/pvr (`r_numflares <= 0 || !r_flares`) cubren
  mapa sin flares. Revisar `R_FlareUpdateFade` (`r_flare.c:444`) y
  `R_FlareOcclusionTarget` (`r_flare.c:280`): cambiar cotas `idx >= MAX_FLARES`
  y `fl < r_flares + MAX_FLARES` por `r_numflares`/`r_flares + r_numflares`
  (hoy con bloque dinámico `MAX_FLARES` sería OOB de la asignación).
- `MAX_FLARES` sigue siendo el cap lógico (1024) para el editor y clamp del
  header; en DC no se aloca nada de eso.

### 4.2 Editor PC (`FLARE_EDITOR`, no afecta binario DC)

El editor asume hoy arrays de capacidad `MAX_FLARES` y hace
`Mem_Zero(r_flarefade, sizeof(r_flarefade))` (`ed_cmd.c:324-325,478-479`,
`ed_json.c:570-571`). Cambios:

- Añadir en `r_flare.h/.c` un helper de capacidad para editor:
  `qboolean R_FlareReserve(int capacity)` (aloca/reubica el bloque; si ya hay
  capacidad suficiente no hace nada; copia/necesita reset de estado). En build
  `FLARE_EDITOR`, `ED_LoadJson()` y `ED_AddOne()` reservan al menos
  `MAX_FLARES` una vez tras cargar (PC, 45 KiB, irrelevante) o crecen bajo
  demanda; el editor puede seguir usando `MAX_FLARES` como tope.
- Sustituir los `Mem_Zero(r_flarefade, sizeof(r_flarefade))` por
  `R_FlareResetState()` (helper compartido que pone `fade=1`, `hide=0`,
  `target=1`, `target_frame=-1000000` para `r_numflares`/capacidad) o
  `Mem_Zero(r_flarefade, (size_t)r_numflares * sizeof(float))`. No dejar
  `sizeof(ptr)`.
- `ED_LoadFlares()` (JSON) sigue llenando `r_flares[i]` en float directo (no
  pasa por v2); `ED_SaveJson()` sigue escribiendo el JSON fuente.
- Compilar `make EDITOR=1` para verificar que no quedan usos de
  `r_flarefade`/`r_flarehide` como arrays.

### 4.3 Ganancia esperada (DC)

| Concepto | Antes | Después |
|---|---:|---:|
| Heap residente (siempre) | 32.768 B | 0 B sin mapa / 45·count B por mapa |
| BSS estático | 13.312 B | **0 B** (→ +13 KiB HunkPool) |
| Residente con `space` (486) | 46.080 B | 21.870 B (~21,4 KiB) |
| Residente mapa típico (~150) | 46.080 B | ~6,8 KiB |
| Mapa sin flares (bench) | 46.080 B | **0 B** |
| Buffer temporal `FS_LoadFile` máx | 15.568 B | 7.784 B |
| Pico en carga `space` | ~61,6 KiB | ~29,7 KiB |

Además, liberar el bloque entre mapas devuelve el heap al pool en cada cambio
de mapa (el HunkPool no cambia por heap, pero sí el BSS de 13 KiB).

---

## 5. Cook: v2, vacíos y recompilación (Python)

Archivo: `stuff/tools/python/cook/bsp_flares.py`.

1. Constantes `MK_FLARE_VERSION = 2`, helper de cuantización
   (`_q_origin`, `_q_normal`) y `write_flare_bin_file()` con header 8 B +
   entradas 16 B (`struct.pack('<3hH4B3bB', ...)`).
2. **Vacío**: si `not flares`, `write_flare_bin_file()` no escribe; en
   `cmd_compile_flares()` / `process_bsp_flares()`:
   - si `len(flares) == 0`: si existe `flare_path` en staging, **borrarlo**;
     log `[FLARE] Skip <map>.flare (0 flares, no file)`; no escribir.
   - Así `sync` no instala ficheros de 16 B y `--prune` retira los viejos de
     `gamedata`. `bench_*` dejan de tener `.flare`.
3. **Skip version-aware**: hoy `cmd_compile_flares()` salta si
   `mtime(.flare) >= mtime(.json)` (`bsp_flares.py:558-561`), lo que dejaría
   ficheros v1 tras el cambio. Antes de saltar, leer los primeros 8/16 bytes
   del `.flare` existente y comprobar magic + `version == MK_FLARE_VERSION`;
   si no coincide, recompilar aunque el mtime sea más nuevo.
4. No tocar `write_flare_json` / JSONs curados: la precisión fuente sigue en
   float; sólo el binario cuantiza. `--import` no cambia.
5. `process_bsp_flares()` (legacy) aplica las mismas reglas de vacío/v2.

Tras `./mkdc cook --flares` (sin `--force` obligatorio gracias al punto 3) y
`./mkdc sync` los `.flare` del mirror son v2 y no hay vacíos.

---

## 6. Ficheros a tocar / no tocar

| Archivo | Cambio |
|---|---|
| `stuff/tools/python/cook/bsp_flares.py` | v2 8 B + 16 B, cuantización, skip vacíos + borrado, skip version-aware |
| `src/backends/video/refresh/r_flare.h` | `MK_FLARE_VERSION 2`; structs on-disk v2 (o privados en `.c`); `r_flarefade`/`r_flarehide` como punteros; prototipo helper editor |
| `src/backends/video/refresh/r_flare.c` | bloque único dinámico (45 B/entry), decodificación v2, `R_ClearFlares` libera, `count==0`/sin fichero → 0 alloc, cotas `r_numflares` |
| `src/editor/ed_cmd.c`, `ed_json.c` (y `ed_local.h` si hace falta) | capacidad dinámica + reset con helper en vez de `sizeof(array)`; compilar `EDITOR=1` |
| `src/backends/video/gl/gl_flare.c`, `pvr/pvr_flare.c` | en principio **sin cambios** (misma API/punteros); revisar compilación |
| `stuff/tools/python/sync/*`, `views.py`, `cdi.py` | sin cambios: ya tratan `.flare` por presencia; el vacío desaparece del staging |
| `stuff/q2stuff/flares/maps/*.json` | **sin cambios** |

---

## 7. Verificación

1. **Cook + roundtrip Python**: compilar los 47 JSONs; comprobar
   `size == 8 + 16*count` (total ~135 KB), y decodificar cada `.flare`
   comprobando frente al JSON: `origin` error ≤ 0.125, `normal` dot ≥ 0.99999
   (error comp. ≤ 0.0035), `color/size/cluster/flags` idénticos. `bench_*`
   sin fichero `.flare`.
2. **Inspección binaria** (mapea + mirrors): `find gamedata -name '*.flare'
   -size -32c` vacío; ningún `.flare` empieza por versión 1; `base1.flare`
   = 8+16·141 = 2264 B (antes 4528).
3. **PC compile**: `./mkdc pc` (o `gcc -fsyntax-only` sobre
   `r_flare.c`, `gl_flare.c`; y build con `make EDITOR=1` para el editor).
   `./mkdc lint` (aunque no toca física/predicción, es barato).
4. **DC** (sin toolchain en el contenedor; lo ejecuta el usuario):
   `./mkdc cook --flares && ./mkdc sync --prune && ./mkdc dc && ./mkdc cdi --update-bin`.
   En serial:
   - `base1`: `[FLARE] Loaded 141 light flares` y render OK.
   - mapa sin flares/bench: sin `[FLARE] Loaded`, sin crash en gl/pvr
     (loops ya guardan `r_numflares <= 0`).
   - `R_FlareOcclusionTarget`/fade funcionan (stagger 1-in-3 sigue igual).
5. **RAM**: comparar `size`/`readelf` del ELF DC (`r_flarefade`/`r_flarehide`
   ya no son arrays BSS: −13.312 B) y `mem_peaks`/métricas RAM antes/después
   de cargar mapa: pico de carga y residente por mapa según §4.3.
6. **Editor PC**: cargar mapa (JSON), añadir/eliminar/dedupe/guardar/recargar;
   comprobar que `ED_AddOne` puede superar el count inicial hasta
   `MAX_FLARES` sin OOB (prueba de capacidad).

---

## 8. Riesgos / decisiones descartadas

- **Soporte v1 en runtime**: descartado; añade código (`.text`/`.rodata` es RAM
  en DC) y el cook version-aware regenera sin pasos manuales. Un v1 residual
  se rechaza limpiamente y el mapa queda sin flares (como fichero ausente).
- **Comprimir con zlib**: descartado; 135 KB ya son ~0,02% del CD y añadiría
  decompresor + buffer de salida (más RAM pico y código).
- **Bitpacking <16 B/entrada**: descartado; requeriría lectura por bitstream y
  ahorraría ~3-4 B/entrada a costa de CPU/código en carga; 16 B es el mínimo
  natural alineado.
- **Encoger `mk_flare_entry_t` runtime a 24 B** (normal int8 en RAM): descartado
  en esta fase; sólo ahorraría 8 B/flare (~3,9 KiB en `space`) y obligaría a
  decodificar normal en `R_FlareOcclusionTarget` (1 de cada 3 frames, todas
  las entradas) y a tocar gl/pvr/editor. Mantener floats en runtime protege
  el hot path SH-4. Reevaluar solo si el HunkPool sigue crítico.
- **Quitar `normal` del formato**: descartado; es lo que desplaza el punto de
  traza 1 unidad dentro de la pared (`r_flare.c:330`); sin él el LOS tendría
  falsos bloqueos/atraviesos.
- **No indexar mapas sin `.flare` desde el motor**: el motor sigue haciendo
  un `FS_LoadFile` fallido por mapa (sin fopen/lectura de fichero); evitar
  incluso esa búsqueda exigiría un índice extra y no compensa.
- **Orden/estabilidad**: el formato v2 conserva el mismo orden de entradas
  (ya ordenado por origen en el JSON); no hay reordenación ni cambio de
  contenido visual.
