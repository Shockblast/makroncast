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

/* Display struct (always available, used by cl_metrics.c).
 * Defined ABOVE the #ifdef so the `const metric_display_t*` pointer
 * used inside the #ifdef is not an incomplete type (compiles, but it's a smell).
 */
typedef struct {
	char name[32];
	double total_time_ms;
	uint32_t count;
	double min_time_ms;
	double max_time_ms;
	qboolean is_gauge;        /* NEW: distinguishes gauges from timers/counters */
} metric_display_t;

#ifdef ENABLE_METRICS
	/* Instrumentation functions (defined in backends/metrics/metrics.c) */
	void _Metrics_Begin(const char *name);
	void _Metrics_End(void);
	void Metrics_Init(void);
	void Metrics_StartFrame(void);
	void Metrics_EndFrame(void);
	void Metrics_AccumulateTime(const char *name, uint64_t us);
	void Metrics_AccumulateCount(const char *name, uint64_t count);

	/* Display readback (used by cl_metrics.c) */
	int Metrics_GetCount(void);
	const metric_display_t* Metrics_GetDisplay(int index);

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

	#define Metrics_GetCount()                        0
	#define Metrics_GetDisplay(i)                     NULL
#endif

/* ============================================================================
 * Metrics cvars
 *
 * Definitions live in backends/metrics/cvars_stub.c::Metrics_CvarsInit
 * (always-linked, so the pointers are valid in debug AND release).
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

/* Overlay toggle for per-frame function timing (R_DrawWorld, SCR_UpdateScreen,
 * SV_Frame, etc.). Mode filters by name prefix in SCR_DrawProfilingOverlay:
 *   0=off, 1=Game/Sys (SV_*,CL_*,FS_*,G_*,Sys_*),
 *   2=Render (R_*,RE_*,D_*), 3=UI (SCR_*,M_*,CON_*,HUD,Menu),
 *   4=Sound (S_*), 5=All, 6=alias of 5 (symmetry with cl_metrics_mem). */
extern cvar_t *cl_metrics_profiling;

/* Overlay toggle for instantaneous gauges (RAM, KOS, VRAM, AICA) published
 * by distributed bridges via Metrics_SetGauge. Mode filters by name prefix
 * in SCR_DrawMemOverlay:
 *   0=off, 1=Pool+islands (RAM_Pool_*,RAM_Managed_*,RAM_Sys_*,RAM_Hunk_*,RAM_Global_*),
 *   2=Tags (RAM_TAG_*), 3=KOS+ELF (DC only, RAM_KOS_*,RAM_ELF_*),
 *   4=VRAM (PVR_*, future bridge), 5=AICA (AICA_*, future bridge), 6=All.
 * Gauges are still published to storage even when this is 0; this only hides
 * the on-screen rendering. */
extern cvar_t *cl_metrics_mem;

/* Per-feature filter for the profiling overlay. Hides timers whose
 * total_time (microseconds) is strictly less than this value. Useful to
 * suppress noise from sub-millisecond functions that flood the overlay.
 * Only applies to is_timer entries, NOT to gauges. 0 = disabled. */
extern cvar_t *cl_metrics_threshold;

/* Per-bridge enable flag for Bridge_RAM_PublishMetrics
 * (src/backends/ram/metrics_ram.c). When 0, the bridge early-returns and
 * no RAM_* gauges are published; the memory overlay shows nothing for the
 * RAM category. Pattern reused by cl_metrics_vram and cl_metrics_sram. */
extern cvar_t *cl_metrics_ram;

/* Always-safe check (macro, not function). NULL-safe. Works in debug and release. */
#define Metrics_Enabled() (cl_metrics_profiling && cl_metrics_profiling->value != 0)
#define Mem_Enabled()     (cl_metrics_mem && cl_metrics_mem->value != 0)

#endif
