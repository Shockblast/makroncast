# Plan 2: Tracking de VRAM estilo Dreamcast (PVR2)

**Plan 2 de 2** — depende de [`PLAN_REFACTOR_METRICS.md`](./PLAN_REFACTOR_METRICS.md) (refactor de `metrics` al bridge con compilación condicional + dispatcher).

## 0. TL;DR

Crear `src/backends/video/metrics_vram.c` y `metrics_vram.h` como **bridge distributed** que calcula bytes consumidos por texturas (DC=2bpp, PC=4bpp). Sumar al subir, restar al liberar. **Publicación event-driven**: los 5 gauges (`VRAM_Used`, `VRAM_Budget`, `VRAM_Free`, `VRAM_Pct`, `VRAM_Over`) se empujan a `Metrics_SetGauge()` **solo cuando el dato cambia** (en `Account`, `Disaccount`, `AccountLightmap`, `ResetLightmaps`, `Recompute`), no cada frame. Sin `Bridge_VRAM_PublishMetrics`. El display ya existe en `cl_metrics_mem 4` (preparado por Plan 2, `SCR_DrawMemOverlay` con 2-column routing). 3 hooks de renderer GL1 + 1 de lightmaps + 1 hook de **recompute de seguridad** en `RE_EndRegistration` (camina `r_images[]` y re-sincroniza el contador para corregir drift). `Bridge_VRAM_Recompute` también queda como **herramienta manual** vía consola `vram_recompute` (mismo código, llamada distinta). El software renderer **no** engancha aquí: sus texturas se cuentan en el bridge RAM vía `TAG_TEXTURE`.

**Warning mechanism (A+B)**: cuando `VRAM_Used > cl_metrics_vram_budget` (cruce de threshold), `PushAllGauges` (1) publica el gauge `VRAM_Over = 1` y (2) emite un log one-shot en consola con el overage explícito en KB (con MB entre paréntesis para contexto). Al volver a bajo budget, log simétrico "VRAM OK". Sin spam entre eventos. El juego **nunca colapsa** — es observabilidad pura.

**Naming extensible**: el cvar `cl_metrics_vram_budget` sigue el patrón `cl_metrics_<topic>_budget` que se reutilizará para `cl_metrics_ram_budget`, `cl_metrics_sram_budget`, `cl_metrics_managed_budget`, `cl_metrics_hunk_budget` en planes futuros. Por ahora solo VRAM.

**Filosofía**: el budget es un **denominador para `VRAM_Pct` y un threshold para el warning**, no un límite real. No hay `r_vrambudget_lock` (rechazo de texturas). El juego **nunca colapsa** por exceder el budget — solo avisa.

## 0.1 Files to read first

Antes de empezar, lee estos archivos en este orden:

1. `PLAN_REFACTOR_METRICS.md` (completo) — infraestructura base (ya aplicada)
2. `PLAN_MEMORY_METRICS.md` (completo) — display de gauges vía `cl_metrics_mem 4`, ya aplicada; el `SCR_DrawMemOverlay` con 2-column routing y hint `(VRAM bridge not loaded)` ya están en su sitio. **Este plan renombra el prefijo `PVR_*` → `VRAM_*` (más genérico, ambos plataformas)**, lo que requiere editar 3 líneas en `cl_metrics.c` (§4.8).
3. `src/backends/video/gl1_image.c` (líneas 1560-1630) — para ver dónde van los hooks de Account/Disaccount
4. `src/client/refresh/r_shared.h` (líneas 63-85) — para ver la struct `image_t` y sus campos `upload_width`, `upload_height`, `scrap`, `paletted`, `sl`/`sh`/`tl`/`th`
5. `src/client/refresh/gl1/gl1_lightmap.c` (línea ~339) — para ver dónde está el atlas de lightmaps y dónde se libera/recrea
6. `src/backends/metrics/cvars_stub.c` — para ver dónde añadir la llamada a `Bridge_VRAM_CvarsInit()` y el stub débil ya existente
7. `src/backends/metrics/metrics_dispatcher.c` — para ver la lista hardcodeada de publishers (este plan elimina el weak stub de `Bridge_VRAM_PublishMetrics` introducido en Plan 1; cleanup retroactivo, ver §4.5)

## 0.2 Definition of Done (DoD)

El plan está completo cuando:

- [ ] `src/backends/video/metrics_vram.h` y `metrics_vram.c` existen con el contenido de §4.9
- [ ] `src/backends/metrics/cvars_stub.c` confirma que la llamada a `Bridge_VRAM_CvarsInit()` (fuerte, sobreescribe el weak) está dentro de `Metrics_CvarsInit()` (§4.4)
- [ ] `src/backends/metrics/metrics_dispatcher.c` **NO** referencia `Bridge_VRAM_PublishMetrics` (eliminado del Plan 1 como cleanup, ya que el bridge ahora es event-driven)
- [ ] 4 hooks de renderer GL1 aplicados (§4.7):
  - `gl1_image.c::R_LoadPic` → `Bridge_VRAM_Account(image)` antes del return
  - `gl1_image.c::R_RendererFreeUnusedImages` → `Bridge_VRAM_Disaccount(image)` antes de `Mem_Zero`
  - `gl1_lightmap.c` (creación del atlas) → `Bridge_VRAM_AccountLightmap(bytes)` con `Bridge_VRAM_ResetLightmaps()` previo
  - `r_model.c::RE_EndRegistration` → `Bridge_VRAM_Recompute()` después de `R_FreeUnusedImages` (hook de seguridad, auto-llama)
- [ ] Comando consola `vram_recompute` registrado en `Bridge_VRAM_CvarsInit` para invocación manual de `Bridge_VRAM_Recompute` (mismo código que el hook, llamada manual)
- [ ] Warning mechanism: `PushAllGauges` publica `VRAM_Over` (0/1) y emite log one-shot al cruzar el threshold (`Used > Budget`). Log con formato: `VRAM WARNING: <used> MB / <budget> MB (<pct>%, +<over_kb> KB (+<over_mb> MB) over)` y `VRAM OK: ...` simétrico al volver. Sin spam entre eventos.
- [ ] `cl_metrics_mem 4` muestra `VRAM_*` gauges en columna derecha del `SCR_DrawMemOverlay` (3 líneas tocadas en `cl_metrics.c` para actualizar el filtro `PVR_*` → `VRAM_*`; ver §4.8)
- [ ] `cl_metrics_vram_budget` registrado en `cvars_stub.c` (default `"8"`)
- [ ] `objs_common.mk` lista `metrics_vram.o` en `BRIDGE_METRICS_OBJS_` (debug-only, opción A)
- [ ] `make pc.debug.gl` compila sin warnings
- [ ] `make pc` (release) compila sin warnings
- [ ] `make debug.gl` (DC debug) compila sin warnings
- [ ] Test §5.1 PC debug: `cl_metrics_mem 4` muestra `VRAM_Used` subiendo a ~5-6 MB y `VRAM_Pct` ~70 % al cargar `base1`; al cambiar a mapa ligero, `VRAM_Used` baja
- [ ] Test §5.1b PC debug (warning): `cl_metrics_vram_budget 1` con `base1` cargado → log one-shot `VRAM WARNING: ~5-6 MB / 1.0 MB (~500%, +<kb> KB (+<mb> MB) over)` aparece UNA vez; `VRAM_Over = 1` en el overlay. Restaurar `cl_metrics_vram_budget 8` → log `VRAM OK: ...` aparece una vez, `VRAM_Over = 0`.
- [ ] Test §5.2 PC debug: `vram_recompute` (consola) → `VRAM_Used` se resincroniza con el valor del walk sobre `r_images[]`
- [ ] Test §5.3 release: binario release más pequeño, `VRAM_Used` siempre 0 o no se publica
- [ ] `grep -rn "Bridge_VRAM" src/backends/video/metrics_vram.c src/backends/metrics/` confirma que las llamadas existen
- [ ] `grep -rn "ssize_t" src/backends/video/` retorna vacío (reemplazo portable aplicado)
- [ ] `grep -rn "r_vrambudget" src/` retorna vacío (renombrado a `cl_metrics_vram_budget`)
- [ ] `grep -rn "sw_image" src/backends/video/metrics_vram.c` retorna vacío (soft renderer no engancha)
- [ ] El usuario aprobó después de que las pruebas fueran satisfactorias

## 1. Contexto

Makroncast adapta Quake II a la Sega Dreamcast, que tenía **8 MB de VRAM** (PVR2) como presupuesto fijo para texturas, lightmaps y framebuffers. En PC ese límite no existe, lo que enmascara problemas de optimización que en Dreamcast serían fatales.

La conversación con Gemini (archivo `gemini`) concluye que la mejor opción para PC es **contabilidad manual**: calcular `width × height × bpp` por cada textura al subirla, mantener un contador global, y comparar contra el presupuesto de 8 MB. En Dreamcast ya existe `R_GetVRAMStats()` (extensión `GL_KOS`) que devuelve el valor real del PVR.

Este plan implementa esa contabilidad como un **bridge distributed** en `src/backends/video/metrics_vram.c`, siguiendo el patrón establecido por el Plan 1 (cada bridge con métricas tiene su propio `metrics_*.c`, conectado vía `Metrics_DispatchAll`).

## 2. Prerrequisitos

Este plan asume que **Plan 1 (`PLAN_REFACTOR_METRICS.md`) y Plan 2 (`PLAN_MEMORY_METRICS.md`)** ya están aplicados:

**De Plan 1** (infraestructura central en `src/backends/metrics/`):
- `metrics_common.h` expone **solo** la API runtime de bridges: `Metrics_SetGauge()`, `Metrics_DispatchAll()`, `Metrics_CvarsInit()`
- `metrics.h` (Tier-1, en `common/header/`) tiene macros inline, `metric_display_t` con `is_gauge`, extern `cl_stats_*`, y la macro `Metrics_Enabled()`. **NO** se incluyen runtime functions aquí para bridges — solo lo que tocan 100+ callsites.
- `cvars_stub.c` define `Metrics_CvarsInit()` (extensible, llama a `Bridge_VRAM_CvarsInit()`) y los punteros `cl_stats_*` (siempre-enlazado)
- `metrics_dispatcher.c` define `Metrics_DispatchAll()` (lista hardcodeada de publishers). **Este plan elimina retroactivamente la weak stub de `Bridge_VRAM_PublishMetrics` que Plan 1 introdujo**: el bridge VRAM ahora es event-driven y no necesita que el dispatcher lo llame por frame (ver §4.5).
- `metrics.c` (movido) tiene el storage y las definiciones de funciones. Sin `#ifdef ENABLE_METRICS` redundantes (el archivo entero es debug-only).
- `ENABLE_METRICS=1` en builds debug, `=0` en release (todo este plan es no-op en release)
- `Metrics_GetCount()` y `Metrics_GetDisplay(i)` se llaman como funciones en debug y se expanden a `0`/`NULL` en release
- `Metrics_Enabled()` es macro NULL-safe

**De Plan 2** (display de gauges + bridge RAM):
- `cl_stats_metrics` renombrado a **`cl_metrics_profiling`**; `cl_stats_mem` renombrado a **`cl_metrics_mem`**
- `src/client/cl_memory.c` **eliminado**; contenido absorbido en `src/client/cl_metrics.c`
- `SCR_DrawMemOverlay` ya existe en `cl_metrics.c` con `ShouldDisplayMemGauge` modo 4 = `VRAM_*` y routing a columna derecha vía `MemColumnFor` (renombrado en este plan desde `PVR_*`)
- Hint `(VRAM bridge not loaded)` ya en su sitio (en `SCR_DrawMemOverlay` cuando no hay gauges `VRAM_*` publicados)
- `Bridge_RAM_PublishMetrics` ya publica `RAM_*` gauges; la convención `VRAM_*` está reservada para este plan
- Per-bridge cvar pattern: `cl_metrics_ram` registrado en `cvars_stub.c`. (Este plan **no introduce** `cl_metrics_vram`; el bridge se enciende/apaga vía `cl_metrics_mem N`.)

**CAMBIO respecto al plan original:** este plan **sí modifica `cl_metrics.c`** (3 líneas, ver §4.8), porque el prefijo del gauge se renombra de `PVR_*` (nombre del chip de DC, engañoso en PC) a `VRAM_*` (genérico, aplica a ambas plataformas). Esto requiere actualizar el filtro, el routing y el hint en `cl_metrics.c` que Plan 2 dejó hardcoded para `PVR_*`.

**Build system** (de Plan 1):
- `-I$(MAKRONCAST_SRC)/backends/metrics` añadido a `WRAP_INC` (necesario para que `metrics_vram.c` encuentre `metrics_common.h` via `#include "../metrics/metrics_common.h"`)

## 3. Objetivo

Publicar 5 gauges que representen el uso de VRAM, **actualizados solo cuando el dato cambia** (no cada frame):

| Gauge | Significado | Unidades |
|---|---|---|
| `VRAM_Used` | Bytes consumidos por texturas + atlas de lightmaps | bytes |
| `VRAM_Budget` | Denominador configurable (`cl_metrics_vram_budget`, MB) | bytes |
| `VRAM_Free` | `Budget - Used` (no negativo, 0 si overflow) | bytes |
| `VRAM_Pct` | Porcentaje de uso (puede exceder 100 si `Used > Budget`) | 0-∞ |
| `VRAM_Over` | Flag binario de overage: 0 bajo budget, 1 sobre budget | 0/1 |

**Modelo event-driven**: cada vez que `Account`, `Disaccount`, `AccountLightmap`, `ResetLightmaps` o `Recompute` modifican el contador interno, se re-empujan los 5 gauges vía una función helper `PushAllGauges()` (privada al `.c`). Si no hay cambios (frame estático, nadie carga/libera texturas), **no hay trabajo**. Sin dispatcher por frame, sin overhead.

**Warning (A+B)**: además de publicar `VRAM_Over`, `PushAllGauges` detecta el cruce de threshold (de 0 a 1 o viceversa) y emite un log one-shot en consola con el overage explícito. Sin spam entre eventos. El usuario es avisado **una vez** al cruzar a over, **una vez** al volver. El juego **nunca colapsa**.

El **display** ya está implementado por Plan 2 en `SCR_DrawMemOverlay` (modo 4 de `cl_metrics_mem`, columna derecha del layout 2-col). Este plan **edita 3 líneas en `cl_metrics.c`** (rename del prefijo del filtro, ver §4.8).

## 4. Diseño

### 4.1 Ubicación (arquitectura distribuida)

El código de tracking de VRAM vive **dentro del bridge de video**, no en `backends/metrics/`. Esto es el patrón distribuido del Plan 1: cada bridge con métricas tiene su propio `metrics_*.c` co-localizado con su lógica de bridge.

```
src/backends/metrics/                  ← infraestructura central (Plan 1)
├── metrics.c                          ← storage + frame lifecycle
├── metrics_common.h                   ← API runtime para bridges (SetGauge, CvarsInit, DispatchAll)
├── cvars_stub.c                       ← cvar pointers + Metrics_CvarsInit (extensible)
└── metrics_dispatcher.c               ← lista hardcodeada de publishers

src/backends/video/                    ← bridge de video (NUEVO en este plan)
├── metrics_vram.c                     ← tracking de VRAM (Plan 2)
├── metrics_vram.h                     ← API interna
└── ... (otros archivos del bridge existentes: gfx_*.c, vid_*.c)
```

**Razón de la co-localización:**
- El cálculo de bytes depende de la plataforma (DC=2bpp, PC=4bpp) — es lógica de video.
- Si en el futuro se migra AICA → `backends/sound/metrics_aica.c`; KOS RAM → `backends/ram/metrics_kos.c`. Cada métrica cerca de su bridge.
- `metrics_dispatcher.c` ya **no** necesita línea para el bridge VRAM (diseño event-driven). El bridge se auto-publica cuando hay cambios reales en texturas/lightmaps (ver §4.5).

### 4.2 Cálculo de bytes por imagen

`src/backends/video/metrics_vram.c`:

```c
#include "../metrics/metrics_common.h"   /* Metrics_SetGauge, ENABLE_METRICS */
#include "../../common/header/memory.h"  /* MEM_MB, MEM_KB */
#include "../../client/refresh/r_shared.h"  /* image_t, imagetype_t */

int Bridge_VRAM_GetBpp(const image_t *img) {
    if (!img) return 0;
    if (img->paletted) return 1;            /* GL_COLOR_INDEX8_EXT */
#ifdef PLATFORM_DC
    return 2;                                /* PVR cuantiza a RGBA4/RGB565 */
#else
    return 4;                                /* PC: RGBA8888 */
#endif
}

size_t Bridge_VRAM_ComputeImageBytes(const image_t *img) {
    if (!img || !img->upload_width || !img->upload_height) return 0;
    int bpp = Bridge_VRAM_GetBpp(img);
    if (!bpp) return 0;

    if (img->scrap) {
        int used_w = (int)((img->sh - img->sl) * img->upload_width);
        int used_h = (int)((img->th - img->tl) * img->upload_height);
        return (size_t)used_w * used_h * bpp;
    }
    size_t base = (size_t)img->upload_width * img->upload_height * bpp;
    if (img->type != it_pic && img->type != it_sky) {
        base += base / 3;  /* cadena mipmap completa ≈ +33% */
    }
    return base;
}
```

### 4.3 Contador global + publicación event-driven

```c
static size_t vram_bytes_used     = 0;
static size_t lightmap_vram_bytes = 0;  /* atlas de lightmaps, separado */
static int    prev_over           = 0;  /* estado anterior del warning (one-shot) */

/* === Helper privado: re-empuja los 5 gauges cuando el contador cambia === */
static void PushAllGauges(void) {
    if (!ENABLE_METRICS) return;
    size_t used   = vram_bytes_used + lightmap_vram_bytes;
    size_t budget = Bridge_VRAM_GetBudget();
    int    pct    = Bridge_VRAM_GetPercent();
    size_t free_b = (used < budget) ? (budget - used) : 0;
    int    over   = (budget > 0 && used > budget) ? 1 : 0;  /* budget=0 desactiva el warning */

    Metrics_SetGauge("VRAM_Used",   (double)used);
    Metrics_SetGauge("VRAM_Budget", (double)budget);
    Metrics_SetGauge("VRAM_Free",   (double)free_b);
    Metrics_SetGauge("VRAM_Pct",    (double)pct);
    Metrics_SetGauge("VRAM_Over",   (double)over);

    /* === Warning one-shot: loguea solo cuando el flag de overage CAMBIA === */
    if (over != prev_over) {
        if (over) {
            /* Entrando a over: log con overage explícito en KB (+MB en paréntesis) */
            size_t over_bytes = used - budget;
            Com_Printf("VRAM WARNING: %.1f MB / %.1f MB (%.0f%%, +%lu KB (+%.1f MB) over)\n",
                       used / 1048576.0, budget / 1048576.0, (double)pct,
                       (unsigned long)(over_bytes / 1024),
                       over_bytes / 1048576.0);
        } else {
            /* Saliendo de over: log simétrico con under-budget */
            size_t under_bytes = budget - used;
            Com_Printf("VRAM OK: %.1f MB (%.0f%%, under budget by %lu KB (%.1f MB))\n",
                       used / 1048576.0, (double)pct,
                       (unsigned long)(under_bytes / 1024),
                       under_bytes / 1048576.0);
        }
        prev_over = over;
    }
}

void Bridge_VRAM_Account(const image_t *img) {
    if (!ENABLE_METRICS) return;
    vram_bytes_used += Bridge_VRAM_ComputeImageBytes(img);
    PushAllGauges();
}

void Bridge_VRAM_Disaccount(const image_t *img) {
    if (!ENABLE_METRICS) return;
    size_t before = vram_bytes_used;
    vram_bytes_used -= Bridge_VRAM_ComputeImageBytes(img);
    /* Detección de underflow portable (sin ssize_t): si restamos y el
     * resultado es mayor que antes, hubo wrap-around. Saturar a 0. */
    if (vram_bytes_used > before) vram_bytes_used = 0;
    PushAllGauges();
}

void Bridge_VRAM_AccountLightmap(size_t bytes) {
    if (!ENABLE_METRICS) return;
    lightmap_vram_bytes += bytes;
    PushAllGauges();
}

void Bridge_VRAM_ResetLightmaps(void) {
    if (!ENABLE_METRICS) return;
    lightmap_vram_bytes = 0;
    PushAllGauges();
}
```

**Por qué event-driven**: el contador cambia cuando algo carga/libera texturas. Publicar el gauge en cada Account/Disaccount garantiza que el overlay siempre muestra el valor real del momento del último cambio. Si el frame está quieto, no hay trabajo. Si hay 50 Accounted en un frame, hay 50 pushes — pero solo cuando realmente ocurren. Sin overhead cuando no hay cambios (que es lo común).

**Por qué el warning es one-shot con `prev_over`**: si en cada `PushAllGauges` se logueara el estado, habría spam — cargar 50 texturas sobre el budget dispararía 50 logs idénticos. Con `prev_over`, solo se loguea cuando el flag **cambia** (0→1 al cruzar el threshold, 1→0 al volver). Cero spam, máxima información en el momento del cruce.

`PushAllGauges` es `static` (privado al `.c`); la API pública del bridge son las 4 funciones de Account/Disaccount/etc. + `Recompute`. **No hay `Bridge_VRAM_PublishMetrics`**: el dispatcher no necesita llamarnos por frame.

### 4.4 Cvars y registro

```c
static cvar_t *cl_metrics_vram_budget = NULL;

void Bridge_VRAM_CvarsInit(void) {
    if (!ENABLE_METRICS) return;
    cl_metrics_vram_budget = Cvar_Get("cl_metrics_vram_budget", "8", CVAR_ARCHIVE);
    Cmd_AddCommand("vram_recompute", Bridge_VRAM_Recompute);
}

size_t Bridge_VRAM_GetUsed(void) {
    return vram_bytes_used + lightmap_vram_bytes;
}

size_t Bridge_VRAM_GetBudget(void) {
    if (!cl_metrics_vram_budget) return MEM_MB(8);
    return MEM_MB((size_t)cl_metrics_vram_budget->value);
}

int Bridge_VRAM_GetPercent(void) {
    size_t b = Bridge_VRAM_GetBudget();
    if (!b) return 0;
    return (int)(Bridge_VRAM_GetUsed() * 100 / b);
}
```

Uso de `MEM_MB` consistente con el resto del proyecto (`bridge_ram.h`, `ram_main.c:80`).

**Naming extensible**: el prefijo `cl_metrics_<topic>_budget` se reutilizará para `cl_metrics_ram_budget`, `cl_metrics_sram_budget`, `cl_metrics_managed_budget`, `cl_metrics_hunk_budget` en planes futuros. Por ahora solo VRAM.

**El budget NO es un límite real**: no hay `_warn` ni `_lock` ni rechazo de texturas. Es solo el denominador para `VRAM_Pct`. El juego nunca colapsa por excederlo.

`Bridge_VRAM_CvarsInit()` ya está siendo llamado desde `Metrics_CvarsInit()` en `src/backends/metrics/cvars_stub.c` (el weak stub de Plan 1 se sobreescribe con esta versión fuerte). El comando `vram_recompute` permite invocar `Bridge_VRAM_Recompute()` manualmente desde la consola.

### 4.5 Publicación event-driven (sin dispatcher, sin `Bridge_VRAM_PublishMetrics`)

**No hay `Bridge_VRAM_PublishMetrics`**. La publicación es event-driven: cuando algo cambia el contador (Account/Disaccount/AccountLightmap/ResetLightmaps/Recompute), se llama al helper privado `PushAllGauges()` (definido en §4.3) que re-empuja los 4 gauges vía `Metrics_SetGauge()`.

**Implicaciones**:
- `src/backends/metrics/metrics_dispatcher.c` **no** necesita un extern ni un call para el bridge VRAM. **Elimina** la weak stub de `Bridge_VRAM_PublishMetrics` que Plan 1 dejó (cleanup de código legacy).
- Sin overhead por frame. Si no hay cambios en texturas, no hay pushes; el gauge mantiene su valor anterior en el storage de `metrics.c` (gauge es persistente, no se resetea por frame, ver Plan 1 `Metrics_EndFrame`).
- El overlay `SCR_DrawMemOverlay` lee el valor más reciente del storage cuando el usuario tiene `cl_metrics_mem 4` activo.

**Razón del rediseño** (vs. dispatcher por frame): un gauge no es un timer. Si el dato no cambia frame a frame, no hay razón para re-publicarlo 60 veces por segundo. Publicar al ritmo de los cambios reales minimiza trabajo y refleja la semántica del gauge (valor instantáneo, no muestreo).

### 4.6 Auditoría: `Bridge_VRAM_Recompute`

Recorre `r_images[]` y resincroniza el contador desde cero. Se invoca desde **dos lugares**:

1. **Hook automático en `RE_EndRegistration`** (después de `R_FreeUnusedImages`): el flujo natural de "termina registro → libera viejas → carga nuevas". `Recompute` aquí valida que el contador no haya driftado durante el ciclo. Es **la red de seguridad** para detectar bugs donde Account/Disaccount se olvidó.
2. **Consola `vram_recompute`**: herramienta de diagnóstico manual. Mismo código, llamada desde el usuario.

**Por qué el hook solo en `RE_EndRegistration` y no en `vid_restart`**: `vid_restart` actualiza el renderer completamente (cambio de resolución, swap GL↔soft, etc.), y puede dispararse múltiples veces en una sesión. Cada disparo recalcularía `r_images[]` desde cero, lo cual es trabajo innecesario en escenarios donde el contador ya está bien (Account/Disaccount sigue funcionando). `RE_EndRegistration` es el punto donde el flujo de "se libera lo viejo, se carga lo nuevo" **necesariamente** pasa, así que ahí es donde Recompute tiene valor real.

```c
/* r_images y numr_images están declarados en r_shared.h */
void Bridge_VRAM_Recompute(void) {
    if (!ENABLE_METRICS) return;
    Com_DPrintf("VRAM: recomputing from r_images[]\n");
    vram_bytes_used     = 0;
    lightmap_vram_bytes = 0;   /* el caller debe invocar ResetLightmaps + AccountLightmap
                                * si quiere recontar el atlas; aquí solo reseteamos */

    for (int i = 0; i < numr_images; i++) {
        if (r_images[i].registration_sequence > 0) {
            vram_bytes_used += Bridge_VRAM_ComputeImageBytes(&r_images[i]);
        }
    }
    PushAllGauges();
}
```

**Limitación**: el walk sobre `r_images[]` solo cuenta texturas, **no** lightmaps (el atlas de lightmaps no está en `r_images`). Si el caller quiere un recompute total (texturas + lightmaps), debe invocar después `Bridge_VRAM_ResetLightmaps()` + `Bridge_VRAM_AccountLightmap(<bytes del atlas actual>)` manualmente. **El hook en `RE_EndRegistration` no hace esto** — el lightmap se mantiene en su propio contador event-driven. Queda como trabajo futuro leer el tamaño del atlas activo en `gl1_lightmap.c` para hacer un recompute completo.

### 4.7 Hooks en los renderers

**`src/client/refresh/gl1/gl1_image.c`** — en `R_LoadPic` (línea ~1571, antes del `return image;`):

```c
#ifdef ENABLE_METRICS
Bridge_VRAM_Account(image);
#endif
```

**`src/client/refresh/gl1/gl1_image.c`** — en `R_RendererFreeUnusedImages` (línea ~1627, antes de `Mem_Zero`):

```c
#ifdef ENABLE_METRICS
Bridge_VRAM_Disaccount(image);
#endif
```

**`src/client/refresh/gl1/gl1_lightmap.c`** — el atlas de lightmaps se cuenta aparte. En la creación del atlas (línea ~339, después de `glTexImage2D`) sumar; **antes de re-acumular** (cuando el atlas se recrea por mapa) resetear:

```c
#ifdef ENABLE_METRICS
/* Si el atlas se recrea (cambio de mapa), resetear el contador previo. */
Bridge_VRAM_ResetLightmaps();
Bridge_VRAM_AccountLightmap(BLOCK_WIDTH * BLOCK_HEIGHT * LIGHTMAP_BYTES);
#endif
```

**`src/client/refresh/r_model.c`** — en `RE_EndRegistration` (después de `R_FreeUnusedImages`), hook de **recompute de seguridad** que resincroniza el contador caminando `r_images[]`:

```c
void RE_EndRegistration(void)
{
    // ... código existente ...
    R_FreeUnusedImages();

#ifdef ENABLE_METRICS
    Bridge_VRAM_Recompute();   /* detecta drift del contador incremental */
#endif
}
```

**`sw_image.c` (software renderer) — NO se engancha**. Las texturas del soft renderer se almacenan en RAM del sistema (no en VRAM) y ya se cuentan en el bridge RAM vía `TAG_TEXTURE` (`RAM_TAG_Tex`). Enganchar aquí duplicaría el conteo y mezclaría dominios (VRAM vs RAM) con semánticas distintas.

**`gl1_model.c` y `vid_restart` — NO se enganchan**. `gl1_model.c` no es el lugar natural para recompute (su flujo es carga de modelos, no fin de registro). `vid_restart` se descartó porque actualiza el renderer y dispararía recomputes innecesarios en escenarios donde el contador ya está bien (Account/Disaccount sigue funcionando). El recompute vive en `RE_EndRegistration` que es el punto donde el flujo de "libera viejas, carga nuevas" necesariamente pasa.

### 4.8 Display (3 ediciones en `cl_metrics.c` por rename del prefijo)

El display de los gauges `VRAM_*` **ya está implementado en `SCR_DrawMemOverlay`** por Plan 2, pero Plan 2 lo dejó hardcoded para `PVR_*`. Este plan renombra el prefijo y, por tanto, **edita 3 líneas en `cl_metrics.c`**:

```c
// en ShouldDisplayMemGauge (modo 4):
- if (mode == 4) return (strncmp(name, "PVR_", 4) == 0);
+ if (mode == 4) return (strncmp(name, "VRAM_", 5) == 0);

// en MemColumnFor (columna derecha):
- if (strncmp(name, "PVR_", 4) == 0) return MEM_COL_RIGHT;
+ if (strncmp(name, "VRAM_", 5) == 0) return MEM_COL_RIGHT;

// hint "bridge not loaded":
- if (mode == 4) hint = "(PVR bridge not loaded)";
+ if (mode == 4) hint = "(VRAM bridge not loaded)";
```

**Razón del rename:** `PVR` es nombre del chip de Dreamcast (PowerVR2). El accounting que implementa este plan aplica a **ambas** plataformas (DC=2bpp, PC=4bpp); el código corre en ambas. Usar `PVR_*` como prefijo de gauge era engañoso en PC. `VRAM_*` es genérico, semánticamente correcto, y alinea el prefijo con el resto del plan (cvar `cl_metrics_vram_budget`, funciones `Bridge_VRAM_*`, título del documento).

El resto del flujo de display (formato MB/KB, layout 2-col, routing general) ya está implementado por Plan 2 y no se toca. El usuario activa el overlay con `cl_metrics_mem 4`.

### 4.9 Contenido final de los archivos (assembled)

#### 4.9.1 `src/backends/video/metrics_vram.h`

```c
/*
 * Makroncast - metrics_vram.h
 *
 * [Native Makroncast Module]
 *
 * API interna del bridge distributed de tracking de VRAM.
 * Co-localizado con el bridge de video (no en backends/metrics/).
 *
 * Implementa la contabilidad manual de bytes consumidos por texturas
 * y lightmaps, replicando el comportamiento del PVR2 de Dreamcast (8 MB).
 *
 * Solo se compila en MODE=debug. En release, Metrics_SetGauge() y los
 * hooks externos son no-ops, así que el .o puede enlazarse sin coste.
 *
 * NOTA sobre tipos: el header NO incluye "client/refresh/r_shared.h" para
 * evitar acoplamiento. La struct image_t se forward-declara aquí; la
 * definición completa vive en el .c (único callsite que la usa).
 */

#ifndef METRICS_VRAM_H
#define METRICS_VRAM_H

#include <stddef.h>   /* size_t */

/* Forward-declaration: image_t vive en client/refresh/r_shared.h. */
struct image_s;
typedef struct image_s image_t;

/* === Cvars y registro (llamado desde cvars_stub.c) === */
void Bridge_VRAM_CvarsInit(void);

/* === Hooks del renderer (llamados desde gl1_image.c, gl1_lightmap.c) === */
void Bridge_VRAM_Account(const image_t *img);
void Bridge_VRAM_Disaccount(const image_t *img);
void Bridge_VRAM_AccountLightmap(size_t bytes);
void Bridge_VRAM_ResetLightmaps(void);

/* === Auditoría (hook en r_model.c::RE_EndRegistration + consola vram_recompute) === */
void Bridge_VRAM_Recompute(void);

/* NOTA: no hay Bridge_VRAM_PublishMetrics. La publicación es event-driven
 * (ver §4.5): cada Account/Disaccount/etc. empuja los 4 gauges vía el
 * helper privado PushAllGauges() en el .c. No hay dispatcher por frame. */

#endif /* METRICS_VRAM_H */
```

#### 4.9.2 `src/backends/video/metrics_vram.c`

```c
/*
 * Makroncast - metrics_vram.c
 *
 * [Native Makroncast Module]
 *
 * Implementación del tracking de VRAM estilo Dreamcast (PVR2).
 * Contabilidad manual de bytes por textura según el patrón:
 *   - DC: 2 bpp (PVR cuantiza a RGBA4/RGB565)
 *   - PC: 4 bpp (RGBA8888)
 *   - +33% por cadena mipmap (excepto it_pic y it_sky)
 *   - Scrap: solo la sub-región usada
 *   - Lightmaps: 128x128x128x4 BPP en el peor caso (separado)
 *
 * Publicación event-driven (sin dispatcher por frame). Los 5 gauges
 *   - VRAM_Used   (bytes)
 *   - VRAM_Budget (bytes, configurable via cl_metrics_vram_budget)
 *   - VRAM_Free   (bytes, Budget - Used)
 *   - VRAM_Pct    (porcentaje 0-∞)
 *   - VRAM_Over   (0/1, flag binario de overage vs budget)
 * se empujan vía Metrics_SetGauge() desde el helper privado PushAllGauges(),
 * llamado al final de cada Account/Disaccount/AccountLightmap/ResetLightmaps/Recompute.
 *
 * Warning: PushAllGauges detecta el cruce del threshold Used > Budget y emite
 * un log one-shot en consola con el overage explícito en KB (+MB en paréntesis).
 * Sin spam entre eventos (el flag se loguea solo cuando CAMBIA).
 *
 * Se compila en MODE=debug; en release los hooks son no-ops.
 *
 * NOTA sobre includes: aquí sí se incluye r_shared.h porque es el único
 * callsite que necesita la definición completa de image_t. El header
 * (.h) usa forward-declaration para evitar acoplamiento.
 */

#include "../metrics/metrics_common.h"           /* Metrics_SetGauge, ENABLE_METRICS */
#include "../../common/header/memory.h"          /* MEM_MB */
#include "../../client/refresh/r_shared.h"       /* image_t, r_images, numr_images, it_pic, it_sky */
#include "metrics_vram.h"                        /* API propia */

/* === Estado global === */
static size_t vram_bytes_used     = 0;
static size_t lightmap_vram_bytes = 0;
static int    prev_over           = 0;  /* estado anterior del warning (one-shot) */

/* === Cvars === */
static cvar_t *cl_metrics_vram_budget = NULL;

/* === Cálculo de bytes === */

int Bridge_VRAM_GetBpp(const image_t *img) {
    if (!img) return 0;
    if (img->paletted) return 1;            /* GL_COLOR_INDEX8_EXT */
#ifdef PLATFORM_DC
    return 2;                                /* PVR cuantiza a RGBA4/RGB565 */
#else
    return 4;                                /* PC: RGBA8888 */
#endif
}

size_t Bridge_VRAM_ComputeImageBytes(const image_t *img) {
    if (!img || !img->upload_width || !img->upload_height) return 0;
    int bpp = Bridge_VRAM_GetBpp(img);
    if (!bpp) return 0;

    if (img->scrap) {
        int used_w = (int)((img->sh - img->sl) * img->upload_width);
        int used_h = (int)((img->th - img->tl) * img->upload_height);
        return (size_t)used_w * used_h * bpp;
    }
    size_t base = (size_t)img->upload_width * img->upload_height * bpp;
    if (img->type != it_pic && img->type != it_sky) {
        base += base / 3;  /* cadena mipmap completa ≈ +33% */
    }
    return base;
}

/* === Getters (usados por PushAllGauges) === */

static size_t ComputeBudget(void) {
    if (!cl_metrics_vram_budget) return MEM_MB(8);
    return MEM_MB((size_t)cl_metrics_vram_budget->value);
}

static int ComputePercent(size_t used, size_t budget) {
    if (!budget) return 0;
    return (int)(used * 100 / budget);
}

/* === Helper privado: re-empuja los 5 gauges + warning one-shot cuando el contador cambia === */

static void PushAllGauges(void) {
    if (!ENABLE_METRICS) return;
    size_t used   = vram_bytes_used + lightmap_vram_bytes;
    size_t budget = ComputeBudget();
    int    pct    = ComputePercent(used, budget);
    size_t free_b = (used < budget) ? (budget - used) : 0;
    int    over   = (budget > 0 && used > budget) ? 1 : 0;  /* budget=0 desactiva el warning */

    Metrics_SetGauge("VRAM_Used",   (double)used);
    Metrics_SetGauge("VRAM_Budget", (double)budget);
    Metrics_SetGauge("VRAM_Free",   (double)free_b);
    Metrics_SetGauge("VRAM_Pct",    (double)pct);
    Metrics_SetGauge("VRAM_Over",   (double)over);

    /* === Warning one-shot: loguea solo cuando el flag de overage CAMBIA === */
    if (over != prev_over) {
        if (over) {
            /* Entrando a over: log con overage explícito en KB (+MB en paréntesis) */
            size_t over_bytes = used - budget;
            Com_Printf("VRAM WARNING: %.1f MB / %.1f MB (%.0f%%, +%lu KB (+%.1f MB) over)\n",
                       used / 1048576.0, budget / 1048576.0, (double)pct,
                       (unsigned long)(over_bytes / 1024),
                       over_bytes / 1048576.0);
        } else {
            /* Saliendo de over: log simétrico con under-budget */
            size_t under_bytes = budget - used;
            Com_Printf("VRAM OK: %.1f MB (%.0f%%, under budget by %lu KB (%.1f MB))\n",
                       used / 1048576.0, (double)pct,
                       (unsigned long)(under_bytes / 1024),
                       under_bytes / 1048576.0);
        }
        prev_over = over;
    }
}

/* === Hooks del renderer (llamados desde gl1_image.c, gl1_lightmap.c) === */

void Bridge_VRAM_Account(const image_t *img) {
    if (!ENABLE_METRICS) return;
    vram_bytes_used += Bridge_VRAM_ComputeImageBytes(img);
    PushAllGauges();
}

void Bridge_VRAM_Disaccount(const image_t *img) {
    if (!ENABLE_METRICS) return;
    size_t before = vram_bytes_used;
    vram_bytes_used -= Bridge_VRAM_ComputeImageBytes(img);
    /* Detección de underflow portable: si restamos y el resultado es
     * mayor que antes, hubo wrap-around. Saturar a 0. */
    if (vram_bytes_used > before) vram_bytes_used = 0;
    PushAllGauges();
}

void Bridge_VRAM_AccountLightmap(size_t bytes) {
    if (!ENABLE_METRICS) return;
    lightmap_vram_bytes += bytes;
    PushAllGauges();
}

void Bridge_VRAM_ResetLightmaps(void) {
    if (!ENABLE_METRICS) return;
    lightmap_vram_bytes = 0;
    PushAllGauges();
}

/* === Cvars y comando consola === */

void Bridge_VRAM_CvarsInit(void) {
    if (!ENABLE_METRICS) return;
    cl_metrics_vram_budget = Cvar_Get("cl_metrics_vram_budget", "8", CVAR_ARCHIVE);
    Cmd_AddCommand("vram_recompute", Bridge_VRAM_Recompute);
}

/* === Auditoría (hook en r_model.c::RE_EndRegistration + consola vram_recompute) === */

/* r_images y numr_images están declarados en r_shared.h */
void Bridge_VRAM_Recompute(void) {
    if (!ENABLE_METRICS) return;
    Com_DPrintf("VRAM: recomputing from r_images[]\n");
    vram_bytes_used     = 0;
    lightmap_vram_bytes = 0;   /* el caller puede re-AccountLightmap si quiere */

    for (int i = 0; i < numr_images; i++) {
        if (r_images[i].registration_sequence > 0) {
            vram_bytes_used += Bridge_VRAM_ComputeImageBytes(&r_images[i]);
        }
    }
    PushAllGauges();
}
```

### 4.10 Reemplazos exactos de los hooks

Para los 4 hooks del renderer GL1, aquí está el código exacto a aplicar:

#### 4.10.1 `src/client/refresh/gl1/gl1_image.c`

**Hook 1 — `R_LoadPic`** (justo antes del `return image;` en la línea ~1571):

```c
// ANTES (línea ~1570):
    image->scale_v = uploaded_scale_v;

    if (realwidth && realheight)
    {
        // ... código existente ...
    }
    // ... más código ...
    return image;
}

// DESPUÉS: añadir la línea ANTES de `return image;`:
#ifdef ENABLE_METRICS
    Bridge_VRAM_Account(image);
#endif
    return image;
```

**Hook 2 — `R_RendererFreeUnusedImages`** (justo antes de `Mem_Zero(image, sizeof(*image));` en la línea ~1627):

```c
// ANTES (línea ~1627):
        /* free it */
        glDeleteTextures(1, (GLuint *)&image->texnum);
        Mem_Zero(image, sizeof(*image));
    }
}

// DESPUÉS: añadir la línea ANTES de `Mem_Zero`:
#ifdef ENABLE_METRICS
        Bridge_VRAM_Disaccount(image);
#endif
        /* free it */
        glDeleteTextures(1, (GLuint *)&image->texnum);
        Mem_Zero(image, sizeof(*image));
    }
}
```

#### 4.10.2 `src/client/refresh/gl1/gl1_lightmap.c`

**Hook 3 — creación / re-creación del atlas de lightmaps** (línea ~339, después de `glTexImage2D`):

```c
// ANTES (línea ~339):
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LIGHTMAP_FORMAT, BLOCK_WIDTH, BLOCK_HEIGHT,
                 0, GL_LIGHTMAP_FORMAT, GL_UNSIGNED_BYTE, lightmap_buffer);

// DESPUÉS: añadir después:
#ifdef ENABLE_METRICS
    /* Si el atlas se recrea (cambio de mapa), resetear el contador previo
     * antes de acumular el nuevo; si es la primera vez, el reset es no-op. */
    Bridge_VRAM_ResetLightmaps();
    Bridge_VRAM_AccountLightmap(BLOCK_WIDTH * BLOCK_HEIGHT * LIGHTMAP_BYTES);
#endif
```

**Por qué ambos:** `Bridge_VRAM_ResetLightmaps()` previene que el contador de lightmaps crezca sin límite entre mapas (cada `R_LoadPic`/cambio de mapa recrea el atlas). Sin el reset, tras N cambios de mapa, `lightmap_vram_bytes` reflejaría N atlas, no 1.

#### 4.10.3 `src/client/refresh/r_model.c`

**Hook 4 — `RE_EndRegistration`** (después de `R_FreeUnusedImages`):

```c
// ANTES (línea ~256):
void RE_EndRegistration(void)
{
    // ... código existente ...
    R_FreeUnusedImages();
}

// DESPUÉS: añadir después:
void RE_EndRegistration(void)
{
    // ... código existente ...
    R_FreeUnusedImages();

#ifdef ENABLE_METRICS
    Bridge_VRAM_Recompute();   /* hook de seguridad: detecta drift */
#endif
}
```

#### 4.10.4 `objs_common.mk`

Añadir `metrics_vram.o` a `BRIDGE_METRICS_OBJS_` (opción A — condicional debug):

```makefile
ifeq ($(MODE),debug)
  BRIDGE_METRICS_OBJS_ := \
    $(MAKRONCAST_SRC)/backends/metrics/metrics.o \
    $(MAKRONCAST_SRC)/backends/metrics/metrics_dispatcher.o \
    $(MAKRONCAST_SRC)/backends/metrics/cvars_stub.o \     # ya está (Plan 1)
    $(MAKRONCAST_SRC)/backends/ram/metrics_ram.o \        # ya está (Plan 2)
    $(MAKRONCAST_SRC)/backends/video/metrics_vram.o       # ← NUEVO
else
  BRIDGE_METRICS_OBJS_ :=
endif
```

**CLEANUP de Plan 1 (en este plan):** el dispatcher `src/backends/metrics/metrics_dispatcher.c` ya NO referencia `Bridge_VRAM_PublishMetrics`. Eliminar la weak stub declaration y la llamada en `Metrics_DispatchAll`. La weak stub se introdujo en Plan 1 anticipando que este plan la usaría; al no usarse (diseño event-driven), se limpia para evitar código muerto. **Este es un cambio retroactivo sobre Plan 1 — documentar en commit.**

**Opción A (recomendada)**: el `.o` solo se enlaza en debug. En release el binario es estrictamente más pequeño (verificable con `ls -l build/makroncast_pc64_gl_*`).

## 5. Verificación

### 5.1 PC debug

```bash
make pc.debug.gl
./build/makroncast_pc64_gl_debug
```

1. Activar overlay de gauges: `cl_metrics_mem 4`
2. Cargar `base1` (mapa pesado).
3. Observar `VRAM_Used` subir a ~5-6 MB, `VRAM_Pct` en ~70 %, `VRAM_Over = 0` (asumiendo `cl_metrics_vram_budget 8` por default).
4. Cambiar a mapa más ligero: `VRAM_Used` debe bajar (el contador se resincroniza vía Disaccount/Account).

### 5.1b Warning mechanism

Continuando con el mismo binario, `base1` cargado:

1. `cl_metrics_vram_budget 1` — el budget baja a 1 MB. `VRAM_Used` (~5-6 MB) supera el budget.
   - En el overlay: `VRAM_Over = 1`.
   - En consola: aparece **una sola vez** el log:
     ```
     VRAM WARNING: 5.4 MB / 1.0 MB (540%, +4506 KB (+4.4 MB) over)
     ```
2. Cargar más texturas (cambiar a `boss2` o similar) → `VRAM_Used` sube, `VRAM_Over` sigue en 1, **NO** aparece más el log (one-shot).
3. `cl_metrics_vram_budget 16` — el budget sube a 16 MB. `VRAM_Used` (~5-6 MB) ya está bajo.
   - En consola: aparece **una sola vez** el log:
     ```
     VRAM OK: 5.4 MB (33%, under budget by 11059 KB (10.8 MB))
     ```
   - En el overlay: `VRAM_Over = 0`.
4. Volver a bajar el budget: `cl_metrics_vram_budget 1` → vuelve a aparecer `VRAM WARNING` (un solo log).

**Verificación clave**: durante toda la sesión, los logs `VRAM WARNING`/`VRAM OK` aparecen **máximo 1 vez cada uno** por cruce de threshold. Sin spam.

### 5.2 Recompute manual

```bash
# Mismo binario, mismo mapa cargado
vram_recompute
```

1. Observar log: `VRAM: recomputing from r_images[]` (via `Com_DPrintf`).
2. `VRAM_Used` se resincroniza con el valor del walk sobre `r_images[]` + push via `PushAllGauges`. Si difiere del valor incremental, hay drift (por Account/Disaccount perdido). El log avisa.
3. `vram_recompute` solo afecta texturas (`r_images[]`); no toca el atlas de lightmaps. Si se sospecha drift en lightmaps, el hook de `RE_EndRegistration` los resincroniza (cuando el flujo pasa por EndRegistration).

### 5.2.1 Recompute automático (hook de `RE_EndRegistration`)

El hook `Bridge_VRAM_Recompute()` en `RE_EndRegistration` se dispara **automáticamente** al final de cada registro (típicamente al cambiar de mapa o al iniciar). Verificación:

1. Cargar mapa A. Anotar `VRAM_Used`.
2. Cambiar a mapa B. Esperar a que el cambio termine (un par de frames).
3. `VRAM_Used` debe reflejar el estado del nuevo mapa (Disaccount de A + Account de B + Recompute valida). El log `VRAM: recomputing from r_images[]` aparece una vez por cambio de registro.

Si el log no aparece, el hook no se está disparando — verificar la posición de la línea en `r_model.c` (debe ser **después** de `R_FreeUnusedImages`).


### 5.3 Modo release

```bash
make pc               # Construye gl/soft × debug/release
./build/makroncast_pc64_gl_release
```

`VRAM_Used` debe ser siempre 0 o no aparecer en el overlay (los hooks están detrás de `#ifdef ENABLE_METRICS=0` y `metrics_vram.o` no se enlaza). El binario debe ser **más pequeño** que el debug.

Verificar tamaño:

```bash
ls -l build/makroncast_pc64_gl_*
# debug > release

# Verificar que los símbolos del bridge no aparecen en release:
nm build/makroncast_pc64_gl_release | grep Bridge_VRAM
# (debe estar vacío)

# Verificar que el dispatcher ya no referencia Bridge_VRAM_PublishMetrics:
nm build/makroncast_pc64_gl_release | grep Bridge_VRAM_PublishMetrics
# (debe estar vacío; la función no existe en absoluto)
```

### 5.4 DC debug (sanity check)

```bash
make debug.gl
```

1. Cargar un mapa (preferiblemente uno pesado como `boss2`).
2. `cl_metrics_mem 4` debe mostrar los gauges `VRAM_*` igual que en PC.
3. El BPP de PC es 4, en DC es 2 — el `VRAM_Used` en DC será ~la mitad que en PC para el mismo mapa. Esto es **esperado** (PVR cuantiza a RGBA4/RGB565).
4. No hay comparación automática contra `R_GetVRAMStats` en este plan (sería trabajo extra de instrumentación que añadir más adelante si se necesita).

## 6. Archivos a tocar

> **Nota:** este plan asume que el Plan 1 ([`PLAN_REFACTOR_METRICS.md`](./PLAN_REFACTOR_METRICS.md)) y Plan 2 ([`PLAN_MEMORY_METRICS.md`](./PLAN_MEMORY_METRICS.md)) ya están aplicados y aprobados. Los cambios listados aquí son **incrementales** sobre ambos.

| Archivo | Cambio | Líneas est. |
|---|---|---|
| `src/backends/video/metrics_vram.h` (nuevo) | API interna (forward-decl `image_t`, sin `Bridge_VRAM_PublishMetrics`) | ~28 |
| `src/backends/video/metrics_vram.c` (nuevo) | Contador + cálculo bytes + cvar init + recompute + reset lightmaps + helper privado `PushAllGauges` (event-driven, sin dispatcher) | ~130 |
| `src/backends/metrics/cvars_stub.c` (Plan 1) | Sin cambios (el weak stub de `Bridge_VRAM_CvarsInit` ya está; se sobreescribe) | 0 |
| `src/backends/metrics/metrics_dispatcher.c` (Plan 1) | **Cleanup retroactivo**: eliminar weak stub declaration de `Bridge_VRAM_PublishMetrics` y su llamada en `Metrics_DispatchAll` (código legacy, no se usa en diseño event-driven) | -3 |
| `src/client/refresh/gl1/gl1_image.c` | 2 hooks (`Account`/`Disaccount`) | +6 |
| `src/client/refresh/gl1/gl1_lightmap.c` | Hook atlas lightmap (con `ResetLightmaps` previo) | +5 |
| `src/client/refresh/r_model.c` | Hook `Recompute` en `RE_EndRegistration` (después de `R_FreeUnusedImages`) | +3 |
| `src/client/cl_metrics.c` | **3 líneas editadas** (rename `PVR_*` → `VRAM_*` en filtro, routing, hint de `SCR_DrawMemOverlay`; ver §4.8) | ±3 |
| `src/client/cl_memory.c` | **No aplica** (eliminado por Plan 2) | 0 |
| `objs_common.mk` | Añadir `metrics_vram.o` a `BRIDGE_METRICS_OBJS_` (opción A) | +1 |

**Total**: ~178 líneas nuevas, ~3 eliminadas (cleanup en `metrics_dispatcher.c`); más 3 ediciones aisladas en `cl_metrics.c`. Cero cambios en `yquake2/`. Cero cambios en `cvars_stub.c` (el weak stub se sobreescribe con la versión fuerte). Un cambio retroactivo en `metrics_dispatcher.c` documentado en commit.

## 7. Riesgos y mitigaciones

| Riesgo | Severidad | Mitigación |
|---|---|---|
| Contador desincronizado (doble free, upload fallido, hook perdido en code path) | Baja | Hook de seguridad `Bridge_VRAM_Recompute()` en `RE_EndRegistration` detecta drift comparando con el walk sobre `r_images[]`. Si hay diferencia, el log `VRAM: recomputing from r_images[]` aparece. El usuario también puede ejecutar `vram_recompute` en consola para forzar la auditoría. Aceptamos drift menor entre eventos; es observabilidad, no límite. |
| BPP asumido difiere del real en DC | Baja | DC usa 2 bpp (lo que el PVR cuantiza); fórmula `Bridge_VRAM_GetBpp` lo respeta. Sin comparación automática contra `R_GetVRAMStats` (queda como trabajo futuro). |
| Scrap doblemente contado | Media | Fórmula usa sub-rectángulo `(sh-sl, th-tl)`, no el atlas completo. Verificado contra `r_shared.h`. |
| Lightmaps crecen sin límite entre cambios de mapa | Media | `Bridge_VRAM_ResetLightmaps()` se invoca antes de `AccountLightmap` en `gl1_lightmap.c` cuando el atlas se recrea. El contador refleja el atlas actual, no N atlas acumulados. |
| Drift entre eventos (sin Recompute) | Baja | Aceptable. El hook en `RE_EndRegistration` lo captura. El usuario puede forzar `vram_recompute` si necesita ground truth inmediato. |
| PushAllGauges llamado muchas veces en un frame (ej. lightmap: ResetLightmaps + AccountLightmap = 2 pushes) | Baja | Cada push son 5 `Metrics_SetGauge` calls; costo despreciable. Si en el futuro se vuelve problemático, se puede introducir un "batch mode" que evita el push y deja que el caller lo haga explícitamente. |
| Warning log aparece múltiples veces cuando se cruza el threshold múltiples veces | Baja (resuelto) | El log es one-shot vía `prev_over`: solo se emite cuando el flag `over` CAMBIA (0→1 o 1→0). N cambios consecutivos en el mismo estado no disparan logs. Sin spam. |
| `prev_over` se desincroniza del estado real tras `vid_restart` | Baja | `vid_restart` no resetea `prev_over`; al primer push post-restart, si el estado es consistente, no se loguea. Si tras restart el estado del contador es igual al `prev_over`, no hay log. Si difiere (drift del prev_over), puede haber un log espurio — aceptable, es solo un mensaje informativo. Si se vuelve molesto, `Bridge_VRAM_Recompute` puede resetear `prev_over` al valor actual. |
| Usuario baja `cl_metrics_vram_budget` a 0 → `ComputePercent` retorna 0 (guard), pero `VRAM_Over` retorna 1 (porque `used > 0` siempre que haya texturas), disparando el warning falsamente | Baja (resuelto) | `PushAllGauges` trata `budget == 0` como "warning deshabilitado": `int over = (budget > 0 && used > budget) ? 1 : 0;`. Si el usuario quiere apagar el warning, pone `cl_metrics_vram_budget 0` y el gauge `VRAM_Over` se queda en 0 sin disparar el log. |
| `metrics_vram.c` no se excluye en release | Baja | Va en `BRIDGE_METRICS_OBJS_` con `ifeq ($(MODE),debug)` (opción A). En release la lista es vacía y el `.o` no se enlaza. Verificable con `nm`. |
| Cleanup retroactivo de `metrics_dispatcher.c` (eliminar weak stub) introduce conflicto con otros planes que asuman el stub presente | Baja | El weak stub no se referencia desde ningún otro lugar del codebase. El cleanup es atómico. Si en el futuro se quiere reintroducir un bridge con dispatcher por frame, se vuelve a añadir. |
| Header `metrics_vram.h` acoplado a `r_shared.h` | Baja (resuelto) | Forward-decl `struct image_s` en el .h, include real solo en el .c. |
| `ssize_t` no portable | Baja (resuelto) | Reemplazado por detección de underflow unsigned: `if (vram_bytes_used > before) vram_bytes_used = 0;` donde `before` se lee antes de la resta. |

## 8. Fuera de alcance

- **Pool `ARB_buffer_storage`** con allocator manual (opción 1 de Gemini). Demasiado invasivo, no es lo que pides.
- **Compresión automática BC1/S3TC** (opción 3 de Gemini). Es trabajo de contenido, no runtime.
- **Forzar framebuffer a 640×480**. La métrica avisa, el render path no se toca.
- **Migrar AICA / KOS / Pool Total a gauges** (también son valores instantáneos). Queda para una iteración futura siguiendo el mismo patrón distributed: `backends/sound/metrics_aica.c`, etc. (Los nombres `cl_metrics_*_budget` ya están reservados para cada uno.)
- **Hook automático para texturas que no se cargan por scrap**. El cálculo ya lo maneja.
- **Persistencia del valor entre `vid_restart`**. El contador se resincroniza naturalmente vía Disaccount/Account cuando se liberan y se vuelven a cargar las texturas en `vid_restart` o cambio de mapa. El hook de `RE_EndRegistration` lo verifica al final de cada registro. No necesita estado persistente explícito.
- **`r_vrambudget_lock` / `r_vrambudget_warn`**. El budget es solo un denominador para `VRAM_Pct` y un threshold para el warning (A+B: gauge `VRAM_Over` + log one-shot), no un límite. El juego nunca colapsa por excederlo. Si en el futuro se quiere añadir política de rechazo (rechazar texturas sobre budget), se introduce un nuevo cvar; por ahora es observabilidad pura.
- **Comparación automática contra `R_GetVRAMStats` en DC**. Útil pero no esencial: el BPP (DC=2, PC=4) es la fuente del delta esperado. Se puede añadir un log temporal durante validación.
- **Dispatcher por frame**. La publicación es event-driven (no per-frame). Si en el futuro se quiere un patrón de "publicar cada N frames" o "throttled", se introduce un wrapper; por ahora la simplicidad gana.
- **Cvars per-bridge (`cl_metrics_vram`)**. Plan 2 reservó el patrón pero este plan no lo introduce. Apagar VRAM se hace con `cl_metrics_mem 0` (afecta todos los gauges) o recompilando sin el `.o`.
- **Migrar `sw_image.c` (software renderer)**. Sus texturas van a RAM, ya se cuentan vía `TAG_TEXTURE` en el bridge RAM. Mezclar dominios (VRAM vs RAM) con semánticas distintas sería confuso.

## 9. Cvars y comandos introducidos

| Cvar / comando | Default | Archivo | Efecto |
|---|---|---|---|
| `cl_metrics_vram_budget` | `8` | `metrics_vram.c` | Denominador para `VRAM_Pct` y threshold para el warning (en MB). **Si se pone `0`, el warning se desactiva** (gauge `VRAM_Over` queda en 0, no se loguea). NO es un límite real. Pattern `cl_metrics_<topic>_budget` extensible a `cl_metrics_ram_budget`, `cl_metrics_sram_budget`, `cl_metrics_managed_budget`, `cl_metrics_hunk_budget` en planes futuros. |
| `vram_recompute` (comando consola) | — | `metrics_vram.c` | Invoca `Bridge_VRAM_Recompute()` manualmente. Recorre `r_images[]` y resincroniza el contador de texturas. NO toca lightmaps. Útil cuando se sospecha drift entre `vid_restart`. |

**Gauge `VRAM_Over`** (publicado por el bridge, no es cvar):
- `0` = bajo budget (o budget=0 = warning deshabilitado).
- `1` = sobre budget.
- Visible en `cl_metrics_mem 4` (overlay `SCR_DrawMemOverlay`, Plan 2).

**Log one-shot** (al cruzar el threshold, en consola):
```
VRAM WARNING: 5.4 MB / 1.0 MB (540%, +4506 KB (+4.4 MB) over)
VRAM OK: 5.4 MB (33%, under budget by 11059 KB (10.8 MB))
```
Aparece **una vez** por cruce, sin spam entre eventos.

## 10. Preguntas abiertas para el usuario

> Todas las decisiones de diseño están cerradas. Esta sección queda como **histórico** de las preguntas que motivaron las elecciones del plan. Si reaparecen en una revisión, referirse aquí.

1. **`r_vrambudget_lock=1` (rechazo de texturas) — ¿este plan o v2?**
   - **Cerrada**: v2. El budget es solo denominador para `VRAM_Pct`, no límite. El juego nunca colapsa. Cvar no se registra.

2. **Sección "PVR VRAM" duplicada de `cl_memory.c` — ¿se elimina?**
   - **Cerrada**: ya eliminada por Plan 2 (`cl_memory.c` borrado en su totalidad, no queda nada que limpiar aquí).

3. **Lightmaps: ¿en `VRAM_Used` o en gauge aparte (`VRAM_Lightmaps`)?**
   - **Cerrada**: en el mismo `VRAM_Used` (sumados vía `lightmap_vram_bytes`). Coincide con la realidad del PVR (no distingue lightmaps de texturas). Si en el futuro se quiere diagnóstico separado, exponer `Bridge_VRAM_GetLightmapBytes()`.

4. **`Bridge_VRAM_Recompute` — ¿auto en `RE_EndRegistration` o manual?**
   - **Cerrada**: **ambos**. Auto-hook en `RE_EndRegistration` (después de `R_FreeUnusedImages`) para detectar drift; comando consola `vram_recompute` para diagnóstico manual. Mismo código, dos puntos de invocación. La razón del hook: `RE_EndRegistration` es el punto donde el flujo de "libera viejas, carga nuevas" necesariamente pasa, así que ahí es donde Recompute tiene valor real.

5. **Comando consola `vram_recompute` — ¿se añade?**
   - **Cerrada**: sí. `Cmd_AddCommand("vram_recompute", Bridge_VRAM_Recompute)` en `Bridge_VRAM_CvarsInit`, dentro del `#ifdef ENABLE_METRICS`. Útil para diagnosticar drift manualmente.

6. **Build system — `BRIDGE_METRICS_OBJS_` vs `CLIENT_PLATFORM_OBJS_`?**
   - **Cerrada**: opción A (`BRIDGE_METRICS_OBJS_` condicional en `objs_common.mk`). El `.o` solo se enlaza en debug. Consistencia con Plan 1 y Plan 2 (`metrics.o`, `metrics_dispatcher.o`, `cvars_stub.o`, `metrics_ram.o` ya están en esa lista).

7. **Publicación del gauge — ¿per-frame vía dispatcher, o event-driven?**
   - **Cerrada**: **event-driven**. Un gauge no es un timer; re-publicar el mismo valor cada frame es trabajo desperdiciado. La publicación ocurre cuando el dato cambia (Account/Disaccount/etc.), vía helper privado `PushAllGauges()`. Sin `Bridge_VRAM_PublishMetrics` ni llamada en el dispatcher — el contador mismo es la fuente de verdad y empuja el gauge solo cuando se modifica.

8. **¿`Bridge_VRAM_PublishMetrics` se elimina o se queda como alias?**
   - **Cerrada**: **eliminado**. Sin legacy code. El cleanup retroactivo en `metrics_dispatcher.c` (eliminar el weak stub de Plan 1) es la primera intervención sobre código de un plan anterior aprobada por este plan.

9. **Warning mechanism — ¿cuál usar?**
   - **Cerrada**: **A+B**. (A) Gauge `VRAM_Over` binario (0/1) para visibilidad en el overlay. (B) Log one-shot en consola al cruzar el threshold, con overage explícito en KB y MB entre paréntesis. Sin spam entre eventos (estado `prev_over` para detectar cambios). `cl_metrics_vram_budget 0` desactiva el warning. El juego nunca colapsa — es observabilidad pura, no enforcement.

## 11. Troubleshooting FAQ

Si encuentras un error durante la implementación, busca aquí primero.

### El overlay `cl_metrics_mem 4` no muestra `VRAM_*` en debug

**Causa:** los hooks no se llaman (texturas no se cargan), o `Metrics_SetGauge` no se invoca, o el modo 4 de `cl_metrics_mem` no está filtrando bien (ya implementado por Plan 2, con rename a `VRAM_*` hecho por este plan).

**Debug paso a paso:**
1. **¿El cvar `cl_metrics_mem` está en el valor correcto?** `cl_metrics_mem 4` en consola. El modo 4 ya filtra `VRAM_*` por `strncmp(name, "VRAM_", 5) == 0` en `SCR_DrawMemOverlay::ShouldDisplayMemGauge` (Plan 2 + rename en §4.8).
2. **¿`Bridge_VRAM_Account` se está llamando?** Poner un breakpoint al final de la función. Si no entra, el hook en `R_LoadPic` no se ejecuta. Recordar: la publicación es **event-driven**, así que solo se empujan los gauges cuando algo Account/Discount/etc. Si el mapa no carga texturas, no hay pushes.
3. **¿`Metrics_SetGauge` recibe los valores?** Poner un breakpoint en `Metrics_SetGauge` y verificar que llega con `"VRAM_Used"`, `"VRAM_Budget"`, etc. (lo hace `PushAllGauges` al final de cada Account/Disaccount/etc).
4. **¿Tienes un mapa cargado?** Sin texturas, `VRAM_Used = 0` y el gauge existe pero muestra 0. Carga `base1` o `boss2` para ver valores reales.
5. **¿El hint `(VRAM bridge not loaded)` aparece en el overlay?** Si sí, ningún gauge `VRAM_*` se está publicando — volver al paso 2.
6. **¿Aparece el hint `(KOS gauges are DC-only)` en su lugar?** Modo equivocado: pusiste `cl_metrics_mem 3` en vez de `4`.
7. **¿`Bridge_VRAM_Recompute` se ejecuta al cambiar mapa?** Si el log `VRAM: recomputing from r_images[]` no aparece al cambiar de mapa, el hook en `RE_EndRegistration` no está bien colocado (debe ser **después** de `R_FreeUnusedImages`).

**Nota**: a diferencia de los gauges de timer (que se publican cada frame por el dispatcher), los gauges `VRAM_*` solo se actualizan cuando hay cambios reales. Si no estás en `cl_metrics_mem 4` mientras cargas texturas, no verás pushes — eso es por diseño.

### El log `VRAM WARNING` no aparece cuando excedo el budget

**Causa:** el flag `prev_over` ya estaba en 1 desde un estado anterior, o `cl_metrics_vram_budget 0` desactivó el warning, o el cambio de budget no fue lo suficientemente grande para cruzar el threshold.

**Debug:**
1. Verificar el valor actual: `cvarlist | grep cl_metrics_vram_budget`. Si es `0`, el warning está desactivado — poner un valor positivo.
2. Verificar el estado del contador: `cl_metrics_mem 4` → `VRAM_Used` debe ser mayor que `VRAM_Budget` para que el warning dispare.
3. Si acabas de cambiar `cl_metrics_vram_budget` y `VRAM_Used` ya estaba sobre el nuevo budget **desde antes**, no hay log (porque `prev_over` ya estaba en 1). Solución: cambiar el budget a un valor MUY alto (ej. `100`) para forzar `prev_over=0`, luego volver a uno bajo.
4. Si persiste, poner un breakpoint en `PushAllGauges` (al lado del `if (over != prev_over)`) y verificar que el cambio se detecta.

### El log `VRAM WARNING` aparece muchas veces (spam)

**Causa:** el código NO está respetando el one-shot (probablemente falta `prev_over` o el chequeo `if (over != prev_over)`).

**Fix:** verificar que `PushAllGauges` tiene:
```c
static int prev_over = 0;  /* estado anterior del warning (one-shot) */
// ...
if (over != prev_over) {
    if (over) { ... Com_Printf(...); }
    else      { ... Com_Printf(...); }
    prev_over = over;
}
```

`prev_over` debe ser `static` (fuera de la función) para mantener el estado entre llamadas.

### `VRAM_Over` siempre 0 aunque `VRAM_Used > VRAM_Budget`

**Causa:** el chequeo `budget > 0 && used > budget` está cortocircuitando porque `budget == 0`, o el gauge no se está publicando.

**Debug:**
1. Verificar `cl_metrics_vram_budget` no es `0` (si es 0, el warning está desactivado por diseño).
2. Verificar que `VRAM_Used > VRAM_Budget` (visible en el overlay): si son iguales, no hay overage.
3. Si todo lo anterior está OK pero `VRAM_Over` sigue en 0, poner un breakpoint en `PushAllGauges` y verificar el cálculo de `over`.

### `VRAM_Used` siempre 0 en debug

**Causa:** los hooks de `gl1_image.c` no se llaman (las texturas no se suben, o el hook está mal ubicado), o `Bridge_VRAM_Account` tiene un guard que retorna temprano.

**Debug:**
1. Cargar un mapa (`map base1` en consola).
2. Verificar que `R_LoadPic` se está llamando — poner un breakpoint ahí.
3. Verificar que la línea `Bridge_VRAM_Account(image);` está dentro del `#ifdef ENABLE_METRICS` que está activo.
4. Verificar que `image->upload_width` y `image->upload_height` no son 0 (en cuyo caso `ComputeImageBytes` retorna 0).
5. Llamar `vram_recompute` en consola para forzar el walk sobre `r_images[]` y ver el ground truth.

### `VRAM_Used` es muy grande o negativo

**Causa:** contador desincronizado. Algún hook se ejecutó más veces de la cuenta, o no se llamó el Disaccount correspondiente.

**Debug:**
1. **Esperar al próximo cambio de mapa** — el hook `Bridge_VRAM_Recompute` en `RE_EndRegistration` resincronizará el contador. Si el log `VRAM: recomputing from r_images[]` no aparece, el hook no está bien colocado.
2. **Forzar manualmente**: `vram_recompute` en consola. El log confirma que se ejecutó. Comparar el valor con el actual.
3. Si el recompute da un valor mucho menor, hay Account/Disaccount perdido. Verificar que cada `Bridge_VRAM_Account` en `R_LoadPic` tiene su contraparte `Bridge_VRAM_Disaccount` en `R_FreeUnusedImages`.
4. Si el recompute da el mismo valor (también enorme), el problema está en `Bridge_VRAM_ComputeImageBytes` (quizás un campo de `image_t` mal leído).
5. Si persiste, añadir `Com_DPrintf` en `Bridge_VRAM_Account` y `Bridge_VRAM_Disaccount` para loguear las texturas que se suman/restan.

### Lightmaps crecen sin límite entre cambios de mapa

**Causa:** el hook de `gl1_lightmap.c` no llama `Bridge_VRAM_ResetLightmaps()` antes de `AccountLightmap`. El contador acumula el atlas nuevo encima del anterior.

**Fix:** verificar que el bloque en `gl1_lightmap.c` (después de `glTexImage2D`) tiene ambas llamadas:

```c
#ifdef ENABLE_METRICS
    Bridge_VRAM_ResetLightmaps();
    Bridge_VRAM_AccountLightmap(BLOCK_WIDTH * BLOCK_HEIGHT * LIGHTMAP_BYTES);
#endif
```

Si solo tiene `AccountLightmap` (sin `ResetLightmaps` previo), añadir la línea del reset.

### `VRAM_Pct` siempre 0 aunque `VRAM_Used` > 0

**Causa:** `cl_metrics_vram_budget` no se inicializó (cvar NULL) → fallback a `MEM_MB(8) = 8388608` (debería funcionar). Si retorna 0, hay otro problema.

**Fix:**
1. Verificar que `Bridge_VRAM_CvarsInit` se llama desde `Metrics_CvarsInit`. Plan 1 ya tiene el weak stub; este plan lo sobreescribe con la versión fuerte.
2. `cvarlist | grep cl_metrics_vram_budget` debe listar el cvar con valor `"8"`.
3. Si el cvar aparece con valor 0, fue modificado por el usuario: `cl_metrics_vram_budget 8`.
4. Si todo lo anterior está bien pero `VRAM_Pct` sigue en 0, el problema está en `PushAllGauges` (computa `VRAM_Pct` con `used * 100 / budget`). Verificar que `Metrics_SetGauge("VRAM_Pct", ...)` se llama con el valor correcto.

### El binario release no es más pequeño que el debug

**Causa:** `metrics_vram.o` se enlaza siempre, no solo en debug.

**Fix:** verificar que `metrics_vram.o` está en `BRIDGE_METRICS_OBJS_` con `ifeq ($(MODE),debug) ... endif` (opción A de §4.10.3), no en una lista always-linked. Confirmar con:

```bash
nm build/makroncast_pc64_gl_release | grep Bridge_VRAM
# (debe estar vacío)
```

### DC y PC muestran valores muy diferentes de `VRAM_Used`

**Causa esperada:** el cálculo de BPP es diferente:
- DC: 2 bpp (PVR cuantiza)
- PC: 4 bpp (RGBA8888)

Si PC muestra ~2× más que DC para el mismo mapa, es **correcto** y coincide con la realidad del hardware. **No** se hace comparación automática contra `R_GetVRAMStats` en este plan (queda como trabajo futuro si se quiere validar formalmente el delta).

### Error: `cannot find header file 'metrics_common.h'` (al compilar `metrics_vram.c`)

**Causa:** falta `-I$(MAKRONCAST_SRC)/backends/metrics` en `WRAP_INC`, o el include path es incorrecto.

**Fix:** verificar `objs_common.mk:9-29` que incluye:
```makefile
WRAP_INC := -I$(MAKRONCAST_SRC)/common/header \
    ...
    -I$(MAKRONCAST_SRC)/backends/metrics \   # ← debe estar (añadido en Plan 1)
    ...
```
Y que `metrics_vram.c` incluye:
```c
#include "../metrics/metrics_common.h"   // path relativo desde backends/video/
```
Si el path es relativo y `metrics_common.h` no se encuentra, verificar que el archivo está en `src/backends/metrics/metrics_common.h` (no en otro subdirectorio).

### Error: `image_t undeclared` (al compilar `metrics_vram.c`)

**Causa:** el forward-decl en `metrics_vram.h` (`struct image_s;`) colisiona con la declaración real de `image_t` en `r_shared.h`.

**Fix:** verificar que `metrics_vram.c` incluye `#include "../../client/refresh/r_shared.h"` y que la declaración en el .h es exactamente:

```c
struct image_s;
typedef struct image_s image_t;
```

(El struct en `r_shared.h` debe llamarse `image_s` o `image_t` con la convención del codebase; ajustar si la convención es otra.)

### Warning: `'ssize_t' undeclared` (en release o compilación cruzada)

**Causa:** el código usaba `(ssize_t)vram_bytes_used < 0` para detectar underflow. `ssize_t` es POSIX, no siempre disponible.

**Fix:** este plan **ya no usa `ssize_t`**. La detección de underflow es portable: `if (vram_bytes_used > before) vram_bytes_used = 0;` donde `before` se lee antes de la resta. Verificar que se aplicó este cambio y no quedó código viejo.

---

*Plan listo para revisión del usuario antes de implementar.*
