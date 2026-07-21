# Plan: Game Memory Optimizer (TAG_GAME / g_edicts)

## Contexto

`TAG_GAME` consume ~900 KB en memoria ramcast. >97% corresponde a un único array:
`g_edicts[1024]` — **912 KB** (sizeof(edict_t) ≈ 912 bytes).

El resto (~4 KB) es `game.clients[4]`.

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
// g_utils.c:572
if (!e) gi.error("G_Spawn: no free edicts");
```

Reducir maxentities de 1024 → 512 deja solo ~200 slots libres tras cargar mapa. 4 jugadores pueden agotarlos en segundos. **No es seguro reducir el array completo.**

## La solución: reducir sizeof(edict_t), no la cantidad

Cada slot desperdicia ~912 B aunque esté vacío. La estrategia correcta es **reducir el tamaño del struct** mediante hot/cold split y empaquetado.

---

## Estrategias de optimización

### S1 — Hot/Cold Split: monsterinfo_t y moveinfo_t

Los dos sub-structs más grandes están **siempre presentes** en todo edict aunque no se usen:

| Campo | Tamaño | Solo lo usan |
|---|---|---|
| `monsterinfo_t` | ~128 B | ~20-50 monstruos del mapa |
| `moveinfo_t` | ~128 B | ~10-50 movers (doors, plats, trains) |

**Problema:** 1024 edicts × 256 B = **256 KB desperdiciados** en entidades que ni son monstruos ni movers.

#### Cambio propuesto

Eliminar ambos campos del `edict_t` y reemplazarlos por punteros:

```c
// ANTES (local.h)
typedef struct edict_s {
    // ... server fields ...
    moveinfo_t     moveinfo;        // 128 B — siempre presente
    monsterinfo_t  monsterinfo;     // 128 B — siempre presente
    // ...
};

// DESPUÉS
typedef struct edict_s {
    // ... server fields ...
    void          *move_data;       //  4 B — allocado solo si es mover
    void          *ai_data;         //  4 B — allocado solo si es monstruo
    // ...
};
```

**Ahorro:** 256 B × 1024 = **256 KB** (28% del TAG_GAME).

#### Archivos a modificar

| Archivo | Cambio |
|---|---|
| `yquake2/src/game/header/local.h` | Eliminar `monsterinfo_t` y `moveinfo_t` del `edict_s`, añadir `void *ai_data`, `void *move_data` |
| `yquake2/src/game/g_local.h` o `local.h` | Añadir funciones de acceso: `monsterinfo_t *MI(edict_t *)`, `moveinfo_t *MV(edict_t *)` |
| `yquake2/src/game/g_monster.c` | Cambiar `ent->monsterinfo.xxx` → `MI(ent)->xxx`. Alocar `monsterinfo_t` en cada spawn de monstruo |
| `yquake2/src/game/g_spawn.c` | Alocar `monsterinfo_t` y `moveinfo_t` en las funciones `SPAWN_monster_*()` y `SPAWN_func_*()` |
| `yquake2/src/game/g_func.c` | Cambiar `ent->moveinfo.xxx` → `MV(ent)->xxx`. Alocar `moveinfo_t` en spawn de doors/plats/trains |
| `yquake2/src/game/g_utils.c` | No requiere cambios (no accede a estos campos directamente) |
| `yquake2/src/game/g_misc.c` | Cambiar referencias a `monsterinfo` si las hay |
| `yquake2/src/game/savegame/savegame.c` | Actualizar `WriteEdict` / `ReadEdict` para serializar los punteros |

**Macro de acceso conveniente:**

```c
// local.h
#define monsterinfo(ent)  *(monsterinfo_t *)((ent)->ai_data)
#define moveinfo(ent)     *(moveinfo_t *)((ent)->move_data)
```

O con check de NULL:

```c
static inline monsterinfo_t *MI(const edict_t *ent) {
    return (monsterinfo_t *)ent->ai_data;
}
static inline moveinfo_t *MV(const edict_t *ent) {
    return (moveinfo_t *)ent->move_data;
}
```

**Alocación en spawn:**

```c
// En SPAWN_monster_berserk() y similares:
void SP_monster_berserk(edict_t *self) {
    self->ai_data = gi.TagMalloc(sizeof(monsterinfo_t), TAG_LEVEL);
    memset(self->ai_data, 0, sizeof(monsterinfo_t));
    // ... init monsterinfo fields ...
}
```

#### Riesgos y mitigaciones

| Riesgo | Mitigación |
|---|---|
| NULL pointer si se accede a `MI(ent)` sin alocar | Macro inline con `assert(ent->ai_data)` en debug, o wrapper que devuelve NULL |
| Serialización: write/read de savegames | `WriteEdict` escribe `ai_data != NULL` como flag; `ReadEdict` aloca si flag=1 |
| `memcpy` o `memset` sobre edict entero | Buscar `memset(g_edicts, ...)` en `g_spawn.c:385` — no debe copiar los datos separados |

---

### S2 — Externalizar `clusternums[16]`

El array `clusternums[MAX_ENT_CLUSTERS]` (16 × int = **64 B**) está embebido en `edict_t`.

Lo usan:
- `SV_LinkEdict()` — escribe los clusters
- `SV_BuildClientFrame()` — lee los clusters para PVS

Solo es necesario para entidades **vinculadas al mundo** (linked). Entidades temporales (proyectiles con timeout corto, gibs) no necesitan estos datos.

#### Cambio propuesto

Opción A (recomendada): **Reducir `MAX_ENT_CLUSTERS`** de 16 a 8.

```c
// shared.h o game.h
#define MAX_ENT_CLUSTERS 8   // antes 16
```

Ahorro: 32 B × 1024 = **32 KB**. Bajo riesgo — ningún mapa típico necesita 16 clusters por entidad (los mapas de Q2 no son tan detallados).

Opción B (más agresiva): **Puntero dinámico**.

```c
// En edict_s:
short num_clusters;      // antes int, ahora short (-1 = headnode)
short *clusternums;      // allocado solo si num_clusters > 0
```

Ahorro: 56 B × 1024 = **56 KB**. Riesgo medio — toca server code.

---

### S3 — Reducir redundancia en edict_t

| Campo | Tamaño | Observación | Acción |
|---|---|---|---|
| `freetime` | 4 B | Solo se usa para cooldown de reuso | Eliminar, usar free-list simple |
| `timestamp` | 4 B | Solo usado en respawn de items (func_rotating) | Reducir a short o eliminar |
| `light_level` | 4 B | Obsoleto, Q2 no lo usa realmente | Eliminar |
| `style` | 4 B | Almacena areaportal number o lightstyle | Reducir a short |
| `count` | 4 B | Siempre 0-255 en la práctica | Reducir a byte |
| `sounds` | 4 B | Índice de sonidos (0-255) | Reducir a byte |
| `dmg`, `radius_dmg`, `dmg_radius` | 12 B | Muy redundantes (3 campos para daño) | Empaquetar en struct de 8 B |
| `mass` | 4 B | 10-1000 en práctica | Reducir a short |
| `gravity` | 4 B | 0.0-1.0 o entero 1.0 | Reducir a float (mantener) |
| `speed`, `accel`, `decel` | 12 B | Mover a `moveinfo_t` (ya separado en S1) | Eliminar de edict_t si viven en moveinfo |

Ahorro estimado con estas reducciones: ~**30-40 B** por edict = ~**35 KB**.

---

### S4 — Empaquetar tipos pequeños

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

Ahorro potencial: ~**36 B** por edict = **36 KB** (considerando que muchos ya se compensan con padding).

---

### S5 — Convertir función-pointer table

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

### S6 — Free-list en vez de `freetime` + scan lineal

Actualmente `G_FindFreeEdict()` escanea linealmente buscando `!inuse && freetime > 0.5`. Esto:
1. Requiere el campo `freetime` (4 B por edict)
2. Escanea O(n) en cada spawn

**Cambio:** Mantener linked list simple de slots libres.

```c
// Variable global en g_utils.c
static edict_t *free_edict_list;

// G_FreeEdict():
ent->next_free = free_edict_list;
free_edict_list = ent;

// G_FindFreeEdict():
e = free_edict_list;
if (e) {
    free_edict_list = e->next_free;
    G_InitEdict(e);
    return e;
}
// Si no hay libres, crecer num_edicts
```

Ahorro: **4 B** por edict (elimina `freetime`). Además acelera `G_Spawn()`.

Riesgo: La política de cooldown (evitar reusar slots freed hace <0.5s para prevenir morphing) se pierde. Para compensar, mantener la free-list pero con 2 colas: "hot" (liberado hace poco, no reusar aún) y "cold" (disponible).

---

## Resumen de ahorros

| Estrategia | Ahorro por edict | Ahorro total (1024) | Esfuerzo | Riesgo |
|---|---|---|---|---|
| **S1** Hot/cold monster+move | 256 B | **256 KB** | Alto | Medio |
| **S2a** Reducir MAX_ENT_CLUSTERS 16→8 | 32 B | **32 KB** | Bajo | Bajo |
| **S2b** Clusternums dinámico | ~56 B | **56 KB** | Medio | Medio |
| **S3** Eliminar campos redundantes | ~35 B | **35 KB** | Bajo | Bajo |
| **S4** Empaquetar tipos | ~36 B | **36 KB** | Medio | Bajo-Medio |
| **S6** Free-list (eliminar freetime) | 4 B | **4 KB** | Bajo | Bajo |
| **Total S1+S2a+S3+S4+S6** | **~363 B** | **~371 KB** | | |

Resultado: **sizeof(edict_t) ≈ 549 B**, g_edicts[1024] ≈ **549 KB** (vs 912 KB actual).

---

## Dependencias entre estrategias

```
S2a (reducir MAX_ENT_CLUSTERS)
  └── independiente

S3 (eliminar campos redundantes)
  └── independiente

S4 (empaquetar tipos)
  └── independiente

S6 (free-list)
  └── independiente

S1 (hot/cold monster+move)
  └── top-level, modificar cada SPAWN_*
  └── depende de: savegame serialization (S7)
```

Se pueden implementar en paralelo excepto S1 que es más compleja.

---

## Plan de implementación por fases

### Fase 1 — Quick wins (bajo riesgo, medible de inmediato)

1. **S2a:** `s/#define MAX_ENT_CLUSTERS 16/#define MAX_ENT_CLUSTERS 8/` en `game.h`
2. **S3:** Eliminar `light_level`, `timestamp`, reducir `style` a byte
3. **S4:** Reducir tipos: `svflags`→short, `waterlevel`→byte, `deadflag`→byte, `takedamage`→byte, `viewheight`→short, `areanum/areanum2`→short
4. **S6:** Free-list simple (sin freetime)

**Verificación:** Build PC debug+release, jugar un mapa, verificar que no hay crashes ni comportamientos extraños. Comparar `sizeof(edict_t)` y `mem_snapshot`.

### Fase 2 — Hot/Cold split (el gran cambio)

1. Crear `monsterinfo_t *MI(edict_t *)` y `moveinfo_t *MV(edict_t *)` en `local.h`
2. Eliminar `monsterinfo_t monsterinfo` y `moveinfo_t moveinfo` de `edict_s`
3. Añadir `void *ai_data; void *move_data;` a `edict_s`
4. En cada `SPAWN_monster_*()`: alocar `monsterinfo_t` con `gi.TagMalloc(sizeof(monsterinfo_t), TAG_LEVEL)`
5. En cada `SPAWN_func_door/plat/button/train/water()`: alocar `moveinfo_t`
6. Buscar y reemplazar todos los accesos a `ent->monsterinfo` → `MI(ent)->`
7. Buscar y reemplazar todos los accesos a `ent->moveinfo` → `MV(ent)->`
8. Actualizar `savegame.c:WriteEdict/ReadEdict` para serializar los datos separados

**Verificación:** Build PC, cargar cada mapa del juego base, verificar que monstruos y movers funcionan. Probar save/load. Probar deathmatch con 4 bots.

### Fase 3 — Empaquetado fino (opcional)

1. Convertir `clusternums` a puntero dinámico (S2b)
2. Evaluar si conviene la tabla de function-pointers (S5)

### Fase 4 — Validación en Dreamcast

1. Build Dreamcast, probar en emulador y hardware
2. Monitorear `mem_snapshot` antes/después
3. Benchmarks de rendimiento (el struct más pequeño = mejor cache)

---

## Serialización (savegame)

El punto más delicado de S1. Actualmente `WriteEdict()` y `ReadEdict()` en `savegame.c` serializan el `edict_t` completo.

**Cambio para S1:**

```c
// WriteEdict (savegame.c)
void WriteEdict(FILE *f, edict_t *ent) {
    // Escribir el edict sin monsterinfo/moveinfo:
    // (el struct base ahora mide menos)
    sg_fwrite(STRUCT_BASE_SIZE, sizeof(ent->s), ...);

    // Escribir monsterinfo si existe:
    byte has_ai = (ent->ai_data != NULL);
    sg_fwrite(&has_ai, 1, f);
    if (has_ai) sg_fwrite(ent->ai_data, sizeof(monsterinfo_t), f);

    // Escribir moveinfo si existe:
    byte has_move = (ent->move_data != NULL);
    sg_fwrite(&has_move, 1, f);
    if (has_move) sg_fwrite(ent->move_data, sizeof(moveinfo_t), f);
}

// ReadEdict (savegame.c)
void ReadEdict(FILE *f, edict_t *ent) {
    sg_fread(&ent->s, STRUCT_BASE_SIZE, ...);

    byte has_ai;
    sg_fread(&has_ai, 1, f);
    if (has_ai) {
        ent->ai_data = gi.TagMalloc(sizeof(monsterinfo_t), TAG_LEVEL);
        sg_fread(ent->ai_data, sizeof(monsterinfo_t), f);
    }

    byte has_move;
    sg_fread(&has_move, 1, f);
    if (has_move) {
        ent->move_data = gi.TagMalloc(sizeof(moveinfo_t), TAG_LEVEL);
        sg_fread(ent->move_data, sizeof(moveinfo_t), f);
    }
}
```

El versionado de savegames debe incrementarse para evitar cargas corruptas.

---

## Compatibilidad con server code

El server code (`yquake2/src/server/`) accede al `edict_t` solo hasta el campo `owner`. El server **nunca** toca `monsterinfo` ni `moveinfo`. Los cambios S1, S3, S4 no afectan al servidor.

El server usa el macro `EDICT_NUM(n)` para indexar:
```c
#define EDICT_NUM(n) ((edict_t *)((byte *)ge->edicts + ge->edict_size * (n)))
```

Que depende de `ge->edict_size = sizeof(edict_t)` — verificar que `globals.edict_size` se actualiza correctamente con el nuevo tamaño.

No se esperan problemas porque el server nunca accede a campos más allá de `owner`.

---

## Verificación y testing

```bash
# 1. Build PC debug (que tiene metrics)
./mkdc pc --debug

# 2. Correr con un benchmark o grabar demo
./mkdc runpc --debug +map base1 +set cl_metrics_mem 1

# 3. Comparar mem_snapshot antes/después
# Buscar RAM_TAG_Game

# 4. Probar save/load
./mkdc runpc +map base1 +save test
./mkdc runpc +load test

# 5. Probar deathmatch con bots (si se tienen)
./mkdc runpc +map q2dm1 +set deathmatch 1 +set maxclients 4 +set bot_enable 1

# 6. Probar maps complejos
for map in base1 base2 base3 fact1 fact2 fact3 jail1 jail2 jail3 mines1 \
            mines2 mines3 power1 power2 power3 ware1 ware2 ware3; do
    ./mkdc runpc +map $map
done
```
