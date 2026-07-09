# Plan 2: Memory metrics via distributed bridge (`Bridge_RAM_PublishMetrics`)

## 0. TL;DR

Add a new `Bridge_RAM_PublishMetrics` that emits RAM-related gauges (`RAM_Pool_Total`, `RAM_Managed_Used`, `RAM_TAG_*`, `RAM_KOS_*`) through the metrics subsystem. Rename `cl_stats_metrics` → `cl_metrics_profiling` and `cl_stats_mem` → `cl_metrics_mem` to unify the namespace. Merge `cl_memory.c` into `cl_metrics.c` so all metric-related overlays live in one file. The two overlays (`SCR_DrawProfilingOverlay` for timers, `SCR_DrawMemOverlay` for gauges) iterate the same `metric_display_t[]` storage and filter by the `is_gauge` flag added in Plan 1. Add a new per-bridge enable cvar `cl_metrics_ram` (0/1) following the same pattern `cl_metrics_vram` (next step) and `cl_metrics_sram` (future) will use.

## 0.1 Files to read first

Before starting, read these files in this order:

1. `PLAN_REFACTOR_METRICS.md` — the previous plan that set up the infrastructure this plan builds on.
2. `src/backends/metrics/metrics.c` — especially `Metrics_SetGauge` (line 159) and the `is_gauge` handling in `Metrics_EndFrame` (line 137).
3. `src/backends/metrics/metrics_common.h` — the runtime API for bridges.
4. `src/backends/metrics/cvars_stub.c` — the weak stubs for VRAM (will mirror for RAM via the dispatcher).
5. `src/backends/metrics/metrics_dispatcher.c` — the hardcoded list of publishers to extend.
6. `src/client/cl_metrics.c` — the profiling overlay that will absorb the memory overlay.
7. `src/client/cl_memory.c` — the file to delete after merge.
8. `src/backends/ram/ram_main.c` — to confirm the `Mem_*` API surface available for gauges.
9. `src/common/header/memory.h` — the `Mem_GetTotalUsed`, `Mem_GetIslandUsed`, `Mem_GetUsedByTag` declarations and tag enum.
10. `objs_common.mk:250-275` — to understand `BRIDGE_METRICS_OBJS_` (debug-only).
11. `Makefile:37,268` — the forced-include mechanism and the `backends/ram/` override.

## 0.2 Definition of Done (DoD)

- [ ] `cl_stats_metrics` and `cl_stats_mem` no longer exist in the codebase (renamed everywhere).
- [ ] `cl_metrics_profiling`, `cl_metrics_mem`, `cl_metrics_ram`, `cl_metrics_threshold` are registered in `cvars_stub.c::Metrics_CvarsInit`.
- [ ] `src/backends/ram/metrics_ram.c` exists and contains `Bridge_RAM_PublishMetrics` (publishes gauges). No `Bridge_RAM_CvarsInit` (deferred until RAM needs an extra cvar).
- [ ] `src/client/cl_memory.c` is deleted; its content is absorbed into `src/client/cl_metrics.c`.
- [ ] `cl_metrics.c` contains `SCR_DrawProfilingOverlay` (timers) and `SCR_DrawMemOverlay` (gauges with 2-column routing for `AICA_*`/`PVR_*`).
- [ ] `metrics_dispatcher.c` lists `Bridge_RAM_PublishMetrics` with `__attribute__((weak))` and calls it in `Metrics_DispatchAll`.
- [ ] `make pc.debug.gl` compiles without warnings and runs.
- [ ] `make pc` (release) compiles without warnings and runs.
- [ ] `make debug.gl` (DC debug) compiles and runs.
- [ ] `make gl` (DC release) compiles and runs.
- [ ] In debug, `cl_metrics_profiling 5` shows timer metrics (same content as before).
- [ ] In debug, `cl_metrics_mem 1` shows pool + island gauges.
- [ ] In debug, `cl_metrics_mem 2` shows per-tag breakdown gauges.
- [ ] In debug, `cl_metrics_mem 3` shows KOS + ELF gauges on DC; shows nothing on PC.
- [ ] In debug, `cl_metrics_mem 4` shows the hint `(PVR bridge not loaded)` since VRAM bridge does not exist yet.
- [ ] In debug, `cl_metrics_mem 6` shows all gauges.
- [ ] In debug, `cl_metrics_profiling 6` behaves the same as `5` (alias).
- [ ] In release, `cl_metrics_mem 1` and `cl_metrics_profiling 5` show nothing (gauges/timers not published).
- [ ] `nm` or `objdump` confirms `Bridge_RAM_PublishMetrics` does NOT appear in the release binary.
- [ ] `cl_metrics_ram 0` disables the RAM publisher (gauges disappear from the memory overlay); `cl_metrics_ram 1` re-enables.
- [ ] `grep -rn "cl_stats_metrics" src/` returns empty.
- [ ] `grep -rn "cl_stats_mem" src/` returns empty.
- [ ] `grep -rn "cl_memory" src/` returns empty.
- [ ] `grep -n "Metrics_EndFrame" src/common/header/metrics.h` shows `#define Metrics_EndFrame() ((void)0)` (release no-op).
- [ ] DC runtime check: load a level, `cl_metrics_mem 3`, confirm `RAM_KOS_Used` and `RAM_ELF_Overhead` show non-zero values.

## 1. Context

Plan 1 (`PLAN_REFACTOR_METRICS.md`) refactored the metrics subsystem to support a distributed bridge pattern. Each bridge (`Bridge_VRAM_PublishMetrics`, etc.) gets called once per frame via `Metrics_DispatchAll`, and the `metric_display_t` struct gained an `is_gauge` flag to distinguish timers/counters (transient, per-frame) from gauges (instantaneous, persistent). The infrastructure is in place: weak stubs in `cvars_stub.c` and `metrics_dispatcher.c`, dispatcher iteration, `Metrics_SetGauge` API, `is_gauge` filtering in `Metrics_EndFrame`.

**Current problem:**

- The memory overlay (`SCR_DrawMemoryOverlay` in `src/client/cl_memory.c`) reads memory data **directly** from the backends (`Mem_GetTotalUsed`, `S_GetSoundRamStats`, `R_GetVRAMStats`) and draws with hardcoded `DrawStringScaled` calls. It does not flow through the metrics subsystem.
- The cvar names are inconsistent: `cl_stats_metrics` (overlay) vs `cl_metrics_threshold` (per-feature) vs `cl_stats_mem` (overlay). The `cl_stats_*` prefix conflates "toggle a UI overlay" with "stats about X" (the cvar is named for the *thing it shows*, not the *UI feature*).
- Two separate files (`cl_memory.c` and `cl_metrics.c`) both implement the same kind of overlay with two different conventions.

**Objective:**

1. Add a `Bridge_RAM_PublishMetrics` that publishes RAM-related gauges through the metrics subsystem.
2. Rename `cl_stats_metrics` → `cl_metrics_profiling` and `cl_stats_mem` → `cl_metrics_mem` to unify the cvar namespace.
3. Add a per-bridge enable cvar `cl_metrics_ram` (0/1) following the pattern that `cl_metrics_vram` (next step) and `cl_metrics_sram` (future) will use.
4. Merge `cl_memory.c` into `cl_metrics.c`. Both overlays live in the same file, iterate the same `metric_display_t[]` storage, and filter by `is_gauge`.
5. The profiling overlay shows **only** timers/counters (mode 1-5, with 6 as alias of 5). The memory overlay shows **only** gauges (mode 1=Pool+islands, 2=Tags, 3=KOS+ELF, 4=VRAM, 5=AICA, 6=All) with 2-column routing preserved from `cl_memory.c`.

## 2. Decisions (closed)

| Topic | Decision |
|---|---|
| Cvar timer overlay | `cl_stats_metrics` → **`cl_metrics_profiling`** (mode 0=off, 1=Game, 2=Render, 3=UI, 4=Sound, 5=All, 6=alias of 5) |
| Cvar memory overlay | `cl_stats_mem` → **`cl_metrics_mem`** (mode 0=off, 1=Pool+islands, 2=Tags, 3=KOS+ELF, 4=VRAM, 5=AICA, 6=All) |
| Per-bridge enable cvar | `cl_metrics_ram` (NEW, 0/1) controls whether `Bridge_RAM_PublishMetrics` is invoked. Pattern reused by `cl_metrics_vram` (next PR) and `cl_metrics_sram` (future). |
| Memory overlay file | `src/client/cl_memory.c` **deleted**; content absorbed into `src/client/cl_metrics.c`. |
| Memory bridge file | `src/backends/ram/metrics_ram.c` (NEW) — defines only `Bridge_RAM_PublishMetrics`. **No `Bridge_RAM_CvarsInit`** (no extra per-bridge cvar yet; will be added when RAM needs one, mirroring the VRAM pattern). |
| `cl_metrics_profiling 6` | Alias of 5: a single `if (mode == 6) mode = 5;` in `ShouldDisplayTimer`. **Motivation**: numerical symmetry with `cl_metrics_mem` which has modes 1-6, and to leave room for a future "min/max only" mode without renumbering. |
| Layout | **2 columns preserved from `cl_memory.c`**: `RAM_*` gauges go to the left column, `AICA_*`/`PVR_*` gauges go to the right column. Routing by name prefix. |
| Missing bridges | If a mode references a bridge that does not exist (e.g. `cl_metrics_mem 4` before Plan 2 cont. lands), no gauges appear for that category. `SCR_DrawMemOverlay` shows a single hint line `(PVR bridge not loaded)` so the user knows the cvar is valid but the publisher is missing. |
| Render function names | `SCR_DrawMetricsOverlay` → `SCR_DrawProfilingOverlay`; `SCR_DrawMemoryOverlay` → `SCR_DrawMemOverlay`. |

## 3. State of the art (current files affected)

| Piece | Location | Notes |
|---|---|---|
| Metrics storage + dispatcher | `src/backends/metrics/` (4 files from Plan 1) | `Metrics_SetGauge`, `is_gauge`, weak stubs all in place |
| Memory overlay (direct) | `src/client/cl_memory.c` (114 lines) | Reads `Mem_*` and `S_GetSoundRamStats`/`R_GetVRAMStats` directly; 2-column layout |
| Profiling overlay | `src/client/cl_metrics.c` (90 lines) | Already iterates `metric_display_t`; filters by mode |
| Memory API | `src/common/header/memory.h` | `Mem_GetTotalUsed`, `Mem_GetIslandUsed`, `Mem_GetIslandCapacity`, `Mem_GetUsedByTag` |
| KOS RAM API | `src/backends/ram/ram_dc.c` | `KOS_GetSystemUsedRam` (DC only) |
| AICA / VRAM APIs | `src/backends/sound/`, `src/backends/video/` | Not touched by this plan; future bridges consume them |
| Callsite in `cl_screen.c` | `src/client/cl_screen.c:438-447` | Renders both overlays in sequence; updated here |
| Forced-include exception | `Makefile:268` | `backends/ram/*.o` skips the `-include common.h` rule → `metrics_ram.c` must `#include "header/common.h"` explicitly |

## 4. Design

### 4.1 Cvars (renames + new)

**`src/common/header/metrics.h`** (replace the cvar extern block):
```c
extern cvar_t *cl_metrics_profiling;   /* 0=off, 1..6 mode for timer overlay */
extern cvar_t *cl_metrics_mem;         /* 0=off, 1..6 mode for memory/gauge overlay */
extern cvar_t *cl_metrics_threshold;   /* filter: hide timers with total < value (us) */
extern cvar_t *cl_metrics_ram;         /* 0/1 per-bridge enable for RAM gauges */
```

Update `Metrics_Enabled()` to use `cl_metrics_profiling`:
```c
#define Metrics_Enabled() (cl_metrics_profiling && cl_metrics_profiling->value != 0)
```

Add a parallel macro for memory:
```c
#define Mem_Enabled() (cl_metrics_mem && cl_metrics_mem->value != 0)
```

**`src/backends/metrics/cvars_stub.c`** (replace the `Metrics_CvarsInit` body):
```c
cl_metrics_profiling = Cvar_Get("cl_metrics_profiling", "0", 0);
cl_metrics_mem       = Cvar_Get("cl_metrics_mem",       "0", 0);
cl_metrics_threshold = Cvar_Get("cl_metrics_threshold", "0", 0);
cl_metrics_ram       = Cvar_Get("cl_metrics_ram",       "0", 0);
Cmd_AddCommand("metrics_reset", Metrics_Reset_f);
```

The `extern` declarations are also updated in `src/client/header/client.h:333-334` and `src/client/cl_screen.c:67-68`.

**`src/client/cl_main.c:82-83`** (update comment to match new names).

### 4.2 `src/backends/ram/metrics_ram.c` (NEW)

**Path note**: this file lives under `backends/ram/`, which is exempted from the `-include common.h` forced include (Makefile:268). The new file must `#include "header/common.h"` explicitly so `cvar_t`, `cvar_t *cl_metrics_ram`, etc. are visible.

```c
/*
 * Makroncast - metrics_ram.c
 *
 * [Native Makroncast Module]
 *
 * RAM bridge: publishes memory gauges through the metrics subsystem.
 * Invoked once per frame from Metrics_DispatchAll (metrics_dispatcher.c).
 *
 * Gauge naming convention: <TOPIC>_<Sub>_<Detail>
 *   RAM_Pool_Total       total bytes used across all islands + managed heap
 *   RAM_Managed_Used     bytes used by the first-fit managed heap
 *   RAM_Managed_Cap      capacity of the managed heap
 *   RAM_TAG_<Tag>        bytes used by a specific allocation tag
 *   RAM_KOS_Used         (DC only) KOS-reported system RAM used
 *   RAM_ELF_Overhead     (DC only) KOS RAM minus managed capacity
 *
 * Per-bridge enable: cl_metrics_ram (0/1). When 0, no gauges are published
 * and the memory overlay shows nothing for the RAM category.
 *
 * NOTE: this file is debug-only (linked via BRIDGE_METRICS_OBJS_ when
 * MODE=debug). The cl_metrics_ram cvar pointer lives in cvars_stub.c and
 * is always linked, so the early-return is safe in release too.
 *
 * NOTE on includes: the forced-include rule in Makefile:37 is overridden
 * for backends/ram/ (Makefile:268), so we include common.h explicitly here.
 * No need to include bridge_ram.h: header/memory.h already includes it
 * transitively.
 *
 * NOTE: RAM_TAG_Cv-Cmd preserves the behaviour of the original
 * cl_memory.c:75 (sum of TAG_CVAR + TAG_CMD into a single gauge). The
 * wart is pre-existing; this plan does not introduce it. Splitting into
 * two separate gauges (RAM_TAG_Cv + RAM_TAG_Cmd) is left for follow-up.
 */

#include "header/common.h"
#include "../backends/metrics/metrics_common.h"
#include "header/memory.h"   /* Mem_*, TAG_* */

#ifdef PLATFORM_DC
#include <kos.h>
extern size_t KOS_GetSystemUsedRam(void);
#endif

void Bridge_RAM_PublishMetrics(void) {
    if (!cl_metrics_ram || !cl_metrics_ram->value) return;

    Metrics_SetGauge("RAM_Pool_Total",     (double)Mem_GetTotalUsed());
    Metrics_SetGauge("RAM_Managed_Used",   (double)Mem_GetIslandUsed(RAM_TAG_NONE));
    Metrics_SetGauge("RAM_Managed_Cap",    (double)Mem_GetIslandCapacity(RAM_TAG_NONE));

    Metrics_SetGauge("RAM_TAG_R-Static",   (double)Mem_GetUsedByTag(TAG_RENDER_STATIC));
    Metrics_SetGauge("RAM_TAG_R-Vid-FB",   (double)Mem_GetUsedByTag(TAG_FRAMEBUFFER));
    Metrics_SetGauge("RAM_TAG_Tex",        (double)Mem_GetUsedByTag(TAG_TEXTURE));
    Metrics_SetGauge("RAM_TAG_Mdl",        (double)Mem_GetUsedByTag(TAG_MODEL));
    Metrics_SetGauge("RAM_TAG_Maps",       (double)Mem_GetUsedByTag(TAG_MAP));
    Metrics_SetGauge("RAM_TAG_Snd-Cache",  (double)Mem_GetUsedByTag(TAG_SOUND));
    Metrics_SetGauge("RAM_TAG_UI",         (double)Mem_GetUsedByTag(TAG_UI));
    Metrics_SetGauge("RAM_TAG_FS",         (double)Mem_GetUsedByTag(TAG_FILESYSTEM));
    Metrics_SetGauge("RAM_TAG_Client",     (double)Mem_GetUsedByTag(TAG_CLIENT));
    Metrics_SetGauge("RAM_TAG_Cin",        (double)Mem_GetUsedByTag(TAG_CINEMATIC));
    Metrics_SetGauge("RAM_TAG_Libs",       (double)Mem_GetUsedByTag(TAG_LIBS));
    Metrics_SetGauge("RAM_TAG_Cv-Cmd",     (double)(Mem_GetUsedByTag(TAG_CVAR) + Mem_GetUsedByTag(TAG_CMD)));

#ifdef PLATFORM_DC
    {
        size_t kos = KOS_GetSystemUsedRam();
        size_t managed_cap = Mem_GetIslandCapacity(RAM_TAG_NONE);
        Metrics_SetGauge("RAM_KOS_Used",     (double)kos);
        Metrics_SetGauge("RAM_ELF_Overhead", (double)(kos > managed_cap ? kos - managed_cap : 0));
    }
#endif
}
```

**Note on per-island gauges**: the current `cl_memory.c` does not show per-island (sys/hunk/globals) usage; it shows only `Mem_GetTotalUsed` and the managed heap stats. If the API exposes per-island getters (`Mem_GetIslandUsed` with specific tags), we could add `RAM_Sys_Used`, `RAM_Hunk_Used`, `RAM_Globals_Used`. This plan keeps the gauge set minimal and aligned with the current overlay; islands can be added later if the API allows.

### 4.3 `src/backends/metrics/metrics_dispatcher.c` (extend)

Add `Bridge_RAM_PublishMetrics` to the hardcoded list:

```c
__attribute__((weak)) void Bridge_RAM_PublishMetrics(void);   /* metrics_ram.c */
__attribute__((weak)) void Bridge_VRAM_PublishMetrics(void);  /* Plan 2 cont. */
/* __attribute__((weak)) void Bridge_Sound_PublishMetrics(void); */  /* future */

void Metrics_DispatchAll(void) {
    if (Bridge_RAM_PublishMetrics)  Bridge_RAM_PublishMetrics();
    if (Bridge_VRAM_PublishMetrics) Bridge_VRAM_PublishMetrics();
    /* if (Bridge_Sound_PublishMetrics) Bridge_Sound_PublishMetrics(); */
}
```

Update the KEEP IN SYNC comment to include `metrics_ram.c`.

### 4.4 `src/client/cl_metrics.c` (absorb memory overlay)

The file is reorganized into two clearly labeled sections. `cl_memory.c` is deleted. The 2-column layout is preserved: `RAM_*` gauges left column, `AICA_*`/`PVR_*` gauges right column.

```c
/*
 * Makroncast - cl_metrics.c
 *
 * [Native Makroncast Module]
 *
 * Client-side metric overlays for real-time profiling.
 *
 * Two overlays share this file:
 *   1. SCR_DrawProfilingOverlay  -- timers/counters (cl_metrics_profiling 1..5; 6 alias of 5)
 *   2. SCR_DrawMemOverlay        -- gauges (cl_metrics_mem 1..6)
 *
 * Both iterate the same metric_display_t[] storage and filter by is_gauge:
 *   - Profiling: skips gauges.
 *   - Memory:    skips timers/counters.
 *
 * Distributed bridges (backends/<bridge>/metrics_*.c) populate the storage
 * via Metrics_SetGauge. Each bridge is enabled by its cl_metrics_<topic> cvar.
 *
 * Memory overlay layout: 2 columns. Left = RAM_* gauges; right = AICA_*/PVR_*
 * gauges. This preserves the visual layout of the original cl_memory.c.
 */

#include "header/client.h"
#include "../common/header/metrics.h"

void DrawStringScaled(int x, int y, const char *s, float factor);
float SCR_GetConsoleScale(void);

/* ========================================================================
 * PROFILING OVERLAY (timers + counters)
 * ======================================================================== */

static qboolean ShouldDisplayTimer(const char *name, int mode)
{
    if (mode == 6) mode = 5;  /* alias: 6 = All */

    /* Mode 1: Game Loop & System (High Level) */
    if (mode == 1) {
        return (strncmp(name, "SV_", 3) == 0 ||
                strncmp(name, "CL_", 3) == 0 ||
                strncmp(name, "FS_", 3) == 0 ||
                strncmp(name, "G_", 2) == 0 ||
                strncmp(name, "Sys_", 4) == 0);
    }

    /* Mode 2: World Rendering */
    if (mode == 2) {
        return (strncmp(name, "R_", 2) == 0 ||
                strncmp(name, "RE_", 3) == 0 ||
                strncmp(name, "D_", 2) == 0);
    }

    /* Mode 3: UI & 2D */
    if (mode == 3) {
        return (strncmp(name, "SCR_", 4) == 0 ||
                strncmp(name, "M_", 2) == 0 ||
                strncmp(name, "CON_", 4) == 0 ||
                strcmp(name, "HUD") == 0 ||
                strcmp(name, "Menu") == 0);
    }

    /* Mode 4: Sound System */
    if (mode == 4) {
        return (strncmp(name, "S_", 2) == 0);
    }

    /* Mode 5 (and 6 alias): All */
    return true;
}

void SCR_DrawProfilingOverlay(void)
{
    if (!cl_metrics_profiling || cl_metrics_profiling->value <= 0) return;
    int mode = (int)cl_metrics_profiling->value;
    int count = Metrics_GetCount();
    if (count == 0) return;

    float scale = SCR_GetConsoleScale();
    int x = 8, y = 8;

    for (int i = 0; i < count; i++) {
        const metric_display_t *m = Metrics_GetDisplay(i);
        if (!m || m->is_gauge) continue;        /* profiling shows non-gauges only */
        if (!ShouldDisplayTimer(m->name, mode)) continue;

        char buf[128];
        snprintf(buf, sizeof(buf), "%-16s: %7.4f (%u)",
                 m->name, m->total_time_ms, (unsigned)m->count);
        DrawStringScaled(x, y, buf, scale);
        y += 10;
    }
}

/* ========================================================================
 * MEMORY OVERLAY (gauges)
 * ======================================================================== */

/* Routing: which column a gauge name belongs to. The original cl_memory.c
 * used 2 columns (left = RAM/KOS/ELF, right = AICA/VRAM) and we preserve it
 * by sniffing the name prefix. Unknown prefixes go to the left column. */
typedef enum {
    MEM_COL_LEFT  = 0,  /* RAM_*, KOS_*, ELF_* */
    MEM_COL_RIGHT = 1   /* AICA_*, PVR_* */
} mem_column_t;

static mem_column_t MemColumnFor(const char *name)
{
    if (strncmp(name, "AICA_", 5) == 0) return MEM_COL_RIGHT;
    if (strncmp(name, "PVR_", 4) == 0)  return MEM_COL_RIGHT;
    return MEM_COL_LEFT;
}

static qboolean ShouldDisplayMemGauge(const char *name, int mode)
{
    if (mode == 6) return true;  /* all */

    if (mode == 1) {
        /* Pool + islands (managed, sys, hunk, globals) + Pool Total */
        return (strncmp(name, "RAM_Pool_",     9) == 0 ||
                strncmp(name, "RAM_Managed_", 12) == 0 ||
                strncmp(name, "RAM_Sys_",      8) == 0 ||
                strncmp(name, "RAM_Hunk_",     9) == 0 ||
                strncmp(name, "RAM_Global_",  11) == 0);
    }
    if (mode == 2) {
        /* Per-tag breakdown */
        return (strncmp(name, "RAM_TAG_", 8) == 0);
    }
    if (mode == 3) {
        /* KOS system + ELF overhead (DC only; on PC, RAM_KOS_* never published) */
        return (strncmp(name, "RAM_KOS_", 8) == 0 ||
                strncmp(name, "RAM_ELF_", 8) == 0);
    }
    if (mode == 4) {
        /* PVR VRAM (published by Bridge_VRAM_PublishMetrics, next PR) */
        return (strncmp(name, "PVR_", 4) == 0);
    }
    if (mode == 5) {
        /* AICA sound RAM (published by Bridge_Sound_PublishMetrics, future) */
        return (strncmp(name, "AICA_", 5) == 0);
    }
    return false;
}

void SCR_DrawMemOverlay(void)
{
    if (!cl_metrics_mem || cl_metrics_mem->value <= 0) return;
    int mode = (int)cl_metrics_mem->value;
    int count = Metrics_GetCount();
    if (count == 0) return;

    float scale = SCR_GetConsoleScale();

    /* 2-column layout matching the original cl_memory.c: left column starts
     * at (8, 8); right column starts at (160, 8 + 35*scale) so it lines up
     * below the left header. */
    int y_left  = 8;
    int y_right = 8 + (int)(35 * scale);
    int matched_left  = 0;
    int matched_right = 0;
    int any_gauges_for_mode = 0;

    for (int i = 0; i < count; i++) {
        const metric_display_t *m = Metrics_GetDisplay(i);
        if (!m || !m->is_gauge) continue;       /* mem shows gauges only */
        if (!ShouldDisplayMemGauge(m->name, mode)) continue;

        any_gauges_for_mode = 1;

        double bytes = m->total_time_ms;
        char buf[128];
        if (bytes >= 1024.0 * 1024.0) {
            snprintf(buf, sizeof(buf), "%-20s: %6.2f MB", m->name, bytes / (1024.0 * 1024.0));
        } else {
            snprintf(buf, sizeof(buf), "%-20s: %6.1f KB", m->name, bytes / 1024.0);
        }

        if (MemColumnFor(m->name) == MEM_COL_RIGHT) {
            DrawStringScaled(160, y_right, buf, scale);
            y_right += 10;
            matched_right++;
        } else {
            DrawStringScaled(8, y_left, buf, scale);
            y_left += 10;
            matched_left++;
        }
    }

    /* Hint when the mode's category has no published gauges. The user gets
     * a single line explaining the bridge is missing, instead of a silent
     * empty screen. */
    if (!any_gauges_for_mode) {
        const char *hint = NULL;
        if (mode == 4) hint = "(PVR bridge not loaded)";
        else if (mode == 5) hint = "(AICA bridge not loaded)";
        else if (mode == 3) hint = "(KOS gauges are DC-only)";
        if (hint) {
            DrawStringScaled(8, 8, hint, scale);
        }
    }
}
```

### 4.5 `src/client/cl_memory.c` (DELETE)

After the merge, this file is removed. The 114 lines of `SCR_DrawMemoryOverlay` are replaced by `SCR_DrawMemOverlay` in `cl_metrics.c`. The old direct calls to `S_GetSoundRamStats` and `R_GetVRAMStats` are **dropped** in this implementation — they will return in their respective distributed bridges (`Bridge_Sound_PublishMetrics` future, `Bridge_VRAM_PublishMetrics` next).

### 4.6 `src/client/cl_screen.c` (callsite update)

The render call at `cl_screen.c:438-447` updates the cvar names and function names:

```c
if (cl_metrics_mem && cl_metrics_mem->value) {
    SCR_DrawMemOverlay();
}

if (cl_metrics_profiling && cl_metrics_profiling->value) {
    SCR_DrawProfilingOverlay();
}
```

The `extern` declarations at `cl_screen.c:64-68` are updated to match the new function names. `screen.h` (line 71-72) is also updated.

### 4.7 Build system

**`objs_common.mk`** (extend `BRIDGE_METRICS_OBJS_`):
```makefile
ifeq ($(MODE),debug)
    BRIDGE_METRICS_OBJS_ := \
        $(MAKRONCAST_SRC)/backends/metrics/metrics.o \
        $(MAKRONCAST_SRC)/backends/metrics/metrics_dispatcher.o \
        $(MAKRONCAST_SRC)/backends/ram/metrics_ram.o
else
    BRIDGE_METRICS_OBJS_ :=
endif
```

**No Makefile changes** (the forced-include exception in `Makefile:268` already applies; `metrics_ram.c` includes `header/common.h` explicitly per §4.2).

**No changes to `cvars_stub.c` link placement** (`BRIDGE_METRICS_STUB_OBJS_` stays as-is — `cl_metrics_ram` is registered there and the pointer is always available, even in release, for `metrics_ram.c` to early-return on `value == 0`).

### 4.8 Flow diagram

```
Qcommon_Frame
    |
    +-- Metrics_EndFrame()                    [backends/metrics/metrics.c]
            |
            +-- Metrics_DispatchAll()         [backends/metrics/metrics_dispatcher.c]
                    |
                    +-- Bridge_RAM_PublishMetrics()    [backends/ram/metrics_ram.c]
                    |       |
                    |       +-- Metrics_SetGauge("RAM_Pool_Total", bytes)
                    |       +-- Metrics_SetGauge("RAM_Managed_Used", bytes)
                    |       +-- Metrics_SetGauge("RAM_TAG_Tex", bytes)
                    |       +-- Metrics_SetGauge("RAM_KOS_Used", bytes)        [DC]
                    |       +-- ... more gauges ...
                    |
                    +-- Bridge_VRAM_PublishMetrics()   [backends/video/metrics_vram.c -- next]
                    +-- (Bridge_Sound_PublishMetrics)  [future]

SCR_UpdateScreen
    |
    +-- SCR_DrawMemOverlay()           [cl_metrics.c]
    |       |
    |       +-- iterates metric_display_t[]
    |       +-- filters is_gauge == true
    |       +-- filters by name prefix per cl_metrics_mem mode
    |       +-- routes by prefix: RAM_* left, AICA_*/PVR_* right
    |       +-- if mode's category empty: shows hint line
    |
    +-- SCR_DrawProfilingOverlay()     [cl_metrics.c]
            |
            +-- iterates metric_display_t[]
            +-- filters is_gauge == false
            +-- filters by name prefix per cl_metrics_profiling mode
```

### 4.9 Gauge naming convention (KEEP IN SYNC)

| Bridge | Gauge prefix | Example |
|---|---|---|
| `Bridge_RAM_PublishMetrics` (this implementation) | `RAM_*` | `RAM_Pool_Total`, `RAM_TAG_Tex` |
| `Bridge_VRAM_PublishMetrics` (next) | `PVR_*` | `PVR_Used`, `PVR_Free` |
| `Bridge_Sound_PublishMetrics` (future) | `AICA_*` | `AICA_Used`, `AICA_Free` |
| `Bridge_KOS_PublishMetrics` (future) | `KOS_*` | (likely merged into `RAM_KOS_*`) |

The prefix is the first underscore-separated token. `ShouldDisplayMemGauge` switches on the prefix; `MemColumnFor` routes by it. The convention must be consistent across bridges.

## 5. Files to touch

| File | Type of change | Lines est. |
|---|---|---|
| `src/common/header/metrics.h` | Rename `cl_stats_metrics` → `cl_metrics_profiling`, `cl_stats_mem` → `cl_metrics_mem`; add `cl_metrics_ram` extern; add `Mem_Enabled()` macro; update `Metrics_Enabled()` macro | +4 / -3 |
| `src/backends/metrics/cvars_stub.c` | Rename `Cvar_Get` calls; add `cl_metrics_ram` registration | +2 / -2 |
| `src/backends/ram/metrics_ram.c` | **NEW**: `Bridge_RAM_PublishMetrics` | +70 |
| `src/backends/metrics/metrics_dispatcher.c` | Add `Bridge_RAM_PublishMetrics` weak stub + call in `Metrics_DispatchAll`; update KEEP IN SYNC comment | +3 / -1 |
| `src/client/cl_metrics.c` | Absorb memory overlay; rename `SCR_DrawMetricsOverlay` → `SCR_DrawProfilingOverlay`; add `SCR_DrawMemOverlay` (with 2-column routing + hint) + `ShouldDisplayMemGauge` + `MemColumnFor`; add `cl_metrics_profiling 6` alias | +90 / -10 |
| `src/client/cl_memory.c` | **DELETE** | -114 |
| `src/client/cl_screen.c` | Update cvar names + function names at callsite | +2 / -2 |
| `src/client/header/screen.h` | Update `SCR_DrawMemoryOverlay` → `SCR_DrawMemOverlay` decl | -1 / +1 |
| `src/client/header/client.h` | Update cvar extern names | -2 / +2 |
| `src/client/cl_main.c` | Update comment | -2 / +2 |
| `objs_common.mk` | Add `metrics_ram.o` to `BRIDGE_METRICS_OBJS_` | +1 / -0 |

**Total**: ~+180 / ~-130. Net +50 lines (mostly the new `metrics_ram.c` and the overlay functions in `cl_metrics.c`).

**Zero changes** in `yquake2/`.

## 6. Verification

### 6.1 Build debug (PC)

```bash
make clean
./mkdc pc 32   # or 64
ls -l build/makroncast_pc32_gl_debug
```

1. Run, open console (`~`).
2. `cl_metrics_profiling 5` → must show timer metrics (same content as before, since the storage didn't change).
3. `cl_metrics_profiling 2` → must show only `R_*`, `RE_*`, `D_*` timers.
4. `cl_metrics_profiling 6` → same content as `5` (alias).
5. `cl_metrics_mem 0` → no memory overlay.
6. `cl_metrics_mem 1` → shows `RAM_Pool_Total`, `RAM_Managed_Used`, `RAM_Managed_Cap` in the left column.
7. `cl_metrics_mem 2` → shows per-tag `RAM_TAG_*` lines in the left column.
8. `cl_metrics_mem 3` → on PC, shows `(KOS gauges are DC-only)` hint (the `#ifdef PLATFORM_DC` block is skipped, so no `RAM_KOS_*` gauges are published).
9. `cl_metrics_mem 4` → shows `(PVR bridge not loaded)` hint (VRAM bridge not yet present).
10. `cl_metrics_mem 5` → shows `(AICA bridge not loaded)` hint.
11. `cl_metrics_mem 6` → shows all RAM gauges (left column).
12. `cl_metrics_ram 0` → all `RAM_*` gauges disappear from `cl_metrics_mem N`. `cl_metrics_ram 1` → re-enable.
13. `cvarlist | grep cl_metrics` → must list `cl_metrics_profiling`, `cl_metrics_mem`, `cl_metrics_threshold`, `cl_metrics_ram`.
14. Verify no warnings in build output.

### 6.2 Build release (PC)

```bash
make clean
./mkdc pc 32   # or 64
ls -l build/makroncast_pc32_gl_release
```

1. Compare size with debug — must be **smaller** (the new `metrics_ram.o` is debug-only).
2. `nm build/makroncast_pc32_gl_release | grep Bridge_RAM_PublishMetrics` → must return empty.
3. `nm build/makroncast_pc32_gl_release | grep Metrics_EndFrame` → must return empty (the entire metrics subsystem is debug-only).
4. Run, open console.
5. `cl_metrics_profiling 5` → no timers shown (debug-only).
6. `cl_metrics_mem 1` → no gauges shown (debug-only).
7. `cvarlist | grep cl_metrics` → cvars exist (always-linked), but their values stay 0 (no publisher).

### 6.3 DC builds + runtime verification

```bash
./mkdc dc      # both gl and soft
```

Builds must compile and run. The verification cannot end at "compiles":

1. Boot the DC binary on an emulator or real hardware.
2. Load a level (so `Mem_*` returns real values; empty/menu screens may have minimal usage).
3. Open the console and run `cl_metrics_mem 3`.
4. Confirm that two new lines appear: `RAM_KOS_Used: NNN KB` and `RAM_ELF_Overhead: NNN KB`, both with **non-zero** values.
5. Without this runtime check, the `#ifdef PLATFORM_DC` block in `metrics_ram.c` is unverified (compiles fine but the KOS path is dead code until exercised).

### 6.4 Verify no regressions in `fs_main.c`

The 8 `Metrics_Enabled()` callsites in `src/backends/filesystem/fs_main.c` use the macro, which now checks `cl_metrics_profiling` instead of `cl_stats_metrics`. The behaviour is identical: when the cvar is NULL or 0, the log is suppressed; when > 0, the log runs. `make pc.debug.gl` and load a savegame to confirm the filesystem logs still work.

### 6.5 grep verification

```bash
grep -rn "cl_stats_metrics" src/ yquake2/             # must be empty
grep -rn "cl_stats_mem" src/ yquake2/                 # must be empty
grep -rn "SCR_DrawMemoryOverlay" src/                 # must be empty
grep -rn "SCR_DrawMetricsOverlay" src/                # must be empty (renamed)
grep -rn "cl_memory" src/                             # must be empty (file deleted)
grep -rn "Metrics_Enabled(void)" src/                 # must be empty (still a macro)
grep -n "Metrics_EndFrame" src/common/header/metrics.h # must show #define Metrics_EndFrame() ((void)0)
```

The last grep is the release-build no-op check: confirms `frame.c`'s call to `Metrics_EndFrame()` expands to `((void)0)` when `ENABLE_METRICS=0`, with no link error.

## 7. Risks and mitigations

| Risk | Severity | Mitigation |
|---|---|---|
| `backends/ram/metrics_ram.c` excluded from forced include → undefined `cvar_t` | Medium | Explicit `#include "header/common.h"` in the file. Documented in file header. |
| Per-island gauges missing because API doesn't expose per-island getters | Low | Gauges limited to what the current `cl_memory.c` shows (`Mem_GetTotalUsed`, `Mem_GetIslandUsed(RAM_TAG_NONE)`, `Mem_GetUsedByTag(TAG_*)`). Islands can be added in a follow-up if the API allows. |
| `cl_metrics_mem N` references a non-existent bridge (e.g. mode 4 before the VRAM bridge lands) | Low | `ShouldDisplayMemGauge` filters by name prefix; no gauges with that prefix exist → nothing shown. `SCR_DrawMemOverlay` also shows a hint line `(PVR bridge not loaded)` so the user knows the cvar is valid but the publisher is missing. |
| 2-column layout lost from old `cl_memory.c` | **Medium** | **Preserved** in this implementation via `MemColumnFor` routing. `RAM_*` gauges go left, `AICA_*`/`PVR_*` go right. Layout matches the original `cl_memory.c:86-88` (left x=8, right x=160, right y=8+35*scale). Commit message should mention "2-column memory overlay layout preserved". |
| `cl_stats_mem` users with saved configs | Low | User explicitly waived back-compat (decision §2). Documented in commit message. |
| Per-bridge cvar (`cl_metrics_ram`) registered centrally, not in a `Bridge_RAM_CvarsInit` | Low | By design: the per-bridge cvar lives in `cvars_stub.c::Metrics_CvarsInit`. No `Bridge_RAM_CvarsInit` exists yet because RAM has no extra cvars beyond the enable flag. If RAM later needs a cvar specific to itself, add a strong `Bridge_RAM_CvarsInit` in `metrics_ram.c` and a corresponding weak stub in `cvars_stub.c` (mirror the VRAM pattern). |
| Memory overlay shows gauges from previous frames (gauges are persistent) | Low | By design: gauges represent the current value, overwritten every frame. The overlay always shows the latest. No "stale" issue. |
| `Metrics_GetCount` returns non-zero in release because `cl_stats_metrics` etc. are 0 but the storage is empty | None | `Metrics_GetCount` returns `num_metrics_display` (count of entries in `metrics_display[]`). In release, the array is empty (no publishers), so count is 0. The overlay returns early. |
| Hint line `(PVR bridge not loaded)` shown when user actually has the cvar but no gauges published | Low | This happens when `cl_metrics_vram 0` (the per-bridge enable) or when the bridge is genuinely absent. The hint is informative in both cases — the user knows the data is not flowing. |
| `RAM_TAG_Cv-Cmd` pre-existing wart (sum of TAG_CVAR + TAG_CMD) | Low | **Preserved** explicitly in `metrics_ram.c` with a code comment. Not introduced by this plan. Split into two gauges left for follow-up. |

## 8. Out of scope

- **`Bridge_VRAM_PublishMetrics`** (next): emits `PVR_*` gauges. Will use the same `cl_metrics_vram` pattern. Mode 4 of `cl_metrics_mem` already filters by `PVR_*` prefix in `ShouldDisplayMemGauge` and the hint `(PVR bridge not loaded)` is already in place.
- **`Bridge_Sound_PublishMetrics`** (future): emits `AICA_*` gauges. Will use `cl_metrics_sram`. Mode 5 of `cl_metrics_mem` already filters by `AICA_*` prefix; hint `(AICA bridge not loaded)` already in place.
- **Per-island gauges**: if the memory API exposes per-island getters (`Mem_GetIslandUsed` with island-specific tags), add `RAM_Sys_Used`, `RAM_Hunk_Used`, `RAM_Globals_Used`. Deferred until the API supports it cleanly.
- **Historical gauge tracking** (min/max/avg over time): the `metric_display_t` struct supports it for timers but not yet for gauges. Could be added in a follow-up.
- **Gauge threshold filter** (`cl_metrics_threshold`): currently applies only to timers. Could be extended to filter gauges below a size threshold (e.g. hide tags < 4 KB). Deferred.
- **Splitting `RAM_TAG_Cv-Cmd` into two gauges**: pre-existing wart preserved; cleanup deferred.

## 9. Implementation order

**Phase 1 — Renames (no behaviour change)**

1. Rename `cl_stats_metrics` → `cl_metrics_profiling` everywhere.
2. Rename `cl_stats_mem` → `cl_metrics_mem` everywhere.
3. Rename `SCR_DrawMetricsOverlay` → `SCR_DrawProfilingOverlay` everywhere.
4. Verify build (debug + release) still works. No behaviour change.

**Phase 2 — Bridge + per-bridge cvar**

5. Add `cl_metrics_ram` extern in `metrics.h` and registration in `cvars_stub.c::Metrics_CvarsInit`.
6. Add `Bridge_RAM_PublishMetrics` weak stub + call in `metrics_dispatcher.c::Metrics_DispatchAll`.
7. Create `src/backends/ram/metrics_ram.c` with `Bridge_RAM_PublishMetrics` (no `Bridge_RAM_CvarsInit`).
8. Add `metrics_ram.o` to `BRIDGE_METRICS_OBJS_` in `objs_common.mk`.
9. Verify build (debug + release) compiles. The metrics storage now has `RAM_*` gauges published, but the overlay is still profiling-only (no `SCR_DrawMemOverlay` yet). Verify the array is populated via the log `Metrics: Registered 'RAM_*' (id=N)` already emitted by `FindMetric` in `metrics.c:86`.

**Phase 3 — Overlay merge**

10. Add `SCR_DrawMemOverlay` (with 2-column routing via `MemColumnFor`, hint line for empty modes) + `ShouldDisplayMemGauge` to `cl_metrics.c`.
11. Add `cl_metrics_profiling 6` alias in `ShouldDisplayTimer`.
12. Update callsite in `cl_screen.c` to use new cvar/function names.
13. Update `screen.h` and `client.h` declarations.
14. Delete `src/client/cl_memory.c`.
15. Build debug + release; verify all 4 overlay modes (1-6 of `cl_metrics_mem`, 1-5 of `cl_metrics_profiling`).
16. Final grep checks (DoD §0.2).

**Phase 4 — DC verification**

17. Build `debug.gl` and `gl` (DC).
18. Runtime: load a level, `cl_metrics_mem 3`, confirm `RAM_KOS_Used` and `RAM_ELF_Overhead` show non-zero values.

## 10. Open questions

1. **Per-bridge cvar ownership**: is `cl_metrics_ram` registered in `cvars_stub.c` (centralized, current proposal) or in a future `Bridge_RAM_CvarsInit` (per-bridge, mirroring the VRAM pattern)? **Recommended: centralized** for simplicity. Per-bridge `Bridge_RAM_CvarsInit` becomes the extension point for *additional* cvars the bridge needs; we don't create it until then.
2. **Gauge unit display**: are values stored in bytes (with the overlay formatting as KB/MB) or in KB directly? **Recommended: bytes** (raw, no precision loss); overlay formats.
3. **What happens to `cl_metrics_threshold`?** Stays as-is (per-feature cvar, not overlay toggle).
4. **Bridge return value**: should `Bridge_RAM_PublishMetrics` return `qboolean` (success/fail) like other bridges, or `void`? **Recommended: `void`**, the early-return on `cl_metrics_ram == 0 || value == 0` is the only failure mode and it does not need to propagate.
5. **Hint message format**: `(PVR bridge not loaded)`, `(AICA bridge not loaded)`, `(KOS gauges are DC-only)`. **Recommended as-is**: short, debug-only, parenthetical so the user knows it's metadata, not a gauge value.

## 11. Troubleshooting FAQ

### Error: `undefined reference to 'Bridge_RAM_PublishMetrics'` (debug)

**Cause**: `metrics_dispatcher.c` calls the function but `metrics_ram.c` is not linked.

**Fix**: verify `objs_common.mk`:
```makefile
ifeq ($(MODE),debug)
    BRIDGE_METRICS_OBJS_ := \
        ... \
        $(MAKRONCAST_SRC)/backends/ram/metrics_ram.o
endif
```

### Error: `cvar_t undeclared` in `metrics_ram.c`

**Cause**: `backends/ram/` files skip the `-include common.h` rule (`Makefile:268`).

**Fix**: add explicit include at the top of `metrics_ram.c`:
```c
#include "header/common.h"
```

### Error: `cl_metrics_ram undeclared` in `cvars_stub.c`

**Cause**: missing `extern` declaration in `metrics.h`.

**Fix**: verify `metrics.h` has:
```c
extern cvar_t *cl_metrics_ram;
```
And `cvars_stub.c` includes `metrics.h` transitively (via `common.h` forced include).

### Warning: `'cl_metrics_ram' defined but not used` (release)

**Cause**: in release, `metrics_ram.c` is not linked, but `cvars_stub.c` defines the pointer as NULL. The optimizer may warn.

**Fix**: in `cvars_stub.c`, mark the pointer as used or just accept the warning. The pointer is read by `Mem_Enabled()` (macro) and `metrics_ram.c::Bridge_RAM_PublishMetrics` (debug-only, so unused in release but the macro still touches it). The warning should not appear.

### `cl_metrics_mem 1` shows nothing

**Cause**: `Bridge_RAM_PublishMetrics` early-returns because `cl_metrics_ram` is 0 or NULL, OR the per-bridge enable is not registered.

**Fix**:
1. `cl_metrics_ram 1` in console.
2. Verify the cvar is registered: `cvarlist | grep cl_metrics`.
3. If cvar is missing, check `cvars_stub.c::Metrics_CvarsInit` and ensure it runs (i.e. `Metrics_Init` is called — which happens in `Qcommon_Init`).

### `cl_metrics_mem 3` shows nothing on DC (and no hint either)

**Cause**: `KOS_GetSystemUsedRam` is not linked, or `Mem_GetIslandCapacity` returns 0, or the platform check fails.

**Fix**:
1. Verify `KOS_GetSystemUsedRam` is defined in `ram_dc.c` and exported.
2. Add temporary `Com_Printf` in `Bridge_RAM_PublishMetrics` to confirm the function is called on DC.
3. Check that the `Metrics_SetGauge` calls execute (storage gets populated). The log `Metrics: Registered 'RAM_KOS_Used' (id=N)` from `FindMetric` is the first sign that publishing works.

### Memory overlay shows old values from previous frames

**Cause**: gauges are persistent by design, but if `Bridge_RAM_PublishMetrics` stops being called (e.g. `cl_metrics_ram 0`), the values stay at the last published state. This is **expected behaviour** — the overlay reflects the last published value. To force a reset, set `cl_metrics_ram 0` (publishing stops) or restart the engine.

### Hint `(PVR bridge not loaded)` appears when it shouldn't

**Cause**: `Bridge_VRAM_PublishMetrics` is missing (next PR not landed yet) or the user set `cl_metrics_vram 0`. Both are legitimate. The hint is correct in both cases.

**Fix**: when the next PR lands, the hint disappears automatically (gauges fill the mode).

### 2-column layout looks misaligned

**Cause**: `scale` value differs from the original `cl_memory.c` (which used `SCR_GetConsoleScale()` for the y offset).

**Fix**: confirm `scale = SCR_GetConsoleScale()` in `SCR_DrawMemOverlay`. The right column `y = 8 + (int)(35 * scale)` matches the original `cl_memory.c:88`.

---

*Plan ready for implementation. User has approved the adjustments and will commit when tests are satisfactory.*
