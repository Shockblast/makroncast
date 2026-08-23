# Desglose del HunkPool - Makroncast

> Documento de referencia de la isla de memoria **HunkPool** (`hunk_island`).
> Complementa `desglose-managed-heap.md` y `inventario-buffers-makroncast.md`.
> Fecha: 2026-08-23 - Estado: scratch de carga movido a la zona.

---

## 1. Naturaleza de la isla

| Propiedad | Valor |
|---|---|
| Creación | `Mem_CreateIsland("HunkPool", hunk_size, TAG_MAP, ISL_TRANSIENT)` en `ram_main.c` |
| Allocator | **Bump (linear)** — `Mem_IslandAlloc` avanza `used`, **sin free individual** |
| Liberación | Solo `Mem_ClearIsland(hunk_island)` por mapa (sv_main.c, collision.c) |
| Tamaño (DC 16 MB) | **~11712 KB** = pool auditado − globals 512 K − heap 4 MB − margen 64 K |
| Consecuencia | Lo que se asigna al hunk queda residente hasta el **siguiente mapa** |

> ⚠️ **No hay free individual ni fragmentación** (los bump allocators no
> fragmentan): llenan secuencialmente. El costo es que **no se puede reclamar
> espacio** excepto limpiando toda la isla por mapa. Cualquier buffer
> load-time-only debe ir a la **zona** (malloc/free real), no al hunk.

## 2. Presión y picos medidos (32-bit, pool 16 MB, hunk 11712 KB)

| Mapa | Peak Hunk (antes) | Peak Hunk (actual) | Holgura |
|---|---|---|---|
| base1 | 8115 KB | **7670 KB** | ~4042 KB |
| base2 | 9633 KB | **7205 KB** | ~4507 KB |
| base3 | 10465 KB | **9953 KB** | ~1759 KB |
| power1 | 11251 KB | **7481 KB** | **~4231 KB** |
| power2 | 14007 KB (32 MB pool) | **10788 KB** | **~924 KB** ✅ cabe |
| bench_entities | 18341 KB (32 MB pool) | **9325 KB** | **~2387 KB** ✅ cabe |

> Tras el scratch→zona, el MD2 in-place y la VIS compartida, **todos** los
> mapas del juego caben y juegan en el tier de 16 MB.

## 3. Qué ocupa el hunk (por mapa)

Secciones reales MCB1 de power1 (2781 K de archivo):

| Consumidor | Secciones | Tamaño |
|---|---|---|
| **Colisión** (MCBSP) | CPLANE 85K, CLEAF 77K, CBRUSHSIDE 86K, VIS **283K**, CNODE 57K, ENTSTRING 65K, CMAPSURFACE 24K, CBRUSH 18K, CLEAFBRUSH 12K, CMODEL 1K | ~708 K |
| **Renderer** (MCBSP) | LIGHTDATA **585K**, RMARKSURF 229K, RNODE 214K, RTEXNAME 212K, RVIS **283K**, REDGE 141K, RVERTEX 112K, RSURFEDGE 133K, RPLANE 85K, RLEAF 34K, RTEXINFO 19K, RFACE 14K, RSUBMODEL 1K | ~2061 K |
| **MD2/SP2** | parseo **in-place** sobre el buffer raw (ver hallazgo 2) — 1 copia por modelo, no 2 | variable |
| Named buffers | `fatpvs` (8K) + `pvs_decompressed` (8K), hunk-resident | 16 K |
| **Scratch de carga** | `mcb_scratch` + `mcbr_scratch` — **YA MOVIDOS a la zona** | ~0 (antes ~513 K) |

Los structs runtime (msurface_t, mleaf_t, mnode_t) son más grandes que las
secciones mcb → el total convertido domina (~10 MB).

## 4. Hallazgos

### 1. Scratch de carga movido a la zona (RESUELTO)
`mcb_scratch` (collision.c) y `mcbr_scratch` (gl_mcbsp.c) son scratch
**load-time-only** (solo los lee `MCB_Data`/`MCBR_Data` durante el load). Antes
se asignaban al hunk (`Hunk_Alloc`) y, por ser bump allocator, quedaban
**residentes todo el mapa** (~513 K en power1, ~445-512 K según mapa) sin
usarse.

**Fix:** `Z_TagMalloc(maxlen, TAG_TEMP)` + `Z_Free` al terminar el load
(éxito y fallo en colisión; éxito en renderer). La zona pica ~+513 K durante
la carga (pico medido 2587/4096 K, bajo presupuesto) y lo libera al instante.

**Ahorro medido:** power1 de 11251 → **10738 KB** (~513 K); base1-3 ~445-512 K.

### 2. MD2/SP2 doble almacenamiento (RESUELTO)
`FS_LoadFileHunk` metía el archivo raw en el hunk (fs_api.c:887) y `Mod_LoadMD2`
creaba además la copia parseada (`Hunk_Alloc(ofs_end)`, models.c:69-70) — el
raw no se liberaba (bump) → ~2× por modelo.

**Fix:** parseo **in-place** sobre el buffer raw del hunk (`Mod_LoadMD2`/
`Mod_LoadSP2` ahora usan `buffer` como `extradata`). Es seguro porque los frames
MD2 se guardan con **scale/translate en float** (`framesize` == layout
`daliasframe_t`, verificado en los assets) y todas las conversiones del parseo
son swaps de endianness **mismo tamaño** — sin overlap entre regiones.
`Hunk_Begin` queda como marcador (snapshot) y `Mod_ForName` fija
`extradatasize = modfilelen` para alias/sprite.

**Ahorro medido (32-bit):**
| Mapa | Antes | Después |
|---|---|---|
| bench_entities (todos los modelos) | 18341 K | **9325 K** (~9 MB) |
| power1 | 10738 K | **7764 K** (~3 MB) |
| power2 | 14007 K | **11081 K** (~2.9 MB) |

**⭐ Consecuencia: power2 AHORA cabe en 16 MB** (11081/11712 K, antes > 14 MB).
Todos los mapas base1-3/power1/power2/bench_entities cargan y juegan en el tier
de 16 MB.

### 3. VIS duplicada (RESUELTO)
La misma vis comprimida vivía dos veces: `map_visibility` (colisión, sec 11) y
`loadmodel->vis` (renderer, sec 21). El baker escribe la **misma** vis cruda en
ambas secciones (mcbsp.py:364 y :520), y en little-endian las copias son
**byte-idénticas** (los swaps de endianness in-place son no-op).

**Fix (3 archivos):** getter `CM_GetVisibility()` (collision.c + decl en
common.h) que expone `map_visibility` (NULL si no hay vis), y
`MCBSP_LoadVisibility` (gl_mcbsp.c) ahora hace `loadmodel->vis = CM_GetVisibility()`
en vez de leer sec 21 en una copia propia. La vis del renderer comparte la de
colisión — mismo hunk, mismo ciclo por mapa. sec 21 queda en el contenedor sin
usarse.

**Ahorro medido (32-bit):** power1 **-283 K** (7481), power2 **-293 K** (10788),
base2 **-152 K** (7205). power2 queda con ~924 K de holgura.

**Seguimiento opcional (disco):** soltar sec 21 del baker ahorraría ~150-300 K
de disco/CD por mapa (requiere actualizar `MCBR_FindSections` + re-bake).

### 4. Lightdata residente (NO es memoria muerta — no liberable)
`loadmodel->lightdata` (585-1068 K según mapa) persiste todo el mapa porque el
atlas de lightmaps **se re-construye desde `surf->samples` (= punteros dentro
de lightdata) cada vez que una superficie tiene luz dinámica o lightstyle
animada** (gl_surf.c:704-730, gl_light.c:269). Pre-bake + free rompería la luz
dinámica (destellos fullbright) o exigiría un rework del renderer. **Se mantiene
en el hunk — es dato vivo del mapa, no desecho.**

### 5. Clásico IBSP (no aplica a DC)
Los arrays del parseo clásico (collision.c 1334-1850, gl_model.c) solo se usan
para `.bsp` raw (bench/dev). En DC con MCBSP no ejecutan. Doble almacenamiento
del `.bsp` crudo (~37-168 KB por bench map, negligible).

> ⚠️ **NO bakear los bench maps a `.mcbsp`**: se mantienen como `.bsp` crudo
> **deliberadamente** (mcbsp.py:211-213) para verificar paridad entre el path
> clásico y el MCBSP (`mapverify`). Bakearlos destruiría ese testeo.

## 5. Regla de oro del hunk

Solo debe vivir en el hunk lo que es **map-scoped y se recrea por mapa** o
**scratch re-creado lazy en el punto de uso** (`fatpvs`, `pvs_decompressed`).
Todo lo que:
- es **load-time-only** → va a la zona (TAG_TEMP) y se libera;
- persiste entre mapas o se consume cada frame → va a StaticPool o a la zona
  (los buffers de cliente en el hunk **crashearon** en el 3er mapa, ver
  `inventario-buffers-makroncast.md` hallazgo #5).

## 6. Referencias
- `collision.c`: `mcb_scratch` alloc (CM_TryLoadMCBSP), free éxito/fallo,
  `MCB_Data`.
- `gl_mcbsp.c`: `mcbr_scratch` alloc/free, `MCBR_Data`.
- `ram_main.c`: cálculo de `hunk_size` por pool auditado.
- `metrics_ram.c`: gauges `RAM_Hunk_Used/Cap/Free`, `mem_peaks`.