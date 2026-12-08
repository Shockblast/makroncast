/*
 * Makroncast - cvars_stub.c
 *
 * Defines the cvar_t *cl_metrics_* pointers always as NULL.
 * In release they stay NULL; in debug Metrics_CvarsInit() assigns them.
 *
 * Also serves as the extension point where each distributed bridge
 * (backends/<bridge>/metrics_*.c) can register its own cvars via
 * a strong Bridge_X_CvarsInit that overrides the weak stub below.
 *
 * Always-linked: this .c lives in COMMON_OBJS_ unconditionally.
 *   Reason: the 100+ callsites reference cl_metrics_* as `extern`.
 *   If this .c is not linked, link error.
 */

#include "../../common/header/common.h"

/* Cvar pointers. Always-linked so 100+ callsites can reference them as
 * `extern` even in release. See metrics.h for the full documentation. */
cvar_t *cl_metrics_profiling = NULL;
cvar_t *cl_metrics_mem       = NULL;
cvar_t *cl_metrics_threshold = NULL;

#if ENABLE_METRICS
#include "metrics_common.h"

/* Distributed bridges: weak stubs so the debug build links even when a
 * specific bridge's metrics_*.c is not present. When a bridge defines the
 * strong version (no weak) in its metrics_*.c, it overrides the weak stub
 * without conflict. Same pattern as metrics_dispatcher.c.
 *
 * To add a new bridge:
 *   1. Add a strong Bridge_X_CvarsInit in the bridge's metrics_*.c
 *   2. (Optional) Add a weak stub here to keep the build linkable when
 *      the bridge's metrics_*.c is not present (e.g. before its PR lands)
 *   3. Update metrics_dispatcher.c to call the bridge's PublishMetrics
 *   4. Update metrics.h if the bridge introduces new cl_metrics_<bridge>
 *      per-bridge enable cvars
 *
 * KEEP IN SYNC:
 *   - metrics_dispatcher.c::Metrics_DispatchAll  <- calls Bridge_X_PublishMetrics
 *   - metrics.h                                  <- extern cl_metrics_<bridge>
 *   - Any future metrics_*.c                    <- must appear in BOTH
 *                                                  this file AND metrics_dispatcher.c
 */
__attribute__((weak)) void VRAM_CvarsInit(void) { /* Plan 2: override */ }
__attribute__((weak)) void PVRStats_CvarsInit(void) { }  /* display/metrics_pvr.c */
__attribute__((weak)) void MLOAD_CvarsInit(void) { }     /* metrics_load.c (TEMP Fase 0b) */
                   void MEM_CvarsInit(void); /* declared in metrics_ram.c */
__attribute__((weak)) void MEM_CvarsInit(void) { }
/* __attribute__((weak)) void SNDMetrics_CvarsInit(void) { } */  /* future */
/* __attribute__((weak)) void Bridge_KOS_CvarsInit(void) { } */    /* future */

/* Forward declaration of Metrics_Reset_f (defined in metrics.c) */
extern void Metrics_Reset_f(void);
extern void Metrics_Dump_f(void);
extern void Metrics_Dump_SaveVMU_f(void);

void Metrics_CvarsInit(void) {
	/* Shared cvars of the metrics subsystem.
	 * See metrics.h for per-cvar documentation. */
	cl_metrics_profiling = Cvar_Get("cl_metrics_profiling", "0", 0);
	cl_metrics_mem       = Cvar_Get("cl_metrics_mem",       "0", 0);
	cl_metrics_threshold = Cvar_Get("cl_metrics_threshold", "0", 0);
	Cmd_AddCommand("metrics_reset", Metrics_Reset_f);
	Cmd_AddCommand("metrics_dump", Metrics_Dump_f);
	Cmd_AddCommand("metrics_dump_save", Metrics_Dump_SaveVMU_f);
	Cmd_AddCommand("metrics_dump_vmu", Metrics_Dump_SaveVMU_f);
	Cmd_AddCommand("mem_analyze",   Mem_Analyze_f);
	Cmd_AddCommand("mem_check",     Mem_Check_f);
	Cmd_AddCommand("mem_buffers",   Mem_Buffers_f);
	Cmd_AddCommand("mem_buffer_find", Mem_BufferFind_f);
	Cmd_AddCommand("mem_regions",   Mem_Regions_f);

	/* Delegate to each bridge that owns cvars.
	 * No guard needed: the weak stub guarantees the symbol always exists. */
	VRAM_CvarsInit();
	PVRStats_CvarsInit();
	MLOAD_CvarsInit();
	MEM_CvarsInit();
	/* SNDMetrics_CvarsInit(); */
	/* Bridge_KOS_CvarsInit(); */
}
#endif
