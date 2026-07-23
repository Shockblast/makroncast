# Restore Client: Estrategia de Fusión Directa

## Objetivo

Reemplazar los Tier 3 proxies (`#define`/`#undef` + include yquake2) por copias directas del cliente yquake2 con nuestras modificaciones aplicadas. Esto elimina ~339 KB de dead BSS y toda la complejidad de macros.

## Estrategia

En vez de copiar y modificar (Tier 4 tradicional), el flujo es:

```
1. Modificar yquake2/src/client/*.c directamente
2. Probar compilación en PC
3. cp yquake2/src/client/*.c src/client/  (solo cliente, sin sound/refresh/menu/input)
4. Eliminar proxies viejos (src/client/cl_*_proxy.c)
5. Ajustar objs_common.mk y rutas de headers
6. Eliminar wrappers innecesarios (-Wl,--wrap=V_AddEntity)
7. Compilar y probar
```

**No se restaura yquake2 después del cp** — los cambios se quedan en yquake2 mientras validamos. Una vez estable, se decide si restaurar o no.

## Archivos involucrados

### Archivos del cliente a copiar (yquake2/src/client/ → src/client/)

| Archivo | Override actual | Cambio DC a aplicar antes del cp |
|---|---|---|
| `cl_main.c` | CL_Frame, CL_ClearState, CL_InitLocal | `client_state_t *cl;` + StaticPool alloc + `cl_parse_entities` + NaN fix + timescale + metrics |
| `cl_view.c` | V_AddParticle, V_TestParticles, V_Init, V_RenderView | `r_particles` StaticPool + `cl_testparticles 0\|1` + `r_maxparticles` |
| `cl_particles.c` | CL_ClearParticles | `particles` StaticPool |
| `cl_screen.c` | SCR_UpdateScreen, SCR_DrawSpeed, etc. (8 funciones) | Aplicar ~840 líneas de overrides DC |
| `cl_console.c` | Con_ToggleConsole_f | Fix de cierre de consola |
| `cl_entities.c` | `__wrap_V_AddEntity` | md2lite frame adjust (aplicar directo) |
| `cl_input.c` | CL_BaseMove, CL_RefreshCmd, CL_SendCmd (vacíos) | **Descartar** — los overrides están vacíos |
| `cl_keyboard.c` | Key_Event, Key_SetBinding | Fix de teclado español/LatAm |

### Archivos que NO se copian (sistemas independientes)

| Sistema | Motivo |
|---|---|
| `src/client/sound/` | Backend completo (bridge pattern) |
| `src/client/refresh/` | GL1 + Soft + shared (renderer standalone) |
| `src/client/menu/` | ui_main, ui_script (Tier 4 propio) |
| `src/client/input/` | in_main, in_pc, in_dc (bridge pattern) |
| `src/client/vid/` | vid_main, sdl_common, etc. |
| `src/client/header/` | Headers override Makroncast |
| `src/client/cl_metrics.c` | Métricas Makroncast-only |

### Headers a verificar después del cp

| Header | Acción |
|---|---|
| `#include "header/client.h"` | Ya existe en ambas rutas, verificar prioridad |
| `#include "input/header/input.h"` | Verificar ruta (yquake2 vs src) |
| `#include "sound/header/local.h"` | Verificar ruta |
| `#include "../common/header/common.h"` | Forzado por -include, no necesita cambio |
| `#include "../common/header/memory.h"` | Verificar si yquake2 lo incluye o necesita agregarse |

## Cambios específicos por archivo antes del cp

### `cl_main.c`

```c
// DECLARACIONES: cambiar de struct a puntero + StaticPool
client_state_t *cl;                         // antes: client_state_t cl;
entity_state_t *cl_parse_entities;           // antes: entity_state_t cl_parse_entities[1024];

// CL_InitLocal: agregar alloc StaticPool
if (!cl) {
    cl = Mem_IslandAlloc(globals_island, sizeof(client_state_t));
    memset(cl, 0, sizeof(client_state_t));
}
if (!cl_parse_entities) {
    cl_parse_entities = Mem_IslandAlloc(globals_island,
        MAX_PARSE_ENTITIES * sizeof(entity_state_t));
    memset(cl_parse_entities, 0,
        MAX_PARSE_ENTITIES * sizeof(entity_state_t));
}

// CL_ClearState: mantener memset (funciona en StaticPool)
memset(cl, 0, sizeof(*cl));

// CL_Frame: agregar NaN fix + timescale + Metrics_Begin/End

// client.h: cambiar extern a puntero
extern client_state_t *cl;
extern entity_state_t *cl_parse_entities;
```

### `cl_view.c`

```c
// DECLARACIONES
static int r_numparticles;
static particle_t *r_particles;              // antes: particle_t r_particles[1024]

// V_Init: agregar alloc StaticPool
r_particles = Mem_IslandAlloc(globals_island,
    MAX_PARTICLES * sizeof(particle_t));

// V_AddParticle: check contra MAX_PARTICLES

// V_TestParticles: usar cl_testparticles 0|1 con MAX_PARTICLES count
```

### `cl_particles.c`

```c
cparticle_t *particles;                      // antes: cparticle_t particles[1024]
int cl_numparticles;

void CL_ClearParticles(void) {
    if (!particles) {
        cl_numparticles = MAX_PARTICLES;
        particles = Mem_IslandAlloc(globals_island,
            cl_numparticles * sizeof(cparticle_t));
        memset(particles, 0,
            cl_numparticles * sizeof(cparticle_t));
    }
    // ... linked list init ...
}
```

## Pasos de implementación

| # | Acción | Archivos |
|---|---|---|
| 1 | Modificar yquake2/src/client/cl_particles.c | ~5 líneas de cambio |
| 2 | Modificar yquake2/src/client/cl_view.c | ~30 líneas de cambio |
| 3 | Modificar yquake2/src/client/cl_main.c + client.h | ~40 líneas de cambio |
| 4 | Aplicar overrides DC a cl_screen.c | ~840 líneas de cambio |
| 5 | Aplicar fix a cl_console.c | ~10 líneas |
| 6 | Aplicar md2lite fix a cl_entities.c | ~5 líneas |
| 7 | Aplicar fix teclado a cl_keyboard.c | ~10 líneas |
| 8 | **Probar compilación PC** | `./mkdc pc --arch 32` |
| 9 | **cp a src/client/** | `cp yquake2/src/client/*.c src/client/` (sin sound/refresh/menu/input) |
| 10 | Eliminar proxies viejos | `rm src/client/cl_{main,view,particles,console,entities,input,keyboard,screen}.c` |
| 11 | Actualizar objs_common.mk | Cambiar rutas a `$(MAKRONCAST_SRC)/client/` |
| 12 | Eliminar `--wrap=V_AddEntity` de WRAP_LDFLAGS | Makefile |
| 13 | Ajustar includes si es necesario | Verificar cada archivo copiado |
| 14 | **Probar compilación PC post-cp** | `./mkdc pc --arch 32` |
| 15 | Probar gameplay | `./mkdc runpc --arch 32 --rend gl` |

## Ahorro final proyectado

| BSS actual | Después de fusión |
|---|---|
| 772,384 | ~433,000 (44% menos, 86% del original) |

Elimina ~339 KB de dead BSS de los proxies y ~84 KB de `cl_parse_entities`.
