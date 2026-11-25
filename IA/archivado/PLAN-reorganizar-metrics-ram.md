# PLAN: Reorganizar gauges de RAM (metrics_ram.c) por categorías

Estado: **aprobado - pendiente de implementación**
Fecha: 2026-08-07
Categoría: refactor de observabilidad (memory metrics bridge)

---

## 1. Objetivo

`metrics_ram.c` acumula múltiples formas de reportar la misma RAM (tags,
gauges "TAG_" que no son tags del heap, duplicados, nombres inconsistentes y
tres listas de tags que pueden divergir). Se reordena **todo de una vez**,
organizando las gauges por categorías topológicas (global / zone / hunk /
sound / video), con el patrón uniforme **Used / Cap / Free** en cada isla, y
una **única fuente de verdad** (tabla) para los tags.

No se cambia comportamiento del juego: es observabilidad pura (debug-only,
bridgado por `MEM_PublishMetrics`).

---

## 2. Diagnóstico del caos (estado actual)

El overlay `cl_metrics.c` filtra gauges **por prefijo de nombre**:

| Mode | Prefijos | Qué muestra |
|---|---|---|
| 1 | `RAM_Pool_`, `RAM_Managed_`, `RAM_Sys_`, `RAM_Hunk_`, `RAM_Global_` | islas/pools |
| 2 | `RAM_TAG_` | desglose por tag |
| 3 | `RAM_KOS_`, `RAM_ELF_` | DC-only |
| 4 | `VRAM_` | video (metrics_vram) |
| 5 | `AICA_` | sonido |

**Problemas identificados:**

1. **Duplicados / redundancias:**
   - `RAM_TAG_Tex` = `VRAM_GetUsed()` → idéntico a `VRAM_Used` (metrics_vram.c:119).
   - `RAM_TAG_SCache` == `RAM_Hunk_SCache` (ambos `TAG_SURFACE_CACHE`).
   - `RAM_TAG_BSP/Mdl/Spr` y `RAM_Hunk_Models` salen de la misma `Mod_GetModelMemory()`.
2. **Gauges "TAG_" que no son tags del heap:**
   - `RAM_TAG_BSP`, `RAM_TAG_Mdl`, `RAM_TAG_Spr`, `RAM_TAG_Lightmap` viven en **hunk** (extradata de modelos / lightdata).
   - `RAM_TAG_Model` (`TAG_MODEL` = `model_registry`/`mod_novis`) vive en **globals island**.
3. **Inconsistencias de nomenclatura:**
   - `RAM_TAG_Cv-Cmd` usa guión (rompe `RAM_TAG_<Tag>`).
   - `RAM_TAG_Tex`(VRAM) vs `RAM_TAG_TexHeap`(TAG_TEXTURE) - confusos.
   - Casos mezclados (`SCache`, `TexHeap`, `RStatic`, `Libs`, `Sys`).
4. **Tres listas de tags que pueden divergir (fuentes de verdad duplicadas):**
   - (a) llamadas `Metrics_SetGauge` de tags,
   - (b) bloque de "Other",
   - (c) tabla `snap_entries` + `track_tags` de `mem_snapshot`.
5. **Bug latente:** `size_t bsp=0, mdl=0, spr=0;` duplicado a nivel de función
   sin llaves (líneas ~155 y ~172) → redeclaración, no compila.
6. **Comentario caduco:** el header habla de `cl_metrics_ram` pero el gate real
   (metrics_ram.c:141) y el cvar (cvars_stub.c:59) usan `cl_metrics_mem`.

**Hallazgos de residencia de tags (tags ↔ pools):**

- **Hunk island** (`TAG_MAP`): `Hunk_Alloc`/`FS_LoadFileHunk` - extradata de
  modelos (BSP/MD2/SPR + lumps + lightmaps), colisión (`CM_GetHunkBytes`),
  vis/PVS, scratch. `Mem_GetIslandUsed(TAG_MAP)` = esta isla.
- **Hunk island** (`TAG_SURFACE_CACHE`): buffer del surface cache soft
  (`sw_surf.c`). **NO** está dentro de `Mem_GetIslandUsed(TAG_MAP)` - tag
  distinto al de la isla.
- **Globals island** (`TAG_GLOBALS`): BSS global + buffers persistentes
  (`model_registry`/`mod_novis` con `TAG_MODEL`, fs cache, cmd_text).
- **Managed heap** (resto de tags): `TAG_VAR`, `UI`, `TEMP`, `TEXTURE`,
  `RENDERER`, `CINEMATIC`, `FILESYSTEM`, `CLIENT`, `CVAR`, `CMD`,
  `MK_TAG_GAME`, `MK_TAG_LEVEL`, `SOUND`, `RENDER_STATIC`, `RENDER_TEMP`,
  `FRAMEBUFFER`, `SYSTEM`, `LIBS` (wrappers.c).

**Nota "framebuffer":** existe en 2 sitios -
- `TAG_FRAMEBUFFER` (soft renderer: `swap_buffers`, `d_pzbuffer`, warp, edges)
  → heap host. Sigue en `RAM_TAG_FB`.
- framebuffers reales del **PVR** (VRAM, DC) → hoy NO se rastrean (opcional:
  `VRAM_Framebuffer`).

**Nota "sound":** no hay query nativa de memoria en OpenAL en uso. `al_dc.c`
usa ALDC puro (`alcOpenDevice`/`GenSources`/`GenBuffers`); el único "AICA"
actual es el log de voces. El `Used` viene del tracker propio
`AL_GetTotalBytes()` (al_shared.c:200 → `al_track_total()`).

---

## 3. Decisiones acordadas

1. **Nombre del heap gestionado → `RAM_Zone_*`** (renombrado de `RAM_Managed_*`).
   Es el nombre original de Quake (zone allocator: `Z_Malloc`/`Z_Free`, cuyo
   tag genérico aquí es `TAG_VAR`). Internamente `Mem_GetManagedUsed/Capacity`
   no cambian.
2. **`RAM_TAG_*` se mantiene** como desglose fino del uso de la isla (mode 2).
3. **Uniforme `Used` / `Cap` / `Free` en TODAS las islas** (Global, Zone, Hunk,
   SRAM; VRAM ya tiene Budget/Free).
4. **Sound:** renombrar mediciones de `AICA_` → **`SRAM_`** (o `sound_`). El
   `Cap` se obtiene por **cvar budget** (`cl_metrics_sram_budget`, default 2 MB
   en DC = SRAM real del AICA), patrón idéntico a `cl_metrics_vram_budget` y a
   los cvars que ya existen aquí (`cl_metrics_hunk_budget`/`cl_metrics_heap_budget`).
   En implementación se verifica si ALDC expone una query nativa de SRAM para
   usarla como fuente de `Cap` en DC; si no, el cvar es la única fuente.
5. **Desglose detallado en el HUNK** (es el más crítico para memoria):
   BSP / MDL / Lightmap / Colmap / SCache / Extra.
6. **Global** NO se desglosa por buffer: un solo `RAM_Global_Buf` (suma de
   buffers persistentes).

---

## 4. Esquema final de gauges

```
GLOBAL (mode1)  RAM_Global_Used / Cap / Free
                RAM_Global_Buf            = buffers persistentes (total, sin desglosar)
ZONE   (mode1)  RAM_Zone_Used / Cap / Free             (renombrado de RAM_Managed_)
HUNK   (mode1)  RAM_Hunk_Used / Cap / Free             ← crítico
                RAM_Hunk_BSP          = extradata BSP (world)
                RAM_Hunk_Mdl          = extradata MD2/modelos alias
                RAM_Hunk_Lightmap     = lightdata ("bsp lite")
                RAM_Hunk_Colmap       = CM_GetHunkBytes() (colisión parseada)
                RAM_Hunk_SCache       = TAG_SURFACE_CACHE (soft)
                RAM_Hunk_Extra        = hunk_used − (BSP+Mdl+Colmap) [raw/vis/scratch]
TAGS   (mode2)  RAM_TAG_*  18 tags heap + RAM_TAG_Other   = desglose de la zone
SOUND  (mode5)  SRAM_Used / Cap / Free                   (renombrado de AICA_)
VIDEO  (mode4)  VRAM_Used/Budget/Free/Pct/Over           (sin cambios; +VRAM_Framebuffer opcional DC)
```

**Lista de tags heap (RAM_TAG_*):** `Var`, `UI`, `Temp`, `Tex`, `Render`,
`RStatic`, `RTemp`, `Cin`, `FB`, `FS`, `Client`, `Cv`, `Cmd`, `Game`, `Level`,
`Snd`, `Libs`, `Sys` → 18 tags + `Other`.

**Se elimina / renombra:**
| Antes | Después | Motivo |
|---|---|---|
| `RAM_TAG_Tex` (VRAM) | - (usa `VRAM_Used`) | duplicado |
| `RAM_TAG_TexHeap` | `RAM_TAG_Tex` | tag real del heap |
| `RAM_TAG_SCache` | `RAM_Hunk_SCache` | no es heap |
| `RAM_TAG_BSP/Mdl/Spr/Lightmap` | `RAM_Hunk_BSP/Mdl/Lightmap` | no son tags |
| `RAM_TAG_Cv-Cmd` | `RAM_TAG_Cv` + `RAM_TAG_Cmd` | convención |
| `RAM_TAG_Model` | desaparece (⇒ `RAM_Global_Buf`) | vive en globals |
| `RAM_Managed_*` | `RAM_Zone_*` | nombre original Quake |
| `AICA_Used` | `SRAM_Used` | naming físico |

---

## 5. Cambios por archivo

### 5.1 `src/backends/ram/metrics_ram.c` (reorg completa)
- **Tabla única de tags** - nueva `mem_tag_t[] { const char *gauge; int tag;
  int tag2; int pool; }` donde `pool ∈ {ZONE, HUNK, GLOBALS}`. Conduce:
  - publicación de gauges `RAM_TAG_*` (solo pool=ZONE),
  - cálculo automático de `RAM_TAG_Other = RAM_Zone_Used − Σ(tags pool=ZONE)`,
  - filas de `mem_snapshot`.
  Elimina las 3 listas divergentes actuales (SetGauge manual, bloque Other,
  snap_entries + track_tags).
- **Triadas `Used/Cap/Free`** por isla: `RAM_Global_*`, `RAM_Zone_*`,
  `RAM_Hunk_*`; `Free = Cap − Used` (clamp ≥ 0).
- **Desglose de hunk:** `RAM_Hunk_BSP/Mdl/Lightmap/Colmap/SCache/Extra`
  (un solo `Mod_GetModelMemory` + `CM_GetHunkBytes()` + `TAG_SURFACE_CACHE`).
- **Sound:** `SRAM_Used` (de `AL_GetTotalBytes`), `SRAM_Cap/Free` vía
  `cl_metrics_sram_budget`. Renombrar/barrer referencias "AICA" en el archivo.
- **Fix bug compilación:** duplicado `size_t bsp/mdl/spr` sin llaves → un solo
  bloque con scope.
- **Header:** `cl_metrics_ram` → `cl_metrics_mem`; documentar esquema de
  categorías + tabla tag→pool.
- Budget warnings: mantener HUNK/HEAP; opcional añadir GLOBAL y SRAM simétricos.
- Peaks: mantener `mem_peaks` (consola) - opcional gauges `RAM_*_Peak` (fuera
  de scope salvo petición).

### 5.2 `src/client/cl_metrics.c`
- mode 1: `RAM_Managed_` → `RAM_Zone_` (añadir prefijo).
- mode 5: `AICA_` → `SRAM_` (+ hint "(AICA bridge not loaded)" → SRAM).

### 5.3 `src/backends/sound/AL/`
- **Sin cambios obligatorios** (`Used` ya viene del tracker; `Cap` por cvar).
- Opcional en implementación: si ALDC expone query nativa de SRAM, usarla como
  fuente de `Cap` en DC.

### 5.4 `src/backends/video/display/metrics_vram.c`
- Opcional / fuera de scope: `VRAM_Framebuffer` (framebuffers PVR, DC).

### 5.5 Sin cambios
- `collision.c` / `common.h`: `CM_GetHunkBytes()` ya existe.
- `r_shared.h` / `r_model.c`: `Mod_GetModelMemory()` ya existe.

---

## 6. Verificación

1. `./mkdc pc --rend soft` y `./mkdc pc --rend gl` (debug): compila sin
   warnings en los archivos tocados (ojo: `medic.c` tiene warnings pre-existentes).
2. En juego (debug): `cl_metrics_mem 1` → categorías Global/Zone/Hunk con
   Used/Cap/Free; `cl_metrics_mem 2` → 18 tags + Other; `cl_metrics_mem 5` →
   SRAM_Used/Cap/Free.
3. `mem_snapshot` (dos llamadas con cambio de mapa): deltas por fila; el "Other"
   debe reconciliar: `Zone_Used − Σ(tags)` sin clamp falso.
4. `mem_peaks` intacto.
5. Sin fugas: snapshot en-mapa (disparo/rockets) sin `disconnect`.

---

## 7. Trabajo futuro / abierto

- `VRAM_Framebuffer` (framebuffers PVR en DC).
- Verificar query nativa de SRAM en ALDC (requiere headers KOS en máquina DC).
- Budget warnings simétricos Global/SRAM (opcional).
- Gauges de pico en overlay (`RAM_*_Peak`) (opcional).
- Separar `RAM_TAG_Cv` / `RAM_TAG_Cmd` en el overlay si hace falta más detalle
  (ya quedan separados en la tabla).

---

## 8. Checklist de implementación

- [x] Tabla `mem_tag_t[]` + pool, conduciendo gauges/Other/snapshot
- [x] Triadas Used/Cap/Free (Global, Zone, Hunk)
- [x] Desglose hunk (BSP/Mdl/Lightmap/Colmap/SCache/Extra)
- [x] SRAM_Used/Cap/Free + cvar `cl_metrics_sram_budget`
- [x] Eliminar duplicados y renombrar (tabla 4.5)
- [x] Fix doble `bsp/mdl/spr`
- [x] Header/comment (cl_metrics_ram → cl_metrics_mem)
- [x] cl_metrics.c: filtros mode1 `RAM_Zone_`, mode5 `SRAM_`
- [x] Build soft + gl limpio
- [ ] Validación overlay + mem_snapshot + sin fugas (en juego, debug)
