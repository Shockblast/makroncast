/*
 * Makroncast - metrics.h
 *
 * Tier-1 header: auto-included by 100+ callsites.
 * Contains ONLY inline macros, metric_display_t, and the shared cvar_t pointer.
 * For the runtime API (SetGauge, CvarsInit, DispatchAll) include metrics_common.h.
 */

#ifndef METRICS_H
#define METRICS_H

#include "shared.h"

#ifndef ENABLE_METRICS
#define ENABLE_METRICS 0
#endif

/* Metric metadata (Phase 4). Kept lightweight because metrics.h is
 * auto-included by all callsites; the declarative catalog lives in
 * backends/metrics/metrics.c. */
typedef enum {
	METRIC_KIND_TIMER = 0,
	METRIC_KIND_COUNTER,
	METRIC_KIND_GAUGE
} metric_kind_t;

typedef enum {
	METRIC_UNIT_MS = 0,
	METRIC_UNIT_US,
	METRIC_UNIT_BYTES,
	METRIC_UNIT_COUNT,
	METRIC_UNIT_FPS,
	METRIC_UNIT_PERCENT
} metric_unit_t;

typedef enum {
	METRIC_CAT_GAME = 0,
	METRIC_CAT_SYSTEM,
	METRIC_CAT_FS,
	METRIC_CAT_RENDER,
	METRIC_CAT_UI,
	METRIC_CAT_SOUND,
	METRIC_CAT_MEM_POOL,
	METRIC_CAT_MEM_KOS,
	METRIC_CAT_MEM_VRAM,
	METRIC_CAT_MEM_SRAM,
	METRIC_CAT_HW,
	METRIC_CAT_MISC,
	METRIC_CAT_COUNT
} metric_category_t;

#define METRIC_NAME_MAX 64

/* Display snapshot. `name` points to the registry's stable name. */
typedef struct {
	const char *name;
	metric_kind_t kind;
	metric_unit_t unit;
	metric_category_t category;
	qboolean persistent;
	qboolean updated;         /* timer/counter: updated this frame; gauge: published this frame */
	qboolean has_value;       /* has at least one fresh sample since reset (overlay holds last value) */
	double frame_value;       /* last-frame sum (ms timer / raw counter) or gauge value */
	uint32_t frame_count;     /* last-frame events */
	double total_value;       /* lifetime sum (persistent entries) */
	uint32_t total_count;     /* lifetime events (persistent entries) */
	double min_value;         /* frame minimum (timer) */
	double max_value;         /* session peak (timer) / gauge peak */
} metric_display_t;

#if ENABLE_METRICS
	/* Instrumentation functions (defined in backends/metrics/metrics.c) */
	void _Metrics_Begin(const char *name);
	void _Metrics_End(void);
	void Metrics_Init(void);
	void Metrics_StartFrame(void);
	void Metrics_EndFrame(void);
	void Metrics_AccumulateTime(const char *name, uint64_t us);
	void Metrics_AccumulateCount(const char *name, uint64_t count);

	/* Resolved-ID fast paths: resolve once at first use, then no name scan. */
	int Metrics_TimerId(const char *name);
	int Metrics_CounterId(const char *name);
	int Metrics_GaugeId(const char *name);
	void Metrics_BeginId(int id);
	void Metrics_AccumulateTimeId(int id, uint64_t us);
	void Metrics_AccumulateCountId(int id, uint64_t count);
	void Metrics_CountById(int id, uint64_t count);
	void Metrics_SetGaugeId(int id, double value);

	/* Display readback + metadata helpers (used by overlays/reports) */
	int Metrics_GetCount(void);
	const metric_display_t* Metrics_GetDisplay(int index);
	const metric_display_t* Metrics_GetDisplayById(int id);
	const char *Metrics_CategoryName(metric_category_t category);
	const char *Metrics_UnitName(metric_unit_t unit);
	void Metrics_FormatValue(double value, metric_unit_t unit, char *buf, size_t size);

	#define Metrics_Begin(name)                       _Metrics_Begin(name)
	#define Metrics_End()                             _Metrics_End()
#else
	/* Release: everything resolves to no-op. No link error. */
	#define Metrics_Begin(name)                       ((void)0)
	#define Metrics_End()                             ((void)0)
	#define Metrics_Init()                            ((void)0)
	#define Metrics_StartFrame()                      ((void)0)
	#define Metrics_EndFrame()                        ((void)0)
	#define Metrics_AccumulateTime(name, us)          ((void)0)
	#define Metrics_AccumulateCount(name, count)      ((void)0)
	#define Metrics_TimerId(name)                     (-1)
	#define Metrics_CounterId(name)                   (-1)
	#define Metrics_GaugeId(name)                     (-1)
	#define Metrics_BeginId(id)                       ((void)0)
	#define Metrics_AccumulateTimeId(id, us)          ((void)0)
	#define Metrics_AccumulateCountId(id, count)      ((void)0)
	#define Metrics_CountById(id, count)              ((void)0)
	#define Metrics_SetGaugeId(id, value)             ((void)0)

	#define Metrics_GetCount()                        0
	#define Metrics_GetDisplay(i)                     NULL
	#define Metrics_GetDisplayById(i)                 NULL
	#define Metrics_CategoryName(c)                   ""
	#define Metrics_UnitName(u)                       ""
	#define Metrics_FormatValue(v, u, b, n)           do { if (b && n) b[0] = 0; } while (0)
#endif

/* ============================================================================
 * Metrics cvars
 *
 * Definitions live in backends/metrics/cvars_stub.c::Metrics_CvarsInit
 * (debug-only objects; release has no cl_metrics_* symbols).
 *
 * Namespace convention:
 *   cl_metrics_profiling  -- overlay toggle for TIMERS (Metrics_Begin/End)
 *   cl_metrics_mem        -- overlay toggle for GAUGES  (Metrics_SetGauge)
 *   cl_metrics_threshold  -- per-feature filter (hides small timers)
 *   cl_metrics_<bridge>   -- per-bridge enable flag (controls publishing)
 *
 * See PLAN_MEMORY_METRICS.md for the full design.
 * ============================================================================
 */

#if ENABLE_METRICS
/* Overlay toggle for per-frame function timing (R_DrawWorld, SCR_UpdateScreen,
 * SV_Frame, etc.) plus the render-category gauges (PVR_*). Mode filters by
 * name prefix in SCR_DrawProfilingOverlay:
 *   0=off, 1=Game/Sys/FS, 2=Render, 3=UI, 4=Sound, 5=All, 6=alias of 5
 *   (filters by metric category metadata, not by name prefix). */
extern cvar_t *cl_metrics_profiling;

/* Overlay toggle for instantaneous gauges (RAM, KOS, VRAM, SRAM) published
 * by distributed bridges via Metrics_SetGauge. Mode filters by name prefix
 * in SCR_DrawMemOverlay:
 *   0=off, 1=Pools (mem-pool category), 2=(reserved; per-tag detail via
 *   mem_dumptag/mem_regions in debug builds), 3=KOS (mem-kos), 4=VRAM,
 *   5=SRAM, 6=All (filters by metric category metadata).
 * Gauges are still published to storage even when this is 0; this only hides
 * the on-screen rendering. */
extern cvar_t *cl_metrics_mem;

/* Per-feature filter for the profiling overlay. Hides timers whose
 * last-frame time (microseconds) is strictly less than this value. Useful to
 * suppress noise from sub-millisecond functions that flood the overlay.
 * Only applies to timer entries, NOT to gauges. 0 = disabled. */
extern cvar_t *cl_metrics_threshold;

/* Per-bridge enable flag for MEM_PublishMetrics
 * (src/backends/ram/metrics_ram.c). When 0, the bridge early-returns and
 * no RAM_* gauges are published; the memory overlay shows nothing for the
 * RAM category. Pattern reused by cl_metrics_vram and cl_metrics_sram. */


/* Always-safe check (macro, not function). NULL-safe. Works in debug and release. */
#define Metrics_Enabled() (cl_metrics_profiling && cl_metrics_profiling->value != 0)
#define Mem_Enabled()     (cl_metrics_mem && cl_metrics_mem->value != 0)
#else
/* Release: diagnostics compile out; no cl_metrics_* symbols are linked. */
#define Metrics_Enabled() (0)
#define Mem_Enabled()     (0)
#endif

#endif
