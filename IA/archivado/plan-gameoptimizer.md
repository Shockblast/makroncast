# Plan: Game Memory Optimizer (TAG_GAME / g_edicts)

## Contexto

`TAG_GAME` consume ~900 KB en memoria ramcast. >97% corresponde a un único array:
`g_edicts[1024]` - **912 KB** (sizeof(edict_t) ≈ 912 bytes).

El resto (~4 KB) es `game.clients[4]`.

**Nota:** Todo el código de juego fue migrado de `yquake2/src/game/` a `src/game/`. El submodulo yquake2 ya no se compila. Todas las rutas en este plan refieren a `src/game/`, `src/server/`, etc.

## ¿Qué es una entidad en Quake 2?

No son solo monstruos e ítems. **Cada elemento activo del mundo** ocupa un slot en `g_edicts[]`:

| Categoría | Slots | Ejemplos |
|---|---|---|
| Worldspawn | slot 0 | Siempre ocupado |
| Jugadores | slots 1..maxclients | Reservados, nunca se liberan |
| Body queue | slots maxclients+1 .. +8 (DM) | Cadáveres, nunca se liberan |
| Entidades de mapa | slots posteriores | Monstruos, items, armas, puertas, plataformas, triggers, luces, path_corners, targets, turrets... |
| Proyectiles runtime | Se añaden dinámicamente | Rockets, granadas, bolts de blaster, BFG |
| Gibs/Debris | `G_SpawnOptional` (no fatal) | Fragmentos de explosiones |
| Temp entities | DelayedUse, laser targets, etc. | Varios |

Una partida con 4 jugadores disparando rocket launchers puede necesitar **>200 proyectiles runtime simultáneos**.

## El problema de reducir `maxentities`

`G_Spawn()` (proyectiles, entidades de mapa) es **fatal** si no hay slot libre:

```c
// src/game/g_utils.c
if (!e) gi.error("G_Spawn: no free edicts");
```

Reducir maxentities de 1024 → 512 deja solo ~200 slots libres tras cargar mapa. 4 jugadores pueden agotarlos en segundos. **No es seguro reducir el array completo.**

## La solución: reducir sizeof(edict_t), no la cantidad

Cada slot desperdicia ~912 B aunque esté vacío. La estrategia correcta es **reducir el tamaño del struct** mediante hot/cold split y empaquetado.

## Relación con el Buffer API de ramcast

### Dónde vive `g_edicts` actualmente

`g_edicts` se aloca desde el **managed heap** (no desde una isla) mediante la API legacy:

```c
// src/game/savegame/savegame.c:312
g_edicts = gi.TagMalloc(num_e * sizeof(g_edicts[0]), TAG_GAME);
```

Cadena de delegación: `gi.TagMalloc` → `GI_TagMalloc()` → `Z_TagMalloc` → `MEM_CallocTagged(1, size, MK_TAG_GAME)` → ramcast managed heap.

**No es un named buffer de ramcast.** Es el #4 buffer más grande del engine (~1 MB), rankeado en el inventario `IA/inventario-buffers-makroncast.md` como candidato de migración a `Mem_BufferCreateDynamic` a prioridad media (Fase B del plan `IA/plan-buffer-ramcast.md`).

### El Buffer API ya está disponible

Ramcast (HEAD `a23985c`) ya tiene el Buffer API completo: `Mem_BufferCreate/CreateDynamic`, `Mem_BufferLoad/Zero/Resize/Destroy`, navegación (`Find/First/Next/Count`), dump. Los wrappers `MEM_Buffer*` ya existen en `hal_ram.h` + `ram_pc.c`/`ram_dc.c`.

Tipos relevantes para `g_edicts`:

| Función | Aplica a |
|---|---|
| `Mem_BufferCreate(island, name, size, tag)` | Buffers **STATIC**: viven dentro de una isla (bump allocator). `g_edicts` NO aplica - no está en una isla. |
| `Mem_BufferCreateDynamic(name, size, max, tag)` | Buffers **DYNAMIC**: viven en managed heap, resizables. `g_edicts` aplica a este tipo. |
| `Mem_BufferZero(buf)` | Reemplazaría `Mem_Zero(g_edicts, ...)` en `g_spawn.c:385`. |
| `Mem_BufferData(buf)` | Reemplazaría el puntero directo `g_edicts`. |

### Interacción con este plan

| Decisión | Razón |
|---|---|
| **Game Optimizer primero, migración a buffer después** | Reducir `sizeof(edict_t)` de 912→553 B significa que cuando se migre a `Mem_BufferCreateDynamic`, el buffer será 40% más chico (553 KB vs 912 KB). Si se migra primero y luego se reduce, la reducción sería vía `Mem_BufferResize()`, que es más complejo. |
| **Este plan es prerrequisito de la migración** | La Fase B de `plan-buffer-ramcast.md` lista `g_edicts` como candidato. Hacer el Game Optimizer antes optimiza el resultado de esa migración. |
| **Las estrategias S1-S6 son ortogonales al Buffer API** | Ninguna toca el mecanismo de alocación, solo el tamaño y estructura interna de `edict_t`. No hay conflicto. |
| **Bloques externos de S1 (monsterinfo/moveinfo)** | Se alocan con `gi.TagMalloc(TAG_LEVEL)` desde managed heap. No justifica `Mem_BufferCreateDynamic` individual (128 B c/u, overhead excesivo). Se mantienen como `TagMalloc` simple. |
| **`Mem_Zero(g_edicts, ...)` en `g_spawn.c:385`** | Actualmente usa puntero directo. Al migrar a buffer en el futuro, se reemplaza por `Mem_BufferZero(buf)`. Sin impacto en este plan. |

### Qué NO cambia en este plan por el Buffer API

- La alocación de `g_edicts` sigue siendo `gi.TagMalloc(TAG_GAME)`. No se convierte a buffer en este plan.
- Las alocaciones externas de S1 (`ai_data`, `move_data`) siguen siendo `gi.TagMalloc(TAG_LEVEL)`.
- `G_FreeEdict` sigue liberando con `gi.TagFree()` los bloques externos.
- Los comandos `mem_buffers` y `mem_buffer_find` (ya implementados en `memory.c`) no se modifican - `g_edicts` no aparecerá en ellos hasta que se migre a buffer.

---

## Estrategias de optimización

### S1 - Hot/Cold Split: monsterinfo_t y moveinfo_t

Los dos sub-structs más grandes están **siempre presentes** en todo edict aunque no se usen:

| Campo | Tamaño | Solo lo usan |
|---|---|---|
| `monsterinfo_t` | ~128 B | ~20-50 monstruos del mapa |
| `moveinfo_t` | ~128 B | ~10-50 movers (doors, plats, trains) |

**Problema:** 1024 edicts × 256 B = **256 KB desperdiciados** en entidades que ni son monstruos ni movers.

#### Cambio propuesto

Eliminar ambos campos del `edict_t` y reemplazarlos por punteros:

```c
// ANTES (src/game/header/local.h)
typedef struct edict_s {
    // ... server fields ...
    moveinfo_t     moveinfo;        // ~128 B - siempre presente
    monsterinfo_t  monsterinfo;     // ~128 B - siempre presente
    // ...
};

// DESPUÉS
typedef struct edict_s {
    // ... server fields ...
    void          *move_data;       //  4 B - allocado solo si es mover
    void          *ai_data;         //  4 B - allocado solo si es monstruo
    // ...
};
```

**Ahorro:** 256 B × 1024 = **256 KB** (28% del TAG_GAME).

#### Archivos a modificar

| Archivo | Cambio |
|---|---|
| `src/game/header/local.h` | Eliminar `monsterinfo_t monsterinfo` y `moveinfo_t moveinfo` del `edict_s`, añadir `void *ai_data`, `void *move_data`. Añadir macros/funciones de acceso `MI()` y `MV()`. |
| `src/game/g_monster.c` | Cambiar `ent->monsterinfo.xxx` → `MI(ent)->xxx`. Alocar `monsterinfo_t` en cada spawn de monstruo. |
| `src/game/g_ai.c` | Cambiar `ent->monsterinfo.xxx` → `MI(ent)->xxx`. |
| `src/game/g_combat.c` | Cambiar `ent->monsterinfo.xxx` → `MI(ent)->xxx`. |
| `src/game/g_func.c` | Cambiar `ent->moveinfo.xxx` → `MV(ent)->xxx`. Alocar `moveinfo_t` en spawn de doors/plats/trains. |
| `src/game/g_misc.c` | Cambiar referencias a `monsterinfo` y `moveinfo`. |
| `src/game/g_turret.c` | Cambiar `ent->monsterinfo.xxx` → `MI(ent)->xxx`. |
| `src/game/g_weapon.c` | Cambiar referencias a `monsterinfo` si las hay. |
| `src/game/player/trail.c` | Cambiar referencias a `monsterinfo`. |
| `src/game/monster/*/*.c` (22 archivos) | Cambiar `ent->monsterinfo.xxx` → `MI(ent)->xxx`. |
| `src/game/g_utils.c` | `G_FreeEdict`: liberar `ai_data` y `move_data` antes del `Mem_Zero`. |
| `src/game/g_spawn.c` | El `memset(g_edicts, ...)` en línea 385 no requiere cambios si los bloques externos están alocados con `TAG_LEVEL` (se liberan con `gi.FreeTags(TAG_LEVEL)` en load de nivel). |
| `src/game/savegame/savegame.c` | Refactorizar `WriteEdict`/`ReadEdict` para serializar datos externos condicionalmente. Ver sección "Serialización" más abajo. |
| `src/game/savegame/tables/entfields.h` | Eliminar entradas `monsterinfo.*` (líneas 80-90) y `moveinfo.endfunc` (línea 91). |

**Macro de acceso:**

```c
// src/game/header/local.h
static inline monsterinfo_t *MI(edict_t *ent) {
    return (monsterinfo_t *)ent->ai_data;
}
static inline moveinfo_t *MV(edict_t *ent) {
    return (moveinfo_t *)ent->move_data;
}
```

**Alocación en spawn:**

```c
// En cada SP_monster_*() o SP_func_*():
void SP_monster_berserk(edict_t *self) {
    self->ai_data = gi.TagMalloc(sizeof(monsterinfo_t), TAG_LEVEL);
    memset(self->ai_data, 0, sizeof(monsterinfo_t));
    // ... init monsterinfo fields ...
}
```

**IMPORTANTE - Elección del tag de memoria:** Los bloques externalizados deben alocarse con `TAG_LEVEL` (no `TAG_GAME`). Esto es crítico: cuando se carga un nuevo nivel, `gi.FreeTags(TAG_LEVEL)` libera automáticamente todos los `monsterinfo_t`/`moveinfo_t` externos. El `memset(g_edicts, ...)` en `g_spawn.c:385` solo limpia el array base (punteros incluidos), no necesita liberar cada bloque individualmente.

Si se usara `TAG_GAME`, habría que liberar manualmente cada bloque en cada carga de nivel - propenso a leaks.

#### Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| NULL pointer si se accede a `MI(ent)` sin alocar | `assert(ent->ai_data)` en debug, o wrapper que devuelve NULL + manejo de error |
| Serialización: sistema de field table incompatible | Refactor previo de `WriteEdict`/`ReadEdict` (ver Fase 0). Bump de versión de savegame (`"YQ2-5"` → `"YQ2-6"`). |
| `G_FreeEdict` leakearía memoria externa | Liberar `ai_data` y `move_data` antes del `Mem_Zero(ed, sizeof(*ed))`. |
| `Mem_Zero` en `g_spawn.c:385` sobre todo `g_edicts[]` | No es problema: `gi.FreeTags(TAG_LEVEL)` ya liberó los bloques externos antes de llegar a esta línea. |
| `gi.TagMalloc` en spawn sin suficientes islas | Los bloques se asignan desde `ManagedHeap`, que ya tiene espacio presupuestado. Monitorear con `mem_snapshot`. |

---

### S2 - Reducir `clusternums[16]` en server-side del edict

El array `clusternums[MAX_ENT_CLUSTERS]` (16 × int = **64 B**) está embebido en `edict_t` (definido en `src/game/header/game.h:43`).

Lo usan:
- `SV_LinkEdict()` - escribe los clusters
- `SV_BuildClientFrame()` - lee los clusters para PVS

Solo es necesario para entidades **vinculadas al mundo** (linked). Entidades temporales (proyectiles con timeout corto, gibs) no necesitan estos datos.

#### Cambio propuesto

Opción A (recomendada): **Reducir `MAX_ENT_CLUSTERS`** de 16 a 8.

```c
// src/game/header/game.h
#define MAX_ENT_CLUSTERS 8   // antes 16
```

Ahorro: 32 B × 1024 = **32 KB**. Bajo riesgo - ningún mapa típico necesita 16 clusters por entidad (los mapas de Q2 no son tan detallados).

Opción B (más agresiva): **Puntero dinámico**.

```c
// En edict_s:
short num_clusters;      // antes int, ahora short (-1 = headnode)
short *clusternums;      // allocado solo si num_clusters > 0
```

Ahorro: 56 B × 1024 = **56 KB**. Riesgo medio - toca server code (`src/server/sv_world.c`).

---

### S3 - Reducir redundancia en edict_t

| Campo | Tamaño | Observación | Acción |
|---|---|---|---|
| `freetime` | 4 B | Solo se usa para cooldown de reuso | Se mantiene (S6 lo necesita). Sin ahorro en esta estrategia. |
| `timestamp` | 4 B | Solo usado en respawn de items (func_rotating) | Reducir a short o eliminar |
| `light_level` | 4 B | Obsoleto, Q2 no lo usa realmente | Eliminar |
| `style` | 4 B | Almacena areaportal number o lightstyle | Reducir a short |
| `count` | 4 B | Siempre 0-255 en la práctica | Reducir a byte |
| `sounds` | 4 B | Índice de sonidos (0-255) | Reducir a byte |
| `dmg`, `radius_dmg`, `dmg_radius` | 12 B | Muy redundantes (3 campos para daño) | Empaquetar en struct de 8 B |
| `mass` | 4 B | 10-1000 en práctica | Reducir a short |
| `speed`, `accel`, `decel` | 12 B | Mover a `moveinfo_t` (ya separado en S1) | Eliminar de edict_t si viven en moveinfo |

Ahorro estimado con estas reducciones: ~**30-40 B** por edict = ~**35 KB**.

**Impacto en `entfields.h` (savegame):** Igual que S4, los campos de S3 que están en la tabla de entidades requieren cambio de tipo:

| Campo S3 | Tipo nuevo | En `entfields.h` | Cambio |
|---|---|---|---|
| `style` | short | `{"style", FOFS(style), F_INT}` | `F_INT` → `F_SHORT` |
| `count` | byte | `{"count", FOFS(count), F_INT}` | `F_INT` → `F_BYTE` |
| `sounds` | byte | `{"sounds", FOFS(sounds), F_INT}` | `F_INT` → `F_BYTE` |
| `dmg` | short | `{"dmg", FOFS(dmg), F_INT}` | `F_INT` → `F_SHORT` |
| `mass` | short | `{"mass", FOFS(mass), F_INT}` | `F_INT` → `F_SHORT` |
| `speed` | float | `{"speed", FOFS(speed), F_FLOAT}` | Sin cambio (sigue float) |
| `accel` | float | `{"accel", FOFS(accel), F_FLOAT}` | Sin cambio (sigue float) |
| `decel` | float | `{"decel", FOFS(decel), F_FLOAT}` | Sin cambio (sigue float) |
| `timestamp` | short/eliminado | No está en entfields.h | Sin impacto |

`light_level` no está en `entfields.h` → eliminación directa sin tocar savegame.

---

### S4 - Empaquetar tipos pequeños

Campos que pueden cambiarse de `int` a tipos más pequeños sin pérdida de funcionalidad:

| Campo | Tipo actual | Tipo propuesto | Razón |
|---|---|---|---|
| `svflags` | int | short | Flags bitmask, nunca >16 bits |
| `spawnflags` | int | unsigned short | Setting de editor, máximo 16 flags |
| `viewheight` | int | short | Siempre 0-200 |
| `waterlevel` | int | byte | 0-3 |
| `watertype` | int | short | CONTENTS_* flags |
| `num_clusters` | int | short | -1 o 0-16 |
| `areanum` | int | short | -1 o 0-500 |
| `areanum2` | int | short | -1 o 0-500 |
| `ideal_yaw` | float | short (ANGLE2SHORT) | Precisión de 0.005° es suficiente |
| `yaw_speed` | float | short (fijo 0.1°/s) | Precisión 0.1° |
| `health` | int | short | -32768 .. 32767 (más que suficiente) |
| `max_health` | int | short | Idem |
| `gib_health` | int | short | Idem |
| `deadflag` | int | byte | 0-3 (DEAD_NO, DEAD_DYING, DEAD_DEAD, DEAD_RESPAWNABLE) |
| `takedamage` | int | byte | qboolean-like (0, 1, 2 DAMAGE_*) |
| `show_hostile` | float | byte | 0.0 / 1.0 o timer en segundos (1B = 255s) |
| `style` | int | byte | 0-255 |

**Advertencia:** Los cambios de tipo en campos que aparecen en `entfields.h` (savegame) requieren actualizar la entrada en la tabla de campos (ej. `F_INT` → `F_SHORT` o `F_BYTE`). El sistema de savegame usa `WriteStruct`/`ReadStruct` que serializa los campos según su tipo declarado en la tabla, no según el tipo C real - si se cambia el tipo C sin cambiar la tabla, el savegame escribe/lee datos corruptos.

Campos en `entfields.h` afectados por S4:
- `spawnflags` → `F_SHORT` en vez de `F_INT`
- `health` → `F_SHORT` en vez de `F_INT`
- `count` → `F_BYTE` en vez de `F_INT`
- `sounds` → `F_SHORT` o `F_BYTE`
- `style` → `F_BYTE` en vez de `F_INT`
- `dmg` → `F_SHORT` en vez de `F_INT`
- `mass` → `F_SHORT` en vez de `F_INT`

Campos que NO están en `entfields.h` (no afectan savegame, cambio directo): `svflags`, `viewheight`, `waterlevel`, `watertype`, `num_clusters`, `areanum`, `areanum2`, `ideal_yaw`, `yaw_speed`, `max_health`, `gib_health`, `deadflag`, `takedamage`, `show_hostile`.

Ahorro potencial: ~**36 B** por edict = **36 KB** (considerando que muchos ya se compensan con padding).

#### Conversión float→short: requiere macros en cada callsite

`ideal_yaw` y `yaw_speed` pasan de `float` a `short`. No basta cambiar el tipo en el struct - cada acceso necesita macros de empaquetado:

```c
// src/game/header/local.h - macros de conversión ángulo↔short
#define ANGLE2SHORT(x)  ((short)((x) * (65536.0f / 360.0f)))
#define SHORT2ANGLE(x)  ((float)(x) * (360.0f / 65536.0f))
```

**Todos los callsites** que leen/escriben estos campos deben actualizarse:

| Campo | Escritura (antes) | Escritura (después) | Lectura (antes) | Lectura (después) |
|---|---|---|---|---|
| `ideal_yaw` | `ent->ideal_yaw = 90.0f;` | `ent->ideal_yaw = ANGLE2SHORT(90.0f);` | `float y = ent->ideal_yaw;` | `float y = SHORT2ANGLE(ent->ideal_yaw);` |
| `yaw_speed` | `ent->yaw_speed = 20.0f;` | `ent->yaw_speed = ANGLE2SHORT(20.0f);` | `float s = ent->yaw_speed;` | `float s = SHORT2ANGLE(ent->yaw_speed);` |

Archivos afectados (accesos a `ideal_yaw` y/o `yaw_speed`):
- `src/game/g_ai.c` (~15 callsites)
- `src/game/g_phys.c` (~5 callsites)
- `src/game/g_monster.c` (~5 callsites)
- `src/game/g_combat.c` (~3 callsites)
- `src/game/g_misc.c` (~3 callsites)
- `src/game/monster/*/*.c` (~2 c/u × 22 archivos ≈ 44 callsites)
- `src/game/g_func.c` (~2 callsites)

**Total estimado: ~75 callsites** que requieren `ANGLE2SHORT()` o `SHORT2ANGLE()`.

**Estrategia de reemplazo:** No hacer búsqueda ciega `float`→`short` en estos archivos. En su lugar:
1. Cambiar el tipo en el struct primero - el compilador emitirá warnings en cada asignación/lectura con tipo incorrecto.
2. Resolver warnings uno por uno, añadiendo la macro de conversión adecuada según si es escritura o lectura.
3. Esto garantiza que ningún callsite se escape sin la conversión.

---

### S5 - Convertir función-pointer table

Actualmente `edict_t` tiene **7 punteros a función** (28 B) y `monsterinfo_t` tiene **10** (40 B). En total: 68 B por entidad en punteros. Para S1, los de monsterinfo se mueven al alloc separado. Los 7 de edict_t:

```c
void (*prethink)(edict_t *);
void (*think)(edict_t *);
void (*blocked)(edict_t *, edict_t *);
void (*touch)(edict_t *, edict_t *, cplane_t *, csurface_t *);
void (*use)(edict_t *, edict_t *, edict_t *);
void (*pain)(edict_t *, edict_t *, float, int);
void (*die)(edict_t *, edict_t *, int);
```

**Idea:** Reemplazar con un solo `uint8_t think_id` que indexe una tabla global de funciones. Pero cambiar TODOS los callsites (`ent->think = SP_something;`) es extremadamente invasivo.

**Recomendación:** NO hacer por ahora. Solo mencionarlo como optimización futura.

---

### S6 - Free-list en vez de `freetime` + scan lineal

Actualmente `G_FindFreeEdict()` escanea linealmente buscando `!inuse` con política de cooldown via `freetime`. Esto:
1. Requiere el campo `freetime` (4 B por edict)
2. Escanea O(n) en cada spawn

**Cambio:** Mantener linked list simple de slots libres con cooldown de 2 colas.

```c
// src/game/g_utils.c
static edict_t *free_edict_list_hot;   // freed recently, skip
static edict_t *free_edict_list_cold;  // available for reuse

// G_FreeEdict():
ed->freetime = level.time;             // mantener como float para cooldown
ed->next_free = free_edict_list_hot;
free_edict_list_hot = ed;

// Before G_FindFreeEdict - move off-cooldown from hot to cold:
static void FreeList_Recirculate(void)
{
    edict_t **prev = &free_edict_list_hot;
    edict_t *e = free_edict_list_hot;
    while (e) {
        if ((level.time - e->freetime) > 0.5f) {
            *prev = e->next_free;
            e->next_free = free_edict_list_cold;
            free_edict_list_cold = e;
            e = *prev;
        } else {
            prev = &e->next_free;
            e = e->next_free;
        }
    }
}

// G_FindFreeEdict():
FreeList_Recirculate();
edict_t *e = free_edict_list_cold;
if (e) {
    free_edict_list_cold = e->next_free;
    G_InitEdict(e);
    return e;
}
// fallback: scan + expand como antes
```

Ahorro: El campo `freetime` se mantiene (necesario para el cooldown de 0.5s). Sin embargo conviene migrar a free-list por la mejora de rendimiento O(1) en el caso común. El ahorro de memoria real viene de S3 combinado con S6.

---

## Resumen de ahorros

| Estrategia | Ahorro por edict | Ahorro total (1024) | Esfuerzo | Riesgo |
|---|---|---|---|---|
| **S1** Hot/cold monster+move | 256 B | **256 KB** | Alto | Medio-Alto |
| **S2a** Reducir MAX_ENT_CLUSTERS 16→8 | 32 B | **32 KB** | Bajo | Bajo |
| **S2b** Clusternums dinámico | ~56 B | **56 KB** | Medio | Medio |
| **S3** Eliminar/reducir campos redundantes | ~35 B | **35 KB** | Bajo-Medio | Bajo |
| **S4** Empaquetar tipos | ~36 B | **36 KB** | Medio | Bajo-Medio |
| **S6** Free-list (mejora perf, no memoria) | 0 B | **0 KB** | Bajo | Bajo |
| **Total real S1+S2a+S3+S4** | **~359 B** | **~359 KB** | | |

Resultado: **sizeof(edict_t) ≈ 553 B**, g_edicts[1024] ≈ **553 KB** (vs 912 KB actual).

---

## Dependencias entre estrategias

```
S2a (reducir MAX_ENT_CLUSTERS)
  └── independiente

S3 (eliminar campos redundantes)
  └── independiente (pero S6 comparte freetime - coordinar)

S4 (empaquetar tipos)
  └── algunas entradas en entfields.h deben sincronizarse con savegame
  └── independiente de S1

S6 (free-list)
  └── independiente

S1 (hot/cold monster+move)
  └── BLOQUEADA por el sistema de savegame actual
  └── depende de: Fase 0 (refactor savegame)
  └── depende de: S3+S4 completados (reduce la churn de cambios en S1)
```

**Orden recomendado:** Fase 0 → Fase 1 → Fase 2, con Fase 0 como prerequisito de S1.

---

## Arquitectura del sistema de savegame (crítico para S1)

### Cómo funciona actualmente

El savegame en `src/game/savegame/savegame.c` serializa entidades usando un sistema declarativo de **field tables**:

```
entfields.h ──→ field_t entfields[] ──→ structdef_t sd_ent { sizeof(edict_t) }
                                              │
                                    WriteStruct(f, ent, &temp, &sd_ent)
                                    ReadStruct(f, ent, &sd_ent)
```

1. **`entfields.h`** (92 líneas): Define qué campos del `edict_t` se serializan, con su offset (`FOFS()`) y tipo (`F_INT`, `F_FLOAT`, `F_LSTRING`, `F_EDICT`, `F_FUNCTION`, `F_MMOVE`, `F_ITEM`).

2. **`fplist_ent`**: Tabla de function pointers que mapea nombres de función a punteros (para `F_FUNCTION` y `F_MMOVE`). Contiene entradas como `FOFS(monsterinfo.stand)`, `FOFS(monsterinfo.idle)`, ..., `FOFS(moveinfo.endfunc)`.

3. **`WriteStruct`**: Copia el struct a un temporal, hace conversiones in-place (ej. punteros → longitudes/índices), y escribe el struct como **raw bytes**.

4. **`ReadStruct`**: Lee raw bytes, restaura punteros desde nombres serializados.

5. **Validación de tamaño**: `ReadLevel` (línea 1343) verifica `if (i != sizeof(edict_t))` - si el tamaño cambió, rechaza el savegame.

### Por qué S1 rompe este sistema directamente

1. **`entfields.h` líneas 80-91**: Contiene 12 entradas que usan `FOFS(monsterinfo.stand)`, `FOFS(monsterinfo.idle)`, ..., `FOFS(moveinfo.endfunc)`. Si `monsterinfo_t` y `moveinfo_t` dejan de ser campos del struct, estos offsets no compilan (el compilador no encuentra `edict_s::monsterinfo`).

2. **`fplist_ent`**: Las entradas `fpentries_ent` (líneas 178-188) referencian offsets dentro de `monsterinfo` y `moveinfo`. También rompen.

3. **`WriteStruct`/`ReadStruct` raw bytes**: No soportan campos condicionales - el struct se escribe completo, byte por byte. Si el struct ahora mide menos (por los punteros), los datos de monsterinfo/moveinfo se pierden.

### Estrategia de refactorización del savegame para S1

La solución es **reescribir `WriteEdict` y `ReadEdict` para manejar los datos externos manualmente**, manteniendo el sistema de field table solo para el struct base:

```c
// src/game/savegame/savegame.c

// ===== CAMBIOS EN entfields.h =====
// ELIMINAR estas 12 líneas (80-91):
//   {"stand", FOFS(monsterinfo.stand), F_FUNCTION, FFL_NOSPAWN},
//   {"idle", FOFS(monsterinfo.idle), F_FUNCTION, FFL_NOSPAWN},
//   ... (10 líneas de monsterinfo) ...
//   {"endfunc", FOFS(moveinfo.endfunc), F_FUNCTION, FFL_NOSPAWN},
//   {"currentmove", FOFS(monsterinfo.currentmove), F_MMOVE, FFL_NOSPAWN},

// ===== CAMBIOS EN fpentries_ent (líneas 178-188) =====
// ELIMINAR las 11 entradas de monsterinfo.* y moveinfo.*

// ===== WRITEEDICT REWRITE =====
static void WriteEdict(FILE *f, const edict_t *ent)
{
    edict_t temp;
    temp = *ent;
    temp.client = NULL;

    // Struct base (sin monsterinfo/moveinfo - ahora incluye punteros void*)
    WriteStruct(f, ent, &temp, &sd_ent);

    // Datos externos: monsterinfo
    byte has_ai = (ent->ai_data != NULL) ? 1 : 0;
    sg_fwrite(&has_ai, 1, f);

    if (has_ai)
    {
        // Guardar function pointers como nombres (misma lógica que WriteField1)
        monsterinfo_t mi_temp;
        memcpy(&mi_temp, ent->ai_data, sizeof(monsterinfo_t));

        // Convertir function pointers a índices
        for (int i = 0; i < LENGTH(fpentries_mi); i++) {
            void **fpp = (void **)((byte *)&mi_temp + fpentries_mi[i].offset);
            WriteField1(*fpp, fpentries_mi[i].fplist, (byte *)fpp);
        }
        // Convertir mmove pointer
        WriteField1(mi_temp.currentmove, &fnlist_mi_move, (byte *)&mi_temp.currentmove);

        sg_fwrite(&mi_temp, sizeof(monsterinfo_t), f);

        // Escribir nombres de funciones y mmove
        for (int i = 0; i < LENGTH(fpentries_mi); i++) {
            void *fp = *((void **)((byte *)ent->ai_data + fpentries_mi[i].offset));
            WriteField2(fp, fpentries_mi[i].fplist, f);
        }
        WriteField2(((monsterinfo_t *)ent->ai_data)->currentmove, &fnlist_mi_move, f);
    }

    // Datos externos: moveinfo
    byte has_move = (ent->move_data != NULL) ? 1 : 0;
    sg_fwrite(&has_move, 1, f);

    if (has_move)
    {
        moveinfo_t mv_temp;
        memcpy(&mv_temp, ent->move_data, sizeof(moveinfo_t));

        // Convertir endfunc pointer
        WriteField1(mv_temp.endfunc, &fnlist_mv_end, (byte *)&mv_temp.endfunc);

        sg_fwrite(&mv_temp, sizeof(moveinfo_t), f);

        // Escribir nombre de endfunc
        WriteField2(((moveinfo_t *)ent->move_data)->endfunc, &fnlist_mv_end, f);
    }
}

// ===== READEDICT REWRITE =====
static void ReadEdict(FILE *f, edict_t *ent)
{
    // Struct base
    ReadStruct(f, ent, &sd_ent);

    // Datos externos: monsterinfo
    byte has_ai;
    sg_fread(&has_ai, 1, f);

    if (has_ai)
    {
        ent->ai_data = gi.TagMalloc(sizeof(monsterinfo_t), TAG_LEVEL);
        sg_fread(ent->ai_data, sizeof(monsterinfo_t), f);

        // Restaurar function pointers y mmove
        for (int i = 0; i < LENGTH(fpentries_mi); i++) {
            void **fpp = (void **)((byte *)ent->ai_data + fpentries_mi[i].offset);
            ReadField(*fpp, fpentries_mi[i].fplist, f, (byte *)fpp);
        }
        ReadField(((monsterinfo_t *)ent->ai_data)->currentmove, &fnlist_mi_move,
                  f, (byte *)&((monsterinfo_t *)ent->ai_data)->currentmove);
    }

    // Datos externos: moveinfo
    byte has_move;
    sg_fread(&has_move, 1, f);

    if (has_move)
    {
        ent->move_data = gi.TagMalloc(sizeof(moveinfo_t), TAG_LEVEL);
        sg_fread(ent->move_data, sizeof(moveinfo_t), f);

        // Restaurar endfunc
        ReadField(((moveinfo_t *)ent->move_data)->endfunc, &fnlist_mv_end,
                  f, (byte *)&((moveinfo_t *)ent->move_data)->endfunc);
    }
}
```

**Nuevas tablas necesarias** (para externalizar las referencias de function pointers):

Actualmente `fplist_ent` tiene una sola lista de entries para todo el edict. Necesitamos **separar** las entries de monsterinfo y moveinfo en sus propias listas:

```c
// Tabla de function pointers de monsterinfo (antes parte de fplist_ent)
static const fptrEntry_t fpentries_mi[] = {
    {FOFS(stand), &fnlist_mi_stand},
    {FOFS(idle), &fnlist_mi_idle},
    {FOFS(search), &fnlist_mi_search},
    {FOFS(walk), &fnlist_mi_walk},
    {FOFS(run), &fnlist_mi_run},
    {FOFS(melee), &fnlist_mi_melee},
    {FOFS(attack), &fnlist_mi_attack},
    {FOFS(checkattack), &fnlist_mi_checkattack},
    {FOFS(dodge), &fnlist_mi_dodge},
    {FOFS(sight), &fnlist_mi_sight},
};
// NOTA: Los offsets ahora son relativos a monsterinfo_t, no a edict_t.
//       Cambiar FOFS macro para aceptar un tipo base, o calcular offset manualmente.

// Tabla separada para moveinfo endfunc
static const fptrEntry_t fpentries_mv[] = {
    {offsetof(moveinfo_t, endfunc), &fnlist_mv_end},
};

// Tabla para mmove en monsterinfo
static const fptrList_t fnlist_mi_move = {
    mmentries, ARREND(mmentries)
};
```

**Bump de versión de savegame:**

```c
// src/game/savegame/savegame.c
#define SAVEGAME_VER "YQ2-6"  // antes "YQ2-5"
```

---

## Compatibilidad con server code

El server code (`src/server/`) accede al `edict_t` solo hasta el campo `owner`. El server **nunca** toca `monsterinfo` ni `moveinfo`. Los cambios S1, S3, S4 no afectan al servidor.

El server usa el macro `EDICT_NUM(n)` para indexar:
```c
#define EDICT_NUM(n) ((edict_t *)((byte *)ge->edicts + ge->edict_size * (n)))
```

Que depende de `ge->edict_size = sizeof(edict_t)` - verificar que `globals.edict_size` se actualiza correctamente con el nuevo tamaño.

La definición de `edict_t` que ve el server es la de `src/game/header/game.h:75-98` (stub con solo campos server-side hasta `owner`). Esta definición NO incluye `monsterinfo` ni `moveinfo` (nunca los tuvo), por lo que S1 no la afecta.

No se esperan problemas porque el server nunca accede a campos más allá de `owner`.

---

## Plan de implementación por fases

### Fase 0 - Preparar savegame para S1 (BLOQUEANTE)

**Objetivo:** Refactorizar `WriteEdict`/`ReadEdict` para soportar datos externos condicionales, SIN tocar el struct `edict_t` todavía. Validar que save/load funciona idéntico.

1. Separar `fpentries_ent` en tres tablas: `fpentries_base`, `fpentries_mi`, `fpentries_mv`.
2. Reimplementar `WriteEdict`: escribir base con `WriteStruct`, luego escribir `monsterinfo` y `moveinfo` como bloques condicionales externos (aunque todavía estén embebidos en el struct).
3. Reimplementar `ReadEdict`: leer base con `ReadStruct`, luego leer bloques externos condicionales.
4. Remover entradas de `monsterinfo.*` y `moveinfo.*` de `entfields.h`.
5. Bump savegame version `"YQ2-5"` → `"YQ2-6"`.
6. **Antes de continuar:** Build PC, probar save/load en varios mapas. Verificar que `sizeof(edict_t)` no cambió (el check de tamaño sigue pasando). Los saves viejos `YQ2-5` ya no cargan (esperado).

**Verificación:**
```bash
./mkdc pc --debug
./mkdc runpc +map base1
# Jugar, save, load. Verificar que monstruos y movers se restauran correctamente.
```

### Fase 1 - Quick wins (bajo riesgo, sin dependencia de Fase 0)

1. **S2a:** `s/#define MAX_ENT_CLUSTERS 16/#define MAX_ENT_CLUSTERS 8/` en `src/game/header/game.h:43`
2. **S3:** Eliminar `light_level`, reducir `timestamp` a short, reducir `style` a byte.
3. **S4:** Reducir tipos (ver tabla en S4). **Precaución:** Los campos que aparecen en `entfields.h` deben actualizar su entrada (`F_INT` → `F_SHORT`/`F_BYTE`).
4. **S6:** Free-list con 2 colas (hot/cold).

**Verificación:** Build PC debug+release, jugar un mapa, verificar que no hay crashes ni comportamientos extraños. Comparar `sizeof(edict_t)` y `mem_snapshot`.

### Fase 2 - Hot/Cold split (depende de Fase 0 y Fase 1)

1. Crear `MI()` y `MV()` en `src/game/header/local.h`.
2. Eliminar `monsterinfo_t monsterinfo` y `moveinfo_t moveinfo` de `edict_s`.
3. Añadir `void *ai_data; void *move_data;` a `edict_s`.
4. En cada `SP_monster_*()`: alocar `monsterinfo_t` con `gi.TagMalloc(sizeof(monsterinfo_t), TAG_LEVEL)`.
5. En cada `SP_func_*()` (door, plat, button, train, water, etc.): alocar `moveinfo_t` con `gi.TagMalloc(sizeof(moveinfo_t), TAG_LEVEL)`.
6. `G_FreeEdict`: liberar `ai_data` y `move_data` con `gi.TagFree()` antes del `Mem_Zero`.
7. Reemplazo masivo: `ent->monsterinfo.` → `MI(ent)->` en ~15 archivos (~100+ ocurrencias).
8. Reemplazo masivo: `ent->moveinfo.` → `MV(ent)->` en ~3 archivos (~100+ ocurrencias).
9. Actualizar `WriteEdict`/`ReadEdict` para usar los punteros reales en vez de los campos embebidos (el template de Fase 0 ya lo soporta).
10. Actualizar `fpentries_mi` y `fpentries_mv` para usar `offsetof(monsterinfo_t, ...)` en vez de `FOFS(monsterinfo....)`.
11. **`G_InitEdict`:** Inicializar explícitamente `ai_data = NULL; move_data = NULL;`. Aunque `Mem_Zero(g_edicts, ...)` en carga de nivel y `G_FreeEdict` cubren la mayoría de casos, cuando `G_SpawnOptional` expande `num_edicts` sin pasar por free-list, los slots nuevos solo reciben `G_InitEdict` (que no zeroea). Sin esta inicialización, los punteros contendrían basura en esos slots, causando crashes en `G_FreeEdict` al intentar `gi.TagFree(basura)` o en savegame al leer `ai_data != NULL`.

    ```c
    // src/game/g_utils.c
    void G_InitEdict(edict_t *e)
    {
        e->inuse = true;
        e->classname = "noclass";
        e->gravity = 1.0;
        e->s.number = e - g_edicts;
        e->ai_data = NULL;    // S1: safety net
        e->move_data = NULL;  // S1: safety net
    }
    ```

**Estimación de ocurrencias a modificar:**

| Archivo | `monsterinfo` | `moveinfo` |
|---|---|---|
| `src/game/g_monster.c` | ~40 | 0 |
| `src/game/g_ai.c` | ~20 | 0 |
| `src/game/g_combat.c` | ~10 | 0 |
| `src/game/g_func.c` | 0 | ~60 |
| `src/game/g_misc.c` | ~5 | ~10 |
| `src/game/g_turret.c` | ~5 | 0 |
| `src/game/g_weapon.c` | ~5 | 0 |
| `src/game/player/trail.c` | ~2 | 0 |
| `src/game/savegame/savegame.c` | cambia lógica | cambia lógica |
| `src/game/monster/*/*.c` (22 archivos) | ~2 c/u | 0 |
| **Total** | **~130** | **~70** |

**Verificación:** Build PC, cargar cada mapa del juego base, verificar que monstruos y movers funcionan. Probar save/load. Probar deathmatch con 4 bots.

### Fase 3 - Empaquetado fino (opcional)

1. Convertir `clusternums` a puntero dinámico (S2b).
2. Evaluar si conviene la tabla de function-pointers (S5).

### Fase 4 - Validación en Dreamcast

1. Build Dreamcast, probar en emulador y hardware.
2. Monitorear `mem_snapshot` antes/después.
3. Benchmarks de rendimiento (el struct más pequeño = mejor cache).

---

## Alineación en SH-4 (Dreamcast)

SH-4 requiere accesos alineados: cada tipo debe estar en una dirección múltiplo de su tamaño. Ej: `short` en boundary de 2 bytes, `int`/`float` en boundary de 4 bytes. x86 es tolerante a unaligned (solo penaliza rendimiento), pero en Dreamcast un acceso no alineado **crashea** con excepción de hardware.

### Qué significa esto para S3 y S4

El compilador (sh-elf-gcc) inserta padding automáticamente para mantener la alineación, pero al empaquetar `int`→`short` y `int`→`byte` puede que:

1. **El ahorro real sea menor al estimado** porque los bytes/shorts dejan "huecos" de padding que no se aprovechan.
2. **Reordenar campos manualmente mejora el empaquetado**, pero hay límites: mover campos sin romper la alineación de los `float`/`int`/punteros que siguen.

### Reglas prácticas

| Regla | Ejemplo |
|---|---|
| Agrupar `byte` y `short` juntos al final del struct | Minimiza padding entre tipos grandes y chicos |
| No usar `__attribute__((packed))` en SH-4 | Genera accesos unaligned → crashea en hardware |
| `float` siempre en offset múltiplo de 4 | Si hay un `byte` antes, el compilador inserta 3 B de padding |
| `short` siempre en offset múltiplo de 2 | Si hay un `byte` antes, 1 B de padding |
| Punteros siempre en offset múltiplo de 4 | Igual que float |
| Verificar con `sizeof(edict_t)` real post-cambios | `printf("%zu\n", sizeof(edict_t))` en init para confirmar ahorro real |

### Estimación ajustada con padding

El ahorro de S4 (~36 B/edict) asume empaquetado ideal. Con padding realista de SH-4, el ahorro neto será ~**20-26 B/edict**. Esto es normal y no invalida la optimización - 20-26 KB sigue siendo un ahorro significativo en un sistema con solo 16 MB de RAM.

### Verificación en Dreamcast

```c
// Añadir temporalmente en G_InitEdict o en la carga del juego:
Com_Printf("sizeof(edict_t) = %zu (esperado ~553-580)\n", sizeof(edict_t));

// Verificar offsets de campos críticos:
#define PRINT_OFFSET(field) Com_Printf("  offset %-20s = %zu\n", #field, offsetof(edict_t, field))
PRINT_OFFSET(moveinfo);   // antes del cambio, ~760
PRINT_OFFSET(monsterinfo); // antes del cambio, ~888
```

---

## Verificación y testing

```bash
# 1. Build PC debug (que tiene metrics)
./mkdc pc --debug

# 2. Correr con un benchmark
./mkdc runpc --debug +map base1 +set cl_metrics_mem 1

# 3. Comparar mem_snapshot antes/después
# Buscar TAG_GAME en la salida de métricas

# 4. Probar save/load
./mkdc runpc +map base1 +save test
./mkdc runpc +load test

# 5. Probar deathmatch con bots (si se tienen)
./mkdc runpc +map q2dm1 +set deathmatch 1 +set maxclients 4 +set bot_enable 1

# 6. Probar mapas complejos
for map in base1 base2 base3 fact1 fact2 fact3 jail1 jail2 jail3 mines1 \
            mines2 mines3 power1 power2 power3 ware1 ware2 ware3; do
    ./mkdc runpc +map $map
done
```
