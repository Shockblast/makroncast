# Plan 1: Refactor de `metrics` al bridge con compilación condicional

## 0. TL;DR

Mover `src/common/metrics.c` a `src/backends/metrics/` para excluirlo del binario release (ahorro de bytes en DC). Corregir 4 bugs pre-existentes en el camino. Mantener compatibilidad con 100+ callsites existentes. Añadir `Metrics_SetGauge` para Plan 2 (VRAM tracking) y futuras métricas. Despachar publishers via `metrics_dispatcher.c` (lista hardcodeada). Bug fixes primero, refactor después.

## 0.1 Files to read first

Antes de empezar, lee estos archivos en este orden:

1. `src/common/metrics.c` (203 líneas) - la implementación actual
2. `src/common/header/metrics.h` (60 líneas) - el header actual
3. `src/common/header/common.h` - solo las primeras 40 líneas, para ver que incluye `metrics.h` (línea 36)
4. `src/backends/video/files/cin.c` (primeras 30 líneas) - ejemplo del patrón de includes en `backends/`
5. `objs_common.mk` (260 líneas) - para entender `COMMON_OBJS_`, `CORE_OBJS_LIST`, `WRAP_INC`
6. `Makefile` (líneas 22-50) - para entender `MODE_CFLAGS` y la regla `-include` (línea 37)

No necesitas entender todo el proyecto, solo estos archivos como contexto mínimo.

## 0.2 Definition of Done (DoD)

El PR está completo cuando:

- [ ] Los 4 bug fixes de §2 están aplicados y commiteados
- [ ] `src/common/metrics.c` ya no existe (movido a `backends/metrics/`)
- [ ] `src/backends/metrics/{metrics.c, metrics_common.h, cvars_stub.c, metrics_dispatcher.c}` existen
- [ ] `make pc.debug.gl` compila sin warnings y arranca
- [ ] `make pc` (release) compila sin warnings y arranca
- [ ] `make debug.gl` (DC debug) compila y arranca
- [ ] `make gl` (DC release) compila y arranca
- [ ] El binario release es **menor** que el debug (verificar con `stat -c%s`)
- [ ] `nm` o `objdump` confirma que `Metrics_SetGauge`, `Metrics_DispatchAll`, `Bridge_VRAM_*` **no aparecen** en el binario release
- [ ] En debug, `cl_stats_metrics 2` muestra los timers de `R_*` correctamente
- [ ] En release, `cl_stats_metrics 2` no muestra nada y no crashea
- [ ] Los 8 callsites de `Metrics_Enabled()` en `fs_main.c` siguen funcionando
- [ ] El test del smoke (§6.4 con `TestPublisher`) verifica que el dispatcher funciona
- [ ] `grep -rn "src/common/metrics" src/` retorna vacío
- [ ] `grep -rn 'Cvar_Get("cl_stats_metrics"' src/` retorna solo `cvars_stub.c`
- [ ] `grep -rn "Metrics_Enabled(void)" src/` retorna vacío (ahora es macro)
- [ ] `grep -rn "header/common.h" src/backends/metrics/` retorna vacío (rutas rotas)
- [ ] El usuario aprobó después de que las pruebas fueran satisfactorias

## 1. Contexto

`metrics` es el subsistema de telemetría de Makroncast: timers por sección (`R_DrawWorld`, `SCR_UpdateScreen`, etc.), contadores acumulativos (`Metrics_AccumulateCount`) y un overlay en pantalla (`cl_stats_metrics`).

**Problema actual:**

- `#define ENABLE_METRICS 1` está hardcoded en `src/common/header/metrics.h:17`, así que **todo el código de metrics se compila y enlaza siempre**, incluso en builds release.
- `src/common/metrics.o` vive en `COMMON_OBJS_` (objs_common.mk:74), sin opción de excluirlo.
- En Dreamcast, donde cada KB del binario importa, esto es un lastre: storage, cvars, frame lifecycle, console command `metrics_reset` y el overlay completo están en el ejecutable final aunque no se usen.

**Objetivo:**

1. Mover la implementación de `metrics` a `src/backends/metrics/` (capa bridge / infraestructura central).
2. Exponer una **API pública del subsistema** en `metrics_common.h` con declaraciones que solo existen en debug (wrappers resueltos a `((void)0)` en release).
3. Compilar y enlazar `metrics.o` y el dispatcher **solo en builds debug** (`MODE=debug`).
4. Permitir que **cada bridge que necesite métricas tenga su propio `metrics_*.c`** distribuido en su carpeta, conectado por un dispatcher central hardcodeado.
5. Mantener los 100+ callsites existentes sin cambios: las macros `Metrics_Begin/End/Accumulate*` se siguen llamando igual.
6. Añadir soporte de **gauges** (valores instantáneos) como cimiento para Plan 2 (VRAM tracking) y futuras métricas (AICA, KOS RAM, etc.).

## 2. Bugs pre-existentes que este PR corrige

El refactor pisa de lleno varios bugs que conviene cerrar primero (sección §10.1 del plan de implementación). Documentados aquí para que no se pierdan en review.

### 2.1 Triple registro de `cl_stats_metrics` (con defaults distintos)

- `src/common/metrics.c:62` → `Cvar_Get("cl_stats_metrics", "0", 0)`
- `src/client/cl_main.c:83` → `Cvar_Get("cl_stats_metrics", "1", CVAR_ARCHIVE)` ← **default distinto**
- `src/client/cl_main.c:84` → `Cvar_Get("cl_stats_mem", "0", 0)` (también duplicado)

Como `Metrics_Init()` corre antes que `CL_InitLocal` (frame.c:318 antes que cl_main.c:80), el "0" gana, pero cualquier `vid_restart` puede dejar el overlay siempre activo. Foot-gun.

**Acción en este PR:** eliminar las líneas 83-84 de `cl_main.c`. Los cvars pasan a vivir **solo** en `cvars_stub.c`.

### 2.2 `extern cvar_t *cl_stats_metrics` declarado 3 veces

- `src/common/header/metrics.h:53`
- `src/client/header/client.h:334`
- `src/client/header/client.h:336` ← **duplicado dead code**

**Acción en este PR:** eliminar la línea 336 de `client.h`. Mantener las otras dos (la de `metrics.h` se usa en la macro `Metrics_Enabled`; la de `client.h:334` para el resto del cliente).

### 2.3 `Metrics_Enabled()` sin protección de release

`src/common/header/metrics.h:58` declara `qboolean Metrics_Enabled(void);` **fuera** del `#ifdef ENABLE_METRICS`. Se llama desde 8 sitios de `src/backends/filesystem/fs_main.c` (líneas 177, 198, 533, 546, 597, 613, 673, 718). Si `metrics.c` no se enlaza en release → **link error**.

**Acción en este PR:** reemplazar la declaración por una **macro** siempre disponible:

```c
// en metrics.h (fuera de cualquier #ifdef):
#define Metrics_Enabled() (cl_stats_metrics && cl_stats_metrics->value != 0)
```

NULL-safe, funciona en debug y release, no requiere función. Los 8 callsites de `fs_main.c` no se tocan.

### 2.4 `cl_metrics.c:60` desreferencia sin NULL-check

```c
int display_mode = (int)cl_stats_metrics->value;   // sin guard
```

Sobrevive solo porque `if (count == 0 || display_mode <= 0)` hace short-circuit cuando `Metrics_GetCount()` retorna 0 en release. Es una bomba: cualquier refactor del predicado revienta.

**Acción en este PR:** añadir el NULL-check:

```c
int display_mode = (cl_stats_metrics != NULL) ? (int)cl_stats_metrics->value : 0;
```

O reescribir el predicado completo con guard:

```c
if (count == 0 || cl_stats_metrics == NULL || cl_stats_metrics->value <= 0) {
    return;
}
int display_mode = (int)cl_stats_metrics->value;
```

**Recomiendo la segunda** (más legible y cubre más casos).

## 3. Estado actual

| Pieza | Ubicación | Notas |
|---|---|---|
| Implementación de metrics | `src/common/metrics.c` (203 líneas) | Storage, cvars, frame lifecycle, console cmd |
| Header público | `src/common/header/metrics.h` | API + macros + `metric_display_t` |
| Call sites | 100+ usos | `cl_screen.c`, renderers (gl1, soft), server, backends/video/cin.c |
| Inicialización | `src/common/frame.c:318` | `Metrics_Init()` |
| Frame lifecycle | `src/common/frame.c:436, 737, 744` | `Metrics_StartFrame/EndFrame` |
| Overlay display | `src/client/cl_metrics.c` | Lee vía `Metrics_GetCount/GetDisplay` |
| `Metrics_Enabled` callers | `src/backends/filesystem/fs_main.c` (8 sitios) | Bug #2.3 - se resuelve con macro |
| Build flag | `MODE=debug`/`MODE=release` (Makefile:42-47) | Existente, no se usa para metrics |
| `ENABLE_METRICS` | Hardcoded `1` en `metrics.h:17` | **A eliminar el hardcode** |

## 4. Diseño

### 4.1 Nueva estructura de archivos

```
src/
├── common/
│   ├── header/
│   │   ├── metrics.h          ← MODIFICADO: queda en common/header/, ahora minimal
│   │   └── common.h
│   └── metrics.c              ← SE ELIMINA de aquí
└── backends/
    └── metrics/               ← NUEVO directorio (infraestructura central)
        ├── metrics.c                  ← MOVIDO desde src/common/metrics.c (sin #ifdef ENABLE_METRICS ya)
        ├── metrics_common.h           ← NUEVO: API runtime para bridges
        ├── cvars_stub.c               ← NUEVO: cvar pointers + Metrics_CvarsInit (extensible)
        └── metrics_dispatcher.c       ← NUEVO: lista hardcodeada de publishers (sin #ifdef)

(Plan 2 y futuros, distribuidos en sus bridges:)
src/backends/video/metrics_vram.{c,h}     ← ejemplo: tracking de VRAM
src/backends/sound/metrics_aica.{c,h}     ← futuro
src/backends/ram/metrics_kos.{c,h}        ← futuro
```

**Razón de mantener `metrics.h` en `common/header/`:** el flag `-include src/common/header/common.h` (Makefile:37) fuerza la inclusión en todos los `.c`. Si movemos `metrics.h` a `backends/metrics/`, los 100+ callsites tendrían que añadir el include explícitamente.

**Decisión de diseño: dos headers con responsabilidades distintas**

| Header | Quién lo incluye | Qué contiene |
|---|---|---|
| `common/header/metrics.h` (Tier-1) | 100+ callsites (auto-include) | Macros inline, `metric_display_t`, extern `cl_stats_*`, macro `Metrics_Enabled` |
| `backends/metrics/metrics_common.h` | bridges distributed + `metrics.c` | API runtime: `Metrics_SetGauge`, `Metrics_CvarsInit`, `Metrics_DispatchAll` |

Esto evita la proliferación de macros `Metrics_GetCount()` / `Metrics_GetDisplay()` en `metrics.h` (que en release serían `0` y `NULL`): esas funciones se quedan en `metrics.c` y se declaran solo en debug dentro de `metrics.h` (§4.3). El "split limpio" es `metrics.h` = macros, `metrics_common.h` = funciones runtime para bridges.

### 4.2 Bugs a corregir antes del move (orden §10.1)

1. **Eliminar** `src/client/cl_main.c:83-84` (registro duplicado de `cl_stats_metrics` y `cl_stats_mem`).
2. **Eliminar** `src/client/header/client.h:336` (declaración duplicada de `cl_stats_metrics`).
3. **Añadir** NULL-check en `src/client/cl_metrics.c:60` y predicado completo.
4. **Reemplazar** `Metrics_Enabled` declaración en `metrics.h:58` por la macro (ver §4.3).
5. **Compilar y verificar** que debug + release siguen arrancando antes de continuar.

Estos cambios son **independientes del refactor** y pueden ir en pasos separados. Pero conviene hacerlos antes para que el refactor no acumule bugs sobre bugs.

### 4.3 `src/common/header/metrics.h` - minimal, dos capas

```c
/*
 * Makroncast - metrics.h
 *
 * Header Tier-1: auto-incluido en 100+ callsites.
 * Contiene SOLO macros inline, metric_display_t, y el puntero cvar_t compartido.
 * Para API runtime (SetGauge, CvarsInit, DispatchAll), incluir metrics_common.h.
 */

#ifndef METRICS_H
#define METRICS_H

#include "shared.h"

#ifndef ENABLE_METRICS
#define ENABLE_METRICS 0
#endif

/* Display struct (siempre disponible, usado por cl_metrics.c).
 * Definido ARRIBA del #ifdef para que el puntero `const metric_display_t*`
 * usado dentro del #ifdef no sea un tipo incompleto (compila pero es un olor).
 */
typedef struct {
    char name[32];
    double total_time_ms;
    uint32_t count;
    double min_time_ms;
    double max_time_ms;
    qboolean is_gauge;        /* ← NUEVO: distingue gauges de timers/counters */
} metric_display_t;

#ifdef ENABLE_METRICS
    /* Funciones de instrumentación (definidas en backends/metrics/metrics.c) */
    void _Metrics_Begin(const char *name);
    void _Metrics_End(void);
    void Metrics_Init(void);
    void Metrics_StartFrame(void);
    void Metrics_EndFrame(void);
    void Metrics_AccumulateTime(const char *name, uint64_t us);
    void Metrics_AccumulateCount(const char *name, uint64_t count);

    /* Lectura del display (usada por cl_metrics.c) */
    int Metrics_GetCount(void);
    const metric_display_t* Metrics_GetDisplay(int index);

    #define Metrics_Begin(name)                       _Metrics_Begin(name)
    #define Metrics_End()                             _Metrics_End()
#else
    /* Release: todo se resuelve a no-op. Sin link error. */
    #define Metrics_Begin(name)                       ((void)0)
    #define Metrics_End()                             ((void)0)
    #define Metrics_Init()                            ((void)0)
    #define Metrics_StartFrame()                      ((void)0)
    #define Metrics_EndFrame()                        ((void)0)
    #define Metrics_AccumulateTime(name, us)          ((void)0)
    #define Metrics_AccumulateCount(name, count)      ((void)0)

    #define Metrics_GetCount()                        0
    #define Metrics_GetDisplay(i)                     NULL
#endif

/* Cvar pointers (definidos en backends/metrics/cvars_stub.c, siempre-enlazado) */
extern cvar_t *cl_stats_metrics;
extern cvar_t *cl_stats_mem;
extern cvar_t *cl_metrics_threshold;

/* Check always-safe (macro, no función). NULL-safe. */
#define Metrics_Enabled() (cl_stats_metrics && cl_stats_metrics->value != 0)

#endif
```

**Cambios respecto al original:**

- Línea 17: `#define ENABLE_METRICS 1` → `#ifndef ENABLE_METRICS / #define ENABLE_METRICS 0 / #endif`
- Línea 51: añadido `qboolean is_gauge` a `metric_display_t`
- Líneas 56-57: `Metrics_GetCount` y `Metrics_GetDisplay` movidos **dentro** del `#ifdef ENABLE_METRICS`
- Líneas 53-55: `cl_stats_*` quedan como están (los `extern` van aquí, las definiciones en `cvars_stub.c`)
- Línea 58: `qboolean Metrics_Enabled(void);` **eliminado** y reemplazado por la macro al final
- **Eliminado** `void Metrics_Reset(void);` (línea 24 del original): era declaración muerta pre-existente. No hay definición en `metrics.c` (solo `Metrics_Reset_f`, que es el callback de `Cmd_AddCommand`). Si alguien lo llama en debug, link error. El refactor no lo perpetúa.

### 4.4 `src/backends/metrics/metrics.c` - implementación (movida, sin `#ifdef` redundantes)

**Patrón de includes para los nuevos archivos en `backends/metrics/`:**

Los archivos en `src/backends/metrics/` (este `.c`, `cvars_stub.c`, `metrics_dispatcher.c`) **NO** incluyen `header/common.h` ni `header/metrics.h` explícitamente. Las rutas `header/X` se rompen al estar en `backends/metrics/` (resolverían a `src/backends/metrics/header/X` que no existe).

En su lugar, se confía en:
1. El **forced include** en `Makefile:37` (`-include src/common/header/common.h`) - aplica a todos los `.c` excepto `backends/ram/` (regla override en Makefile:268, que NO afecta a `backends/metrics/`).
2. `common.h:36` ya tiene `#include "metrics.h"`, así que `metrics.h` llega transitivamente.
3. Si el archivo necesita específicamente algo de `metrics_common.h` (la API runtime de bridges), incluye `metrics_common.h` por nombre - `WRAP_INC` ya tiene `-I$(MAKRONCAST_SRC)/common/header` (línea 9) y `-I$(MAKRONCAST_SRC)/backends/metrics` (que añadiremos en §4.8).

Este patrón está confirmado por inspección del código existente: `src/backends/video/files/cin.c:22` hace `#include "metrics.h"` sin incluir `header/common.h` explícitamente, y funciona.

### 4.4.1 Contenido final de `metrics.c` (assembled)

Para no obligar al implementador a aplicar 11 diffs sobre 203 líneas, aquí está el archivo **completo y final**. Cópialo tal cual a `src/backends/metrics/metrics.c`.

```c
/*
 * Makroncast - metrics.c
 * 
 * [Native Makroncast Module]
 * 
 * Performance tracking and metric logging for Dreamcast.
 * Provides real-time instrumentation for frame profiling and resource usage.
 * 
 * Moved from src/common/ to src/backends/metrics/ as part of the
 * conditional-compilation refactor. See PLAN_REFACTOR_METRICS.md.
 * 
 * NOTA: este archivo es debug-only. Se compila solo en MODE=debug
 * (ver BRIDGE_METRICS_OBJS_ en objs_common.mk). El #ifdef ENABLE_METRICS
 * que envolvía las funciones de instrumentación se ha eliminado.
 * 
 * NOTA sobre includes: NO incluir "header/common.h" ni "header/metrics.h"
 * directamente. El forced include en Makefile:37 los trae transitivamente.
 * "metrics_common.h" sí se incluye por nombre para tener la API runtime.
 */

#ifdef PLATFORM_DC
#include <kos.h>
#endif

#include "metrics_common.h"

#define MAX_METRICS 32
#define METRICS_FRAME_INTERVAL 60

typedef struct {
    char name[32];
    uint64_t start_time;
    uint64_t total_time;
    uint64_t min_time;
    uint64_t max_time;
    uint32_t count;
    int active_depth;
    qboolean persistent;
    qboolean is_timer;
    qboolean is_gauge;
} metric_t;

static metric_t metrics[MAX_METRICS];
static int num_metrics = 0;
static int current_metric_stack[MAX_METRICS];
static int stack_ptr = 0;

static metric_display_t metrics_display[MAX_METRICS];
static int num_metrics_display = 0;

static uint64_t frame_start_time = 0;

void Metrics_Reset_f(void) {
    for (int i = 0; i < num_metrics; i++) {
        metrics[i].total_time = 0;
        metrics[i].count = 0;
        metrics[i].min_time = -1;
        metrics[i].max_time = 0;
    }
    num_metrics_display = 0;
    Com_Printf("Metrics reset.\n");
}

void Metrics_Init(void) {
    Mem_Set(metrics, 0, sizeof(metrics));
    num_metrics = 0;
    stack_ptr = 0;
    num_metrics_display = 0;
    Metrics_CvarsInit();   /* definido en cvars_stub.c */
}

static int FindMetric(const char *name, qboolean persistent, qboolean is_timer, qboolean is_gauge) {
    for (int i = 0; i < num_metrics; i++) {
        if (strncmp(metrics[i].name, name, 31) == 0) {
            return i;
        }
    }

    if (num_metrics < MAX_METRICS) {
        strncpy(metrics[num_metrics].name, name, 31);
        metrics[num_metrics].min_time = -1;
        metrics[num_metrics].max_time = 0;
        metrics[num_metrics].persistent = persistent;
        metrics[num_metrics].is_timer = is_timer;
        metrics[num_metrics].is_gauge = is_gauge;
        Com_Printf("Metrics: Registered '%s' (id=%d)\n", name, num_metrics);
        return num_metrics++;
    }

    return -1;
}

void Metrics_StartFrame(void) {
    frame_start_time = Sys_Microseconds();
}

void Metrics_EndFrame(void) {
    for (int i = 0; i < num_metrics; i++) {
        qboolean has_data = (metrics[i].count > 0);
        if (metrics[i].persistent && metrics[i].total_time > 0) has_data = true;

        if (has_data && metrics[i].is_timer && cl_metrics_threshold && cl_metrics_threshold->value > 0) {
            if (metrics[i].total_time < (uint64_t)cl_metrics_threshold->value) has_data = false;
        }

        if (has_data) {
            int display_idx = -1;
            for (int j = 0; j < num_metrics_display; j++) {
                if (strncmp(metrics_display[j].name, metrics[i].name, 31) == 0) {
                    display_idx = j;
                    break;
                }
            }

            if (display_idx == -1 && num_metrics_display < MAX_METRICS) {
                display_idx = num_metrics_display++;
                strncpy(metrics_display[display_idx].name, metrics[i].name, 31);
            }

            if (display_idx != -1) {
                if (metrics[i].is_timer) {
                    metrics_display[display_idx].total_time_ms = (double)metrics[i].total_time / 1000.0;
                    metrics_display[display_idx].min_time_ms = (metrics[i].min_time == (uint64_t)-1) ? 0 : (double)metrics[i].min_time / 1000.0;
                    metrics_display[display_idx].max_time_ms = (double)metrics[i].max_time / 1000.0;
                } else {
                    metrics_display[display_idx].total_time_ms = (double)metrics[i].total_time;
                    metrics_display[display_idx].min_time_ms = 0;
                    metrics_display[display_idx].max_time_ms = 0;
                }
                metrics_display[display_idx].count = metrics[i].count;
                metrics_display[display_idx].is_gauge = metrics[i].is_gauge;
            }
        }

        if (!metrics[i].is_gauge) {
            if (!metrics[i].persistent) {
                metrics[i].total_time = 0;
                metrics[i].count = 0;
                metrics[i].min_time = -1;
                metrics[i].max_time = 0;
            }
        }
    }
    stack_ptr = 0;
    Metrics_DispatchAll();   /* publica gauges de bridges distributed */
}

int Metrics_GetCount(void) {
    return num_metrics_display;
}

const metric_display_t* Metrics_GetDisplay(int index) {
    if (index >= 0 && index < num_metrics_display) {
        return &metrics_display[index];
    }
    return NULL;
}

void Metrics_SetGauge(const char *name, double value) {
    int id = FindMetric(name, true, false, true);   /* persistent, not timer, is_gauge */
    if (id == -1) return;
    metrics[id].total_time = (uint64_t)value;
    metrics[id].count = 1;
}

/* Funciones de instrumentación (sin #ifdef - el .o es debug-only) */
void _Metrics_Begin(const char *name) {
    int id = FindMetric(name, false, true, false);
    if (id == -1) return;

    if (stack_ptr < MAX_METRICS) {
        current_metric_stack[stack_ptr++] = id;
        metrics[id].start_time = Sys_Microseconds();
        metrics[id].active_depth++;
    }
}

void _Metrics_End(void) {
    if (stack_ptr > 0) {
        int id = current_metric_stack[--stack_ptr];
        uint64_t end_time = Sys_Microseconds();
        uint64_t elapsed = end_time - metrics[id].start_time;

        metrics[id].total_time += elapsed;
        metrics[id].count++;

        if (elapsed < metrics[id].min_time) metrics[id].min_time = elapsed;
        if (elapsed > metrics[id].max_time) metrics[id].max_time = elapsed;

        metrics[id].active_depth--;
    }
}

void Metrics_AccumulateTime(const char *name, uint64_t us) {
    int id = FindMetric(name, true, true, false);
    if (id == -1) return;

    metrics[id].total_time += us;
    metrics[id].count++;
}

void Metrics_AccumulateCount(const char *name, uint64_t count) {
    int id = FindMetric(name, true, false, false);
    if (id == -1) return;

    metrics[id].total_time += count;
    metrics[id].count++;
}
```

### 4.4.2 Bug fixes - reemplazos exactos

Para los 4 bug fixes de §2, aquí está el código exacto a aplicar:

**Bug #2.1 - `src/client/cl_main.c:83-84`** (eliminar):

```c
// ANTES:
cl_stats_metrics = Cvar_Get("cl_stats_metrics", "1", CVAR_ARCHIVE);
cl_stats_mem = Cvar_Get("cl_stats_mem", "0", 0);

// DESPUÉS: (eliminar ambas líneas, no dejar nada en su lugar)
// (el registro ahora vive solo en src/backends/metrics/cvars_stub.c)
```

**Bug #2.2 - `src/client/header/client.h:336`** (eliminar la línea duplicada):

```c
// ANTES:
// línea 334
extern	cvar_t	*cl_stats_metrics;
// línea 336
extern cvar_t *cl_stats_metrics;

// DESPUÉS: (eliminar línea 336, dejar solo la 334)
```

**Bug #2.3 - `src/common/header/metrics.h:58`** (eliminar declaración, añadir macro):

```c
// ANTES (línea 58):
qboolean Metrics_Enabled(void);

// DESPUÉS: (eliminar la línea)
// (la declaración se reemplaza por la macro al final del header, ver §4.3)
```

Y al final del header (después del `extern cvar_t *cl_stats_*`), añadir:

```c
/* Check always-safe (macro, no función). NULL-safe. */
#define Metrics_Enabled() (cl_stats_metrics && cl_stats_metrics->value != 0)
```

**Bug #2.4 - `src/client/cl_metrics.c:60`** (reescribir predicado):

```c
// ANTES (línea 60):
int display_mode = (int)cl_stats_metrics->value;

// DESPUÉS: (mover la lectura DENTRO del predicado con guard)
void SCR_DrawMetricsOverlay(void) {
    float scale = SCR_GetConsoleScale();
    int x = 8, y = 8;
    int count = Metrics_GetCount();

    if (count == 0 || cl_stats_metrics == NULL || cl_stats_metrics->value <= 0) {
        return;
    }
    int display_mode = (int)cl_stats_metrics->value;

    /* resto de la función sin cambios */
}
```

### 4.5 `src/backends/metrics/metrics_common.h` - API runtime para bridges (NUEVO)

```c
/*
 * Makroncast - metrics_common.h
 *
 * API runtime del subsistema metrics. Los bridges distributed
 * (src/backends/<puente>/metrics_*.c) incluyen este header para
 * emitir gauges, despachar publishers, y registrar cvars.
 *
 * Diferencia con common/header/metrics.h:
 *   - metrics.h:        macros inline (Tier-1) usadas por 100+ callsites.
 *                       Display struct. Cvar pointers. Macro Metrics_Enabled.
 *   - metrics_common.h: API runtime (gauges, dispatch, cvars init) para bridges.
 *
 * En release (ENABLE_METRICS=0) las funciones se resuelven a no-ops
 * para evitar link errors.
 */

#ifndef METRICS_COMMON_H
#define METRICS_COMMON_H

/* NOTA sobre includes:
 * - No incluimos "header/common.h" ni "header/metrics.h" directamente. El
 *   forced include en Makefile:37 (`-include src/common/header/common.h`)
 *   aplica a todos los .c (excepto backends/ram/ por override) y trae
 *   transitivamente metrics.h vía common.h:36.
 * - "metrics.h" sí se incluye por nombre: WRAP_INC ya tiene
 *   `-I$(MAKRONCAST_SRC)/common/header`, así que resuelve desde cualquier
 *   archivo del proyecto.
 */
#include "metrics.h"   /* para metric_display_t, ENABLE_METRICS, cvar_t */

/* === Emitir un gauge (valor instantáneo sobreescrito cada frame) === */
#ifdef ENABLE_METRICS
void Metrics_SetGauge(const char *name, double value);
#else
#define Metrics_SetGauge(name, value) ((void)0)
#endif

/* === Dispatcher: invocado desde Metrics_EndFrame ===
 * Llama a cada Bridge_X_PublishMetrics() registrado. Cada bridge
 * distributed implementa el suyo. Lista hardcodeada en metrics_dispatcher.c.
 */
#ifdef ENABLE_METRICS
void Metrics_DispatchAll(void);
#else
#define Metrics_DispatchAll() ((void)0)
#endif

/* === Cvars: invocado desde Metrics_Init ===
 * Registra los cvars compartidos de metrics y delega a cada bridge
 * distributed (Bridge_VRAM_CvarsInit, etc.) para que registre los suyos.
 */
#ifdef ENABLE_METRICS
void Metrics_CvarsInit(void);
#else
#define Metrics_CvarsInit() ((void)0)
#endif

#endif /* METRICS_COMMON_H */
```

`Metrics_GetCount` y `Metrics_GetDisplay` **NO** van aquí - están en `metrics.h` (declaración en debug + macro no-op en release). Eso evita duplicar la lógica de release-safe.

### 4.6 `src/backends/metrics/cvars_stub.c` - siempre-enlazado, extensible (NUEVO)

```c
/*
 * Makroncast - cvars_stub.c
 *
 * Define los punteros cvar_t *cl_stats_* siempre como NULL.
 * En release permanecen NULL; en debug Metrics_CvarsInit() los asigna.
 *
 * También es el punto de extensión donde cada bridge distributed
 * (Plan 2: metrics_vram.c) registra sus propios cvars.
 *
 * Siempre-enlazado: este .c va en COMMON_OBJS_ sin condicional.
 *   Razón: los 100+ callsites referencian cl_stats_* como `extern`.
 *   Si este .c no se enlaza, link error.
 *
 * NOTA sobre includes: el forced include en Makefile:37 trae common.h
 * (y por transitividad metrics.h). NO incluimos "header/common.h" aquí
 * porque la ruta se rompe al estar en backends/metrics/.
 */

cvar_t *cl_stats_metrics     = NULL;
cvar_t *cl_stats_mem         = NULL;
cvar_t *cl_metrics_threshold = NULL;

#ifdef ENABLE_METRICS
#include "metrics_common.h"

/* Bridges distributed: stubs débiles para que Plan 1 enlace sin Plan 2.
 * Cuando el bridge defina la versión fuerte (sin weak) en su metrics_*.c,
 * sobreescribe la débil sin conflicto. Mismo patrón que metrics_dispatcher.c.
 *
 * KEEP IN SYNC:
 *   - metrics_dispatcher.c::Metrics_DispatchAll   ← llama Bridge_X_PublishMetrics
 *   - Plan 2: backends/video/metrics_vram.c       ← define Bridge_VRAM_CvarsInit
 *     (versión fuerte, sobreescribe la débil de abajo)
 *   - Cualquier futuro metrics_*.c                 ← debe aparecer aquí Y en metrics_dispatcher.c
 */
__attribute__((weak)) void Bridge_VRAM_CvarsInit(void) { /* Plan 2: override */ }
/* __attribute__((weak)) void Bridge_Sound_CvarsInit(void) { } */  /* futuro */
/* __attribute__((weak)) void Bridge_KOS_CvarsInit(void) { } */    /* futuro */

/* Forward declaration de Metrics_Reset_f (definida en metrics.c) */
extern void Metrics_Reset_f(void);

void Metrics_CvarsInit(void) {
    /* Cvars compartidos del subsistema metrics */
    cl_stats_metrics     = Cvar_Get("cl_stats_metrics",     "0", 0);
    cl_stats_mem         = Cvar_Get("cl_stats_mem",         "0", 0);
    cl_metrics_threshold = Cvar_Get("cl_metrics_threshold", "0", 0);
    Cmd_AddCommand("metrics_reset", Metrics_Reset_f);

    /* Delegar a cada bridge que tenga cvars propios.
     * No requiere guard: el stub débil garantiza que el símbolo siempre existe. */
    Bridge_VRAM_CvarsInit();
    /* Bridge_Sound_CvarsInit(); */
    /* Bridge_KOS_CvarsInit(); */
}
#endif
```

**Convención:** añadir un bridge con cvars = añadir 1 `__attribute__((weak)) void Bridge_X_CvarsInit(void) { }` (stub débil) + 1 llamada. Plan 2 sobreescribe la versión fuerte en su `metrics_*.c`.

### 4.7 `src/backends/metrics/metrics_dispatcher.c` - lista hardcodeada (NUEVO)

```c
/*
 * Makroncast - metrics_dispatcher.c
 *
 * Lista hardcodeada de publishers. Cada bridge distributed expone
 * Bridge_X_PublishMetrics() y se llama desde aquí una vez por frame
 * (vía Metrics_DispatchAll, invocado por Metrics_EndFrame).
 *
 * Compilación condicional: el .o solo se enlaza en MODE=debug.
 * Sin #ifdef ENABLE_METRICS dentro de las funciones - el archivo
 * entero es debug-only.
 *
 * NOTA sobre includes: el forced include en Makefile:37 trae common.h
 * (y por transitividad metrics.h). NO incluimos "header/common.h" aquí
 * porque la ruta se rompe al estar en backends/metrics/.
 *
 * KEEP IN SYNC:
 *   - cvars_stub.c::Metrics_CvarsInit   ← registra cvars de cada bridge
 *   - Plan 2: backends/video/metrics_vram.c ← define Bridge_VRAM_PublishMetrics
 *   - Cualquier futuro metrics_*.c        ← debe aparecer aquí Y en cvars_stub.c
 */

#include "metrics_common.h"

/* Bridges distributed que publican métricas.
 * Declarados como weak para que el binario debug de Plan 1 enlace aunque
 * la implementación aún no exista (Plan 2 u otros). Cuando el bridge
 * distributed defina la función, sobreescribe la débil sin conflicto.
 */
__attribute__((weak)) void Bridge_VRAM_PublishMetrics(void);  /* Plan 2 */
/* __attribute__((weak)) void Bridge_Sound_PublishMetrics(void); */  /* futuro */
/* __attribute__((weak)) void Bridge_KOS_PublishMetrics(void); */    /* futuro */

void Metrics_DispatchAll(void) {
    if (Bridge_VRAM_PublishMetrics) Bridge_VRAM_PublishMetrics();
    /* if (Bridge_Sound_PublishMetrics) Bridge_Sound_PublishMetrics(); */
    /* if (Bridge_KOS_PublishMetrics) Bridge_KOS_PublishMetrics(); */
}
```

**Convención:** añadir un nuevo bridge = añadir 1 `extern` + 1 llamada. Explícito y revisable.

**Por qué hardcodeado y no dinámico:** número acotado (3-5), indirección no aporta, y abrir este archivo deja ver qué se ejecuta cada frame.

### 4.8 Build system

#### `Makefile` (línea 42-47)

```makefile
ifeq ($(MODE), debug)
  MODE_CFLAGS := -DDC_DEBUG -DDEBUG_BUILD -g -DENABLE_METRICS=1
else
  MODE := release
  MODE_CFLAGS := -O2   # ENABLE_METRICS queda en 0 (default en metrics.h)
endif
```

#### `objs_common.mk` (línea 9-29: añadir include path)

```makefile
WRAP_INC := -I$(MAKRONCAST_SRC)/common/header \
    -I$(MAKRONCAST_SRC)/client \
    ...
    -I$(MAKRONCAST_SRC)/backends/metrics \      # ← NUEVO: para que bridges distributed
                                                  #   puedan hacer #include "metrics_common.h"
    ...
```

#### `objs_common.mk` (listas de objetos)

```makefile
# Quitar de COMMON_OBJS_ (línea 74):
#   $(MAKRONCAST_SRC)/common/metrics.o

# Añadir al final del archivo:
ifeq ($(MODE),debug)
  BRIDGE_METRICS_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/metrics/metrics.o \
    $(MAKRONCAST_SRC)/backends/metrics/metrics_dispatcher.o
else
  BRIDGE_METRICS_OBJS_ :=
endif

# cvars_stub siempre-enlazado
BRIDGE_METRICS_STUB_OBJS_ := \
  $(MAKRONCAST_SRC)/backends/metrics/cvars_stub.o

# Añadir a CORE_OBJS_LIST (línea 251):
CORE_OBJS_LIST = \
  $(PLATFORM_OBJS_) \
  $(COMMON_OBJS_) \
  $(BRIDGE_METRICS_OBJS_) \
  $(BRIDGE_METRICS_STUB_OBJS_) \
  ...
```

### 4.9 Diagrama de flujo

```
common/frame.c::Qcommon_Init
    └─> Metrics_Init()                    [backends/metrics/metrics.c]
            └─> Metrics_CvarsInit()       [backends/metrics/cvars_stub.c]
                    ├─> Cvar_Get(...) ×3
                    ├─> Cmd_AddCommand("metrics_reset")
                    ├─> Bridge_VRAM_CvarsInit()  [backends/video/metrics_vram.c - Plan 2]
                    └─> ... futuros bridges

common/frame.c::Qcommon_Frame
    ├─> Metrics_StartFrame()
    └─> Metrics_EndFrame()                [backends/metrics/metrics.c]
            └─> Metrics_DispatchAll()     [backends/metrics/metrics_dispatcher.c]
                    └─> Bridge_VRAM_PublishMetrics()  [backends/video/metrics_vram.c]
                            └─> Metrics_SetGauge("PVR_Used", ...)  [backends/metrics/metrics.c]
                                    └─> storage

cualquier .c del engine (Tier-1):
    Metrics_Begin("R_DrawWorld")           → expande a _Metrics_Begin()  [debug]
                                           → expande a ((void)0)         [release]
    Metrics_Enabled()                      → expande a (cl_stats_metrics && cl_stats_metrics->value != 0)  [siempre]
```

**Confirmado:** el `-include src/common/header/common.h` (Makefile:37) SÍ se propaga a `backends/metrics/*.c` porque esos paths **no** están bajo `backends/ram/` (la única excepción está en Makefile:268). Verificado por inspección.

### 4.10 Convención de naming para bridges distributed

| Elemento | Patrón | Ejemplo |
|---|---|---|
| Archivo en el bridge | `metrics_<topic>.{c,h}` | `src/backends/video/metrics_vram.c` |
| Include del API | `#include "../metrics/metrics_common.h"` | path relativo al bridge |
| Cvar init | `Bridge_X_CvarsInit()` | `Bridge_VRAM_CvarsInit()` |
| Publish | `Bridge_X_PublishMetrics()` | `Bridge_VRAM_PublishMetrics()` |
| Otros hooks (Account, etc.) | `Bridge_X_<Action>()` | `Bridge_VRAM_Account()` |
| Prefijo del gauge | `<TOPIC>_*` | `PVR_*`, `AICA_*`, `KOS_*` |

`X` = nombre del bridge en mayúsculas (VRAM, SOUND, KOS, CPU). Coincide con el prefijo del gauge.

## 5. Archivos a tocar

| Archivo | Tipo de cambio | Líneas est. |
|---|---|---|
| `src/client/cl_main.c` | Bug fix: eliminar líneas 83-84 (registro duplicado) | -2 |
| `src/client/header/client.h` | Bug fix: eliminar línea 336 (declaración duplicada) | -1 |
| `src/client/cl_metrics.c` | Bug fix: NULL-check en línea 60 | +2 / -1 |
| `src/common/header/metrics.h` | Refactor: quitar hardcode, `is_gauge` en `metric_display_t`, `Metrics_Enabled` macro, mover decls al `#ifdef` | +15 / -8 |
| `src/common/metrics.c` | **Eliminar** (movido) | -203 |
| `src/backends/metrics/metrics.c` | **Nuevo** (movido + cambios, sin `#ifdef` redundantes) | +35 / -10 |
| `src/backends/metrics/metrics_common.h` | **Nuevo** (API runtime) | ~45 |
| `src/backends/metrics/cvars_stub.c` | **Nuevo** (cvar pointers + `Metrics_CvarsInit` extensible) | ~40 |
| `src/backends/metrics/metrics_dispatcher.c` | **Nuevo** (lista hardcodeada, sin `#ifdef`) | ~25 |
| `objs_common.mk` | Modificar (include path, mover `metrics.o` a condicional, añadir dispatcher + stub) | +11 / -1 |
| `Makefile` | Modificar (añadir `-DENABLE_METRICS=1` a debug) | +1 / -0 |

**Total**: ~175 líneas nuevas, ~225 eliminadas (muchas vienen del movimiento de archivo).

**Cero cambios en `yquake2/`**.
**Cero cambios en los 100+ callsites de metrics** (las macros siguen funcionando).
**Cero cambios en `fs_main.c`** (la macro `Metrics_Enabled()` reemplaza la función).

## 6. Verificación

### 6.1 Build debug

```bash
make clean
make pc.debug.gl
ls -l build/makroncast_pc64_gl_debug
```

1. Iniciar el juego, abrir consola.
2. `cl_stats_metrics 2` → deben aparecer los timers de `R_*` (modo 2 = rendering).
3. `metrics_reset` → debe resetear los acumuladores.
4. `cvarlist | grep cl_stats` → `cl_stats_metrics`, `cl_stats_mem`, `cl_metrics_threshold` presentes, con sus valores correctos.
5. `Metrics_Enabled()` retorna `true` si `cl_stats_metrics != NULL && value != 0` (verificable con un breakpoint).
6. Verificar que el binario sigue compilando sin warnings nuevos.

### 6.2 Build release

```bash
make clean
make pc
ls -l build/makroncast_pc64_gl_release
```

1. Comparar tamaño con el debug:

   ```bash
   debug_size=$(stat -c%s build/makroncast_pc64_gl_debug)
   release_size=$(stat -c%s build/makroncast_pc64_gl_release)
   echo "Debug: $debug_size bytes"
   echo "Release: $release_size bytes"
   echo "Diff: $((debug_size - release_size)) bytes ahorrados"
   ```

   Verificar con `nm` o `objdump` que `Metrics_EndFrame`, `Metrics_DispatchAll`, `Metrics_SetGauge`, `Bridge_VRAM_*` **no aparecen** en el binario release.

2. Iniciar el binario release, abrir consola.
3. `cl_stats_metrics 2` → no debe mostrar nada (todos los `Metrics_Begin/End` se expanden a `((void)0)`).
4. `cl_stats_metrics` debe estar registrado como cvar (valor por defecto 0).
5. `cvarlist | grep cl_stats` → las tres variables presentes, todas en 0.
6. **`Metrics_Enabled()` debe retornar `false`** sin crashear (la macro es NULL-safe, pero conviene verificar).

### 6.3 DC build

```bash
make debug.gl        # DC debug
make gl              # DC release
```

Verificar que ambos compilan y arrancan. La verificación de tamaño es más significativa en DC (16 MB totales, cada KB cuenta).

### 6.4 Smoke test del dispatcher

Añadir temporalmente un publisher dummy en `metrics_dispatcher.c` (luego se quita):

```c
extern void TestPublisher(void);
void TestPublisher(void) {
    Metrics_SetGauge("Test_Gauge", 42.0);
}
// en Metrics_DispatchAll:
TestPublisher();
```

1. Build debug.
2. `cl_stats_metrics 6` (modo 6 se añade como preparación; muestra "Test_Gauge: 42.00" si se formatea como raw).
3. Verificar que el gauge aparece.

### 6.5 Smoke test del dispatcher en release

En release (`ENABLE_METRICS=0`), `Metrics_DispatchAll` se expande a `((void)0)`. `Test_Gauge` no debe aparecer.

### 6.6 Verificar que `fs_main.c` sigue funcionando

```bash
# debug
./build/makroncast_pc64_gl_debug
# cargar un savegame
# verificar que las stats de filesystem (si las hay) se loguean correctamente
```

`Metrics_Enabled()` ahora es macro, siempre retorna `cl_stats_metrics && cl_stats_metrics->value != 0`. Si el cvar es NULL (release) o 0 (modo normal), retorna false → no se loguea. Si es > 0, retorna true → se loguea. Comportamiento idéntico al original.

## 7. Riesgos y mitigaciones

| Riesgo | Severidad | Mitigación |
|---|---|---|
| `cvars_stub.c` y `metrics.c` definen los mismos símbolos en debug | Media | `cvars_stub.c` solo asigna dentro de `Metrics_CvarsInit()` (no redefine los `cvar_t *`); las definiciones de los punteros viven solo en `cvars_stub.c` |
| `ENABLE_METRICS` no está definido en algún `.c` (orden de includes) | Baja | El header `metrics.h` define default a 0; cualquier `.c` que incluya el header tiene el valor por defecto |
| 100+ callsites de `Metrics_Begin("...")` quedan con strings literales en release | Baja | El compilador elimina la llamada entera, pero el string literal se queda. Costo: **~1-2 KB total** (100+ strings únicos como `"R_DrawWorld"`, `"SCR_UpdateScreen"`, etc.). Aún aceptable para 16 MB de DC. |
| `Metrics_Reset_f` no se compila en release pero alguien llama `metrics_reset` | Baja | `Cmd_AddCommand` no se llama en release → comando no existe. Consola dice "unknown command". Aceptable |
| `cl_stats_metrics` es `NULL` en release pero código lo dereferencia | Baja | `Metrics_Enabled` ahora es macro NULL-safe. `cl_metrics.c:60` se corrige en este PR. Los demás callsites verificados: `cl_screen.c:444`, `cl_metrics.c:60` (corregido), `cl_memory.c` (no lo usa directamente). |
| `-include src/common/header/common.h` no propaga a `backends/metrics/*.c` | Resuelto | Esos `.c` no están bajo `ram/` (regla Makefile:268), sí reciben el `-include`. **Confirmado** por inspección. |
| `metrics_common.h` se incluye desde `backends/video/metrics_vram.c` (fuera de common/) | Resuelto | `-I$(MAKRONCAST_SRC)/backends/metrics` añadido a `WRAP_INC` (ver §4.8). Path relativo `../metrics/metrics_common.h` resuelve. |
| Dispatcher hardcodeado se desincroniza si Plan 2 olvida añadir su publisher | Baja | `// KEEP IN SYNC:` comment en `metrics_dispatcher.c` (ver §4.7). Review checklist: `grep Bridge_X_PublishMetrics`. |
| `cl_metrics.c` desreferencia `cl_stats_metrics->value` sin NULL-check | **Resuelto en este PR** (bug #2.4, §2.4) | NULL-check añadido en línea 60. |
| `Metrics_Enabled` declarado fuera del `#ifdef` causa link error en release | **Resuelto en este PR** (bug #2.3, §2.3) | Reemplazado por macro NULL-safe en `metrics.h`. |
| Triple registro de `cl_stats_metrics` con defaults distintos | **Resuelto en este PR** (bug #2.1, §2.1) | Eliminadas las líneas duplicadas de `cl_main.c` y `client.h`. |
| Build flag `-DENABLE_METRICS=1` colisiona con otro define | Baja | Nombre específico; grep antes de aplicar para confirmar |
| Asimetría weak/strong entre `cvars_stub.c` y `metrics_dispatcher.c` para símbolos de Plan 2 | Resuelto | Ambos archivos usan `__attribute__((weak))` para stubs de bridges (Plan 1 enlaza sin Plan 2; Plan 2 sobreescribe con versión fuerte). Ver §4.6 y §4.7. |

## 8. Fuera de alcance (para Plan 2 u iteraciones futuras)

- **VRAM tracking** (Plan 2: `PLAN_VRAM_TRACKING.md`).
- **Migrar AICA / KOS RAM / Pool Total** a gauges (futuro, mismo patrón distributed).
- **Lock de texturas que excedan budget** (futuro, depende de Plan 2).
- **Modo 6 del overlay de metrics** con formato completo de gauges (display, parte de Plan 2).
- **Persistencia de métricas entre `vid_restart`** (no se ha pedido).
- **Registry dinámico de publishers** (no necesario con 3-5 publishers hardcodeados).
- **Hacer `cl_metrics.c` debug-only** (considerado, descartado: el overlay se quiere en release con cvar=0 para no romper UX).

## 9. Orden de implementación recomendado

**Fase 1 - Bug fixes (pasos separados, antes del refactor):**

1. **Paso 1**: corregir bug #2.4 - NULL-check en `cl_metrics.c:60`. Esperar la aprobación del usuario después de que las pruebas sean satisfactorias antes de continuar.
2. **Paso 2**: corregir bugs #2.1 y #2.2 - eliminar duplicados de `cl_stats_metrics` y `cl_stats_mem` en `cl_main.c:83-84` y `client.h:336`. Esperar la aprobación del usuario después de que las pruebas sean satisfactorias antes de continuar.
3. **Paso 3**: corregir bug #2.3 - reemplazar `Metrics_Enabled()` declaración por macro en `metrics.h:58`. Esperar la aprobación del usuario después de que las pruebas sean satisfactorias antes de continuar.
4. **Verificar** que debug + release siguen arrancando, no se rompió nada.

**Fase 2 - Refactor de metrics al bridge:**

5. **Crear `src/backends/metrics/`** y mover `src/common/metrics.c` allí (sin cambios de contenido, luego se ajusta).
6. **Crear `metrics_common.h`** con la API runtime (§4.5).
7. **Crear `cvars_stub.c`** con los punteros cvar + `Metrics_CvarsInit` (sin bridges por ahora, solo los cvars compartidos).
8. **Crear `metrics_dispatcher.c`** con `Metrics_DispatchAll` vacío.
9. **Modificar `metrics.h`** (mover decls al `#ifdef`, añadir `is_gauge`, etc., §4.3).
10. **Modificar `metrics.c`** (quitar defs de cvars, quitar `#ifdef` redundante, añadir `Metrics_SetGauge`, llamar `Metrics_DispatchAll`, §4.4).
11. **Modificar `objs_common.mk`** (añadir `-I` path, mover `metrics.o` a condicional, añadir dispatcher + stub, §4.8).
12. **Modificar `Makefile`** (añadir `-DENABLE_METRICS=1` a debug, §4.8).
13. **Build debug + release**, verificar §6.
14. **Build DC debug + release**, verificar.
15. **Punto de control**: tras verificar §6 completo (debug + release + DC + smoke tests), esperar la aprobación del usuario antes de continuar. El mensaje de resumen del refactor es: "refactor(metrics): move to bridge with conditional compilation + dispatcher".

**Fase 3 - Verificación final:**

16. **`grep` final** para asegurar que no quedan referencias al path antiguo:
    ```bash
    grep -rn "src/common/metrics" src/        # debe estar vacío
    grep -rn "Cvar_Get(\"cl_stats_metrics\"" src/   # solo en cvars_stub.c
    grep -rn "Metrics_Enabled(void)" src/      # debe estar vacío (ahora es macro)
    ```

## 10. Preguntas abiertas

1. **¿`Metrics_GetCount/GetDisplay` se quedan en `metrics.h` con macro no-op en release, o se mueven a `metrics_common.h` con declaración solo en debug?**
   - Recomiendo **lo primero** (`metrics.h` con macro no-op). Razón: `cl_metrics.c` lo usa, y ya incluye `metrics.h` por Tier-1. No necesita un include adicional.
   - El "split limpio" propuesto en la review es: `metrics.h` = macros, `metrics_common.h` = funciones runtime. Las funciones que también necesitan versión release-safe (que retornen 0/NULL) viven en `metrics.h` con macro en `#else`.

2. **¿`Metrics_Init`/`StartFrame`/`EndFrame` se declaran dentro del `#ifdef` o fuera con macro?**
   - En `metrics.h` actual están dentro del `#ifdef`. Esto causa link error en release si `frame.c` los llama.
   - **Fix**: agregar `#define Metrics_Init() ((void)0)` etc. en el `#else` de `metrics.h`. El plan ya lo tiene así (ver §4.3).
   - `frame.c` no se toca.

3. **¿`cl_metrics.c` se mueve a `backends/metrics/` (debug-only) o se queda en `client/` (always-linked, con NULL-check)?**
   - Recomiendo **quedarse en `client/`** con NULL-check. Razón: el overlay debe existir en release (con cvar=0 → no muestra nada), por si el usuario lo activa por error o el binario release se usa para debug.

4. **¿El test del smoke (§6.4) se queda en el código como publisher dummy o se quita?**
   - Recomiendo **quitarlo** tras verificar. No queremos publishers de prueba en producción.

5. **¿`Metrics_Reset_f` se queda con su nombre actual (`Metrics_*`) o se renombra a `Bridge_Metrics_Reset`?**
   - El comando consola sigue siendo `metrics_reset`. Recomiendo **dejar `Metrics_Reset_f`**. Es callback de `Cmd_AddCommand`, no API de bridge.

6. **¿Añadimos un log de "Metrics initialized" en `Metrics_Init`?**
   - Recomiendo **no** en este plan; ya hay logs de init en `frame.c` que cubren esto.

7. **¿Los pasos de Fase 1 (bug fixes) van juntos o separados?**
   - **Recomendación**: separados. Cada bug fix es trivial, revisable, y revertible. Mezclarlos con el refactor complica el review y oculta regresiones.
   - Si se quiere un solo paso, el orden §9.1 es: bug fixes primero → verificar → refactor → verificar.

## 11. Troubleshooting FAQ

Si encuentras un error durante la implementación, busca aquí primero.

### Error: `undefined reference to 'Metrics_Enabled'`

**Causa:** la declaración `qboolean Metrics_Enabled(void)` está en `metrics.h` (línea 58 original) y se implementa en `metrics.c`. En release `metrics.c` no se enlaza → link error.

**Fix:** bug #2.3 (§2.3). Reemplazar la declaración por la macro:
```c
#define Metrics_Enabled() (cl_stats_metrics && cl_stats_metrics->value != 0)
```

### Error: `undefined reference to 'Metrics_GetCount'` o `Metrics_GetDisplay'`

**Causa:** estas funciones se declaran en `metrics.h` y se definen en `metrics.c`. En release, `metrics.c` no se enlaza.

**Fix:** en `metrics.h`, dentro del `#else` de `ENABLE_METRICS`, añadir:
```c
#define Metrics_GetCount()     0
#define Metrics_GetDisplay(i)  NULL
```
Las macros deben estar en `metrics.h` (no en `metrics_common.h`) porque `cl_metrics.c` las usa y solo incluye `metrics.h` por Tier-1.

### Error: `undefined reference to 'Bridge_VRAM_PublishMetrics'`

**Causa:** `metrics_dispatcher.c` llama a esta función, que no existe hasta Plan 2.

**Fix:** ya está resuelto con `__attribute__((weak))` en `metrics_dispatcher.c` (§4.7). Verificar que la declaración es:
```c
__attribute__((weak)) void Bridge_VRAM_PublishMetrics(void);
```
Y el dispatcher tiene:
```c
if (Bridge_VRAM_PublishMetrics) Bridge_VRAM_PublishMetrics();
```
El `if` evita saltar a NULL si Plan 2 no se ha aplicado todavía.

### Error: `cannot find header file 'header/common.h'`

**Causa:** un `.c` en `src/backends/metrics/` incluye `header/common.h` explícitamente. La ruta se rompe porque ahora está dos niveles más profundo.

**Fix:** §4.4.1. NO incluir `header/common.h` ni `header/metrics.h` desde `backends/metrics/`. Confiar en el forced include (`Makefile:37`). Solo incluir `metrics_common.h` por nombre.

### Error: `Metrics_CvarsInit` undefined reference (en debug)

**Causa:** `Metrics_CvarsInit` se declara en `metrics_common.h` pero no se implementa.

**Fix:** verificar que `cvars_stub.c` está en `BRIDGE_METRICS_STUB_OBJS_` (siempre-enlazado) y que la función está dentro del `#ifdef ENABLE_METRICS`. Si el `cvars_stub.c` se compiló pero la función no aparece, verificar que el `#ifdef` envuelve la definición.

### Error: `Metrics_DispatchAll` undefined reference (en debug)

**Causa:** `Metrics_DispatchAll` se declara en `metrics_common.h` pero no se implementa.

**Fix:** verificar que `metrics_dispatcher.c` está en `BRIDGE_METRICS_OBJS_` (condicional debug) y que la función NO está dentro de un `#ifdef ENABLE_METRICS` redundante (el archivo entero es debug-only, no necesita el guard).

### Warning: `'cl_stats_metrics' defined but not used` (en release)

**Causa:** los punteros `cvar_t *cl_stats_*` en `cvars_stub.c` se asignan a NULL en release. El compilador puede quejarse si `-Wunused-but-set-variable` está activo.

**Fix:** si el warning aparece, usar `(void)cl_stats_metrics;` o un atributo `__attribute__((unused))`. En la práctica, los punteros sí se referencian desde `cl_metrics.c:60` (con guard) y desde `Metrics_Enabled` (macro), así que el warning no debería aparecer.

### Warning: `implicit declaration of function 'Metrics_Enabled'`

**Causa:** algún `.c` usa `Metrics_Enabled()` pero la macro no está definida en `metrics.h`.

**Fix:** verificar que `metrics.h` tiene la macro al final:
```c
#define Metrics_Enabled() (cl_stats_metrics && cl_stats_metrics->value != 0)
```
Y que ese archivo `.c` incluye `header/metrics.h` (o transitivamente, vía `common.h`).

### El binario release no es más pequeño que el debug

**Causa:** la lista `BRIDGE_METRICS_OBJS_` no es realmente condicional, o `cvars_stub.c` incluye demasiado código.

**Fix:** verificar `objs_common.mk`:
```makefile
ifeq ($(MODE),debug)
  BRIDGE_METRICS_OBJS_ := metrics.o metrics_dispatcher.o
else
  BRIDGE_METRICS_OBJS_ :=
endif
```
Y que `cvars_stub.c` tiene `Metrics_CvarsInit` dentro de `#ifdef ENABLE_METRICS`.

### `cl_stats_metrics 2` no muestra nada en debug

**Causa:** `Metrics_GetCount` retorna 0. Posiblemente `Metrics_EndFrame` no se llama, o el overlay no se renderiza.

**Debug:**
1. `cvarlist | grep cl_stats` → debe mostrar `cl_stats_metrics`, `cl_stats_mem`, `cl_metrics_threshold`.
2. Poner un breakpoint en `Metrics_EndFrame` y verificar que se llama cada frame.
3. Verificar que `cl_screen.c:444` tiene `if (cl_stats_mem && cl_stats_mem->value) SCR_DrawMemoryOverlay();` y `if (cl_stats_metrics && cl_stats_metrics->value) SCR_DrawMetricsOverlay();`.
4. `vid_restart` y abrir consola con `~` para verificar que el overlay se dibuja.

### Plan 2 (VRAM) no encuentra `metrics_common.h` desde `backends/video/metrics_vram.c`

**Causa:** falta el `-I` en `WRAP_INC` o el include path es incorrecto.

**Fix:** verificar `objs_common.mk:9-29`:
```makefile
WRAP_INC := -I$(MAKRONCAST_SRC)/common/header \
    -I$(MAKRONCAST_SRC)/backends/metrics \   # ← debe estar
    ...
```
Y que `metrics_vram.c` incluye:
```c
#include "../metrics/metrics_common.h"   // path relativo desde backends/video/
```

---

*Pendiente de revisión del usuario antes de implementar.*
