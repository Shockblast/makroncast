# Plan: Sistema de Administrador de Recursos (Resource Manager + Asset Tracker)

## Objetivo

Crear un sistema dual que (A) trackee todos los recursos usados por mapa durante gameplay generando logs persistentes, y (B) gestione activamente la memoria en transiciones de mapa: liberar lo no necesario, desfragmentar, y cargar lo nuevo.

---

## Arquitectura General

```
┌─────────────────────────────────────────────────────┐
│                 resource_tracker.c                   │
│  (Interceptor de registro de recursos)               │
│  - Hooks en R_FindImage, Mod_ForName, S_RegisterSound│
│  - Acumula por mapa actual: set <recurso, count>     │
│  - Al cambiar mapa: dump a map_logs/<mapa>_<date>    │
└──────────────┬──────────────────────────────────────┘
               │
               ▼
┌─────────────────────────────────────────────────────┐
│                 resource_manager.c                   │
│  (Gestión de ciclo de vida en transiciones)          │
│  1. Escanea recursos necesarios para el nuevo mapa   │
│  2. Libera recursos no reutilizables                 │
│  3. Desfragmenta memoria                              │
│  4. Precarga y cachea elementos frecuentes           │
└─────────────────────────────────────────────────────┘
               │
               ▼
┌─────────────────────────────────────────────────────┐
│  Bridge_RAM_* (ramcast)    │   map_logs/ (Filesystem)│
│  - FreeTag / EraseTag       │   - Formato texto plano │
│  - AnalyzeFragmentation     │   - Fácil de parsear    │
│  - AllocAdaptive            │                         │
└─────────────────────────────────────────────────────┘
```

---

## Parte A: Asset Tracker (Resource Tracker)

### A.1 ¿Qué trackear?

| Categoría | Origen en engine | Ejemplos |
|-----------|------------------|----------|
| Texturas | `R_FindImage()` -> nombre final `textures/` | `e1u1_1.wal`, `brike_a.wal` |
| Audio | `S_RegisterSound()` -> nombre `.wav` | `weapons/shotgf1b.wav` |
| MD2 | `Mod_ForName()` con magic `IDALIASHEADER` | `players/male/tris.md2` |
| Sprites | `Mod_ForName()` con magic `IDSPRITEHEADER` | `sprites/s_blood.spr` |
| Items | Parsear entity string del BSP (`item_*`) | `item_health`, `weapon_shotgun` |
| Monstruos | Parsear entity string (`monster_*`) | `monster_soldier`, `monster_tank` |
| Sin categoría | Todo lo que no entre en las anteriores | `models/objects/gib` (si no es md2/sprite) |

### A.2 Estructura de datos en runtime

```c
// resource_tracker.h

typedef enum {
    CAT_TEXTURE,
    CAT_AUDIO,
    CAT_MD2,
    CAT_SPRITE,
    CAT_ITEM,
    CAT_MONSTER,
    CAT_OTHER
} resource_category_t;

typedef struct resource_entry_s {
    char name[64];             // Ruta/nombre del recurso
    resource_category_t cat;
    int count;                 // Veces que se usó (referencias)
    struct resource_entry_s *next;
} resource_entry_t;

typedef struct {
    char map_name[32];
    resource_entry_t *resources;  // Lista enlazada / hash table
    int total_entries;
    int total_count;              // Suma de todos los counts
} map_tracker_t;
```

- Se usa una **hash table** (o lista ordenada) clave = `name`, valor = `resource_entry_t`.
- Si ya existe, se incrementa `count`. Si no existe, se crea con `count = 1`.
- El `map_tracker_t` actual se resetea al cambiar de mapa.

### A.3 Puntos de hook

Los hooks deben ser **lo más temprano posible** en la cadena de carga para capturar TODO:

1. **Texturas**: hook en `R_FindImage()` (`r_image.c:111`). Antes de buscar en `r_images[]`, registrar el `clean_name` en tracker como `CAT_TEXTURE`.

2. **Audio**: hook en `S_FindOrCreateSfx()` o `S_RegisterSound()` (`sound.c:683`). Registrar el nombre como `CAT_AUDIO`.

3. **Modelos MD2**: hook en `Mod_ForName()` (`r_model.c:60`). Cuando magic = `IDALIASHEADER`, registrar como `CAT_MD2`. Esto captura skins y modelos de players/monsters.

4. **Sprites**: hook en `Mod_ForName()` con magic = `IDSPRITEHEADER`, registrar como `CAT_SPRITE`.

5. **Items/Monsters/Other**: hook en `CMod_LoadEntityString()` o en el parser de entity string (`CM_LoadMap`). Cada `classname` se clasifica:
   - Si empieza con `item_` → `CAT_ITEM`
   - Si empieza con `monster_` → `CAT_MONSTER`
   - Si no encaja en texturas/audio/md2/sprite/item/monster → `CAT_OTHER`

### A.4 Generación del log

**Trigger**: Cuando se descarga un mapa (`CM_LoadMap` con map name diferente, o `Mem_ClearIsland(hunk_island)`).

**Formato de archivo**: `map_logs/<map_name>_<YYYYMMDD_HHMMSS>.log`

```
[map] e1m1
[date] 2026-07-12 14:30:00
[total_resources] 142
[total_references] 489

[textures]
  textures/e1u1_1.wal          x12
  textures/brike_a.wal         x8
  ...

[audio]
  weapons/shotgf1b.wav         x4
  items/health.wav             x2
  ...

[md2]
  players/male/tris.md2        x1
  ...

[sprites]
  sprites/s_blood.spr          x5
  ...

[items]
  item_health                  x6
  item_armor                   x2
  ...

[monsters]
  monster_soldier              x15
  monster_tank                 x3
  ...

[uncategorized]
  models/objects/gib           x2
  ...
```

- Sin registros duplicados (cada recurso aparece 1 vez con su `count`).
- El archivo se escribe cuando el tracker se resetea (cambio de mapa).
- Si `map_logs/` no existe, se crea.

### A.5 Extensión futura: Benchmarking

- Opción de dump a JSON para post-procesado.
- Cruce con datos de rendimiento (FPS, draw calls) para detectar mapas problemáticos.

---

## Parte B: Resource Manager

### B.1 Ciclo de vida en cambio de mapa

```
Estado actual (Mapa A)                  Estado siguiente (Mapa B)
─────────────────────────               ─────────────────────────
Recursos en memoria:                    Recursos necesarios:
  - textures/e1u1_1.wal                   - textures/e2u1_1.wal
  - players/male/tris.md2                 - textures/brike_a.wal (compartido)
  - weapons/shotgf1b.wav                  - textures/common/trigger.wal
  - sprites/s_blood.spr                   - players/male/tris.md2 (compartido)
  - ...                                   - ...
```

**Fase 1: Escaneo (al comenzar a cargar mapa B)**

1. `CM_LoadMap` carga el BSP y su entity string.
2. El tracker se pone en **modo escaneo**:
   - Intercepta `R_FindImage`, `Mod_ForName`, `S_RegisterSound` durante la precarga del mapa B.
   - Pero NO descarta el tracker anterior todavía.
3. Se construye una **lista de recursos necesarios** para el mapa B.

**Fase 2: Reconciliación**

```c
void ResourceManager_Reconcile() {
    // Por cada recurso cargado actualmente:
    for each loaded_resource:
        if loaded_resource NOT in needed_for_next_map:
            if not shared_with_other_maps (cross-map persistent):
                MarkForUnload(loaded_resource);
    
    // Por cada recurso necesario para el nuevo mapa:
    for each needed_resource:
        if needed_resource already loaded:
            Keep(needed_resource);  // Reutilizar, no recargar
        else:
            MarkForLoad(needed_resource);
}
```

**Fase 3: Liberación**

1. Recorrer `mod_known[]` y `r_images[]`.
2. Para cada recurso marcado:
   - `Mod_FreeModel(model)` - libera modelo y sus datos asociados.
   - `R_FreeImage(image)` - libera textura (marca slot como libre).
   - `S_FreeSound(sfx)` - libera buffer de audio.
3. Llamar `Bridge_RAM_FreeTag(TAG_MODEL)`, `Bridge_RAM_FreeTag(TAG_TEXTURE)`, etc. para tags específicos que ya no se usan.
   - **Alternativa más fina**: free individual mediante `Bridge_RAM_Free(ptr)`.
4. Después de liberar: **liberar islands enteras si están vacías** (`Bridge_RAM_EraseIsland` para islands temporales de mapas anteriores).

**Fase 4: Desfragmentación**

```c
void ResourceManager_Defragment() {
    // 1. Análisis
    Bridge_RAM_AnalyzeFragmentation(hunk_island);
    // 2. Compactación manual:
    //    - Los tagged allocs no se pueden mover (punteros directos).
    //    - Pero se puede llamar al compactador interno de ramcast:
    Bridge_RAM_Compact(hunk_island);  // Si ramcast lo soporta
    
    // Alternativa: ClearIsland + recarga selectiva
    // Si la fragmentación es severa:
    if (fragmentation_ratio > THRESHOLD) {
        // 1. Serializar recursos persistentes que queremos mantener
        // 2. Mem_ClearIsland(hunk_island)  ← ya existe en CM_LoadMap
        // 3. Recargar los persistentes
    }
}
```

**Fase 5: Carga**

1. Para cada recurso marcado como `MarkForLoad`:
   - Cargar normalmente via `Mod_ForName()`, `R_FindImage()`, `S_RegisterSound()`.
   - La fase de escaneo ya pasó, ahora los hooks del tracker comienzan a acumular para el **nuevo** tracker del mapa B.
2. Los recursos compartidos (entre mapas A y B) ya están en memoria, no se recargan.

### B.2 Cache de recursos frecuentes

Algunos recursos aparecen en **todos** los mapas y nunca deberían descargarse:

```c
// resource_manager.h
#define PERSISTENT_TEXTURES_MAX 32
#define PERSISTENT_SOUNDS_MAX   16
#define PERSISTENT_MODELS_MAX   8

typedef struct {
    char name[64];
    resource_category_t cat;
    void *ptr;  // Puntero al recurso cargado
} persistent_resource_t;
```

Ejemplos de persistentes:
- `textures/*conbeam*` (beam/conical)
- `textures/*crosshair*`
- `textures/*particle*` (partículas)
- `sprites/s_blood.spr`, `sprites/s_smoke.spr` (efectos comunes)
- `weapons/*.wav` (sonidos de armas del player)

Estos se cargan al inicio del nivel y se marcan como `PERSISTENT` (no se liberan nunca durante la sesión).

### B.3 Integración con el ciclo de carga existente

El punto de entrada natural es `CM_LoadMap()` en `src/common/collision.c`:

```c
void CM_LoadMap(const char *name, qboolean clientload, unsigned *checksum) {
    // [NUEVO] ResourceManager_BeginMapTransition(name);
    //   - Toma el nombre del mapa actual (mapa A) del tracker
    //   - Prepara el tracker para el nuevo mapa (mapa B)
    //   - Marca recursos a liberar vs mantener
    
    if (!strcmp(name, map_name) && !flushmap) {
        // [NUEVO] ResourceManager_CancelTransition();  // Mismo mapa
        ...
    }
    
    // Free old state (zero arrays)
    ...
    
    // [NUEVO] ResourceManager_FreeUnused();
    //   - Libera modelos, texturas, sonidos marcados
    
    // [NUEVO] ResourceManager_DefragmentMemory();
    
    Mem_ClearIsland(hunk_island);
    
    // Load BSP...
    
    // [NUEVO] ResourceManager_EndTransition();
    //   - Finaliza escaneo
    //   - Resources_A que no están en Resources_B → dump a log del mapa A
    //   - Resources_B → nuevo tracker activo
}
```

### B.4 Integración con server-side

En servidor (`sv_init.c`), cuando se carga un mapa nuevo:
- Solo afecta a **collision data** y **entity strings**.
- No hay modelos/texturas/sonidos del lado servidor (solo lógica de juego).
- El tracker del servidor debe trackear entidades (`item_*`, `monster_*`, `weapon_*`) del entity string.

---

## Parte C: Estructura de Archivos

```
src/
  backends/
    resource/                    # Nuevo backend
      resource_tracker.c        # Tracking + log dump
      resource_tracker.h        
      resource_manager.c        # Liberación, defrag, precarga
      resource_manager.h        
      resource_persistent.c     # Lista de recursos persistentes
      resource_persistent.h
    
map_logs/                        # Generado en runtime (en directorio de datos)
  e1m1_20260712_143000.log
  e2m1_20260712_144500.log
  ...
```

### C.1 Objetos en build

En `objs_common.mk`:

```makefile
RESOURCE_OBJS_ = \
  $(BACKENDS_DIR)/resource/resource_tracker.o \
  $(BACKENDS_DIR)/resource/resource_manager.o \
  $(BACKENDS_DIR)/resource/resource_persistent.o
```

Agregar `RESOURCE_OBJS_` a `CORE_OBJS_LIST`.

### C.2 Puente (Bridge)

No necesita un bridge separado porque no hay implementación PC vs DC diferente - la lógica de tracking y management es identical en ambas plataformas. Usa `Bridge_RAM_*` existente para manipulación de memoria.

Si en el futuro se necesita un backend específico (ej: logging via serial en DC vs filesystem en PC), se puede añadir `bridge_resource.h`.

---

## Parte D: Consideraciones Técnicas

### D.1 Rendimiento en Dreamcast

- **Tracking en gameplay**: Los hooks deben ser lo más ligeros posible. Un lookup en hash table por cada `R_FindImage`/`Mod_ForName` es O(1) promedio.
- **Log dump**: Solo ocurre en cambio de mapa (no en medio del gameplay). El overhead es aceptable.
- **Desfragmentación**: SH-4 no tiene MMU para reubicación virtual. La fragmentación se mitiga con:
  - Pool de tamaños fijos (slab allocator) dentro de ramcast.
  - ClearIsland + recarga cuando sea necesario - es más rápido que intentar compactar.
- **Persistentes**: Evitan recargar texturas/sonidos comunes, ahorrando tiempo valioso en transiciones de mapa (el Dreamcast tiene I/O lenta).

### D.2 Memoria del tracker en runtime

- El tracker del mapa actual tiene ~100-300 entradas típicamente.
- Cada entrada: `char[64]` + `int` + puntero + categoría = ~80 bytes.
- Total: ~8-24 KB. Despreciable frente a los ~8-16 MB de hunk island.

### D.3 Tags de memoria

```c
// Nuevos tags (en memory.h):
#define TAG_RESOURCE_TRACKER   (RAM_TAG_USER_BASE + 30)  // Memoria del tracker
#define TAG_RESOURCE_CACHE     (RAM_TAG_USER_BASE + 31)  // Cache de persistentes
```

### D.4 Cuándo NO trackear

- Si `cl_metrics_profiling` está desactivado (modo release sin debug).
- El tracker debe respetar el cvar `cl_track_resources` (nuevo):
  - `0` = desactivado
  - `1` = solo log al cambiar mapa (default)
  - `2` = log + verbose en consola

### D.5 Cvar nuevo

```c
cvar_t *cl_track_resources = NULL;    // "cl_track_resources" "1"
cvar_t *cl_resource_defrag = NULL;    // "cl_resource_defrag" "1"  (activar desfragmentación)
cvar_t *cl_resource_logdir = NULL;    // "cl_resource_logdir" "map_logs"
```

---

## Parte E: Implementación (Fases)

### Fase 1: Tracker básico
1. Crear `resource_tracker.h/.c` con hash table y hooks.
2. Hooks en `R_FindImage`, `Mod_ForName`, `S_RegisterSound`.
3. Parser de entity strings para items/monsters.
4. Dump a `map_logs/<map>_<date>.log`.
5. Integrar en `CM_LoadMap`.

### Fase 2: Resource Manager
1. `ResourceManager_BeginMapTransition()` - escaneo.
2. `ResourceManager_FreeUnused()` - liberación selectiva.
3. Análisis de fragmentación y compactación.

### Fase 3: Persistentes y cache
1. Definir lista de recursos persistentes (por cvar o hardcode).
2. Cache de precarga.

### Fase 4: Refinamiento DC
1. Pruebas en Dreamcast real.
2. Ajustar umbrales de fragmentación.
3. Profiling del overhead.

---

## Opiniones / Sugerencias (para discusión)

1. **El tracker debe ser agnóstico al renderer**: Los hooks en `R_FindImage` (shared) ya capturan texturas sin importar si es Soft o GL. Bien.

2. **¿Logging en DC sin disco duro?**: En Dreamcast no hay filesystem persistente en runtime salvo la VMU (muy lenta). Soluciones:
   - Opción A: Buffer en RAM y dump via serial debug.
   - Opción B: Solo habilitar tracking en PC (build debug). En DC, compilar stubs vacíos.
   - Opción C: Escribir log a una partición de memoria que se pueda volcar después.
   - **Recomendación**: Opción B como default, Opción A como extra para debug avanzado.

3. **¿Hash table o lista ordenada?**: Hash table con ~256 buckets y cadena separada (separate chaining) es O(1) y simple de implementar sin malloc por entrada (usar arena allocator con `TAG_RESOURCE_TRACKER`).

4. **Desfragmentación agresiva vs lazy**: `ClearIsland` es destructivo pero rápido. Recomiendo:
   - Si hay >30% de fragmentación → ClearIsland + recarga de persistentes.
   - Si hay <30% → no hacer nada, el slab allocator de ramcast lo maneja.

5. **¿Merge con metrics existente?**: El tracker podría ser un consumer de los hooks de metrics. Pero como metrics es debug-only y queremos tracking opcional en release, mejor mantenerlo separado pero con misma filosofía de stubs.

6. **Formato del log**: Texto plano es el más compatible. Propongo también un formato JSON para scripts externos (`--json` flag en cvar `cl_track_resources=3`).

7. **¿Tracking de memoria VRAM?**: El tracker de assets trackea qué se cargó (nombre, tipo, cantidad). El VRAM tracking existente (Plan VRAM Tracking) trackea cuánta VRAM se usó. Son complementarios - uno dice *qué*, el otro dice *cuánto pesa*.
