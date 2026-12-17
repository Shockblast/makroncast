/*
 * Makroncast - cvars_stub.c
 *
 * Debug-only (METRICS_OBJS_): defines the cl_metrics_* cvars and
 * registers the metrics commands/bridge cvars in Metrics_CvarsInit().
 * Release does not link this TU and has no cl_metrics_* symbols.
 */

#include "../../common/header/common.h"

/* Cvar pointers. Always-linked so 100+ callsites can reference them as
 * `extern` even in release. See metrics.h for the full documentation. */
cvar_t *cl_metrics_profiling = NULL;
cvar_t *cl_metrics_mem       = NULL;
cvar_t *cl_metrics_threshold = NULL;

#if ENABLE_METRICS
#include "metrics_common.h"

/* Bridge cvars init list lives in metrics_bridges.inc (shared with
 * metrics_dispatcher.c). */
#include "metrics_bridges.inc"

#define X(id, fn) void fn(void);
METRIC_BRIDGE_CVARS(X)
#undef X

/* Forward declaration of Metrics_Reset_f (defined in metrics.c) */
extern void Metrics_Reset_f(void);
extern void Metrics_Dump_f(void);
extern void Metrics_Dump_Save_f(void);

void Metrics_CvarsInit(void) {
	/* Shared cvars of the metrics subsystem.
	 * See metrics.h for per-cvar documentation. */
	cl_metrics_profiling = Cvar_Get("cl_metrics_profiling", "0", 0);
	cl_metrics_mem       = Cvar_Get("cl_metrics_mem",       "0", 0);
	cl_metrics_threshold = Cvar_Get("cl_metrics_threshold", "0", 0);
	Cmd_AddCommand("metrics_reset", Metrics_Reset_f);
	Cmd_AddCommand("metrics_dump", Metrics_Dump_f);
	Cmd_AddCommand("metrics_dump_save", Metrics_Dump_Save_f);
	Cmd_AddCommand("mem_analyze",   Mem_Analyze_f);
	Cmd_AddCommand("mem_check",     Mem_Check_f);
	Cmd_AddCommand("mem_buffers",   Mem_Buffers_f);
	Cmd_AddCommand("mem_buffer_find", Mem_BufferFind_f);
	Cmd_AddCommand("mem_regions",   Mem_Regions_f);

	/* Delegate to each bridge that owns cvars. */
#define X(id, fn) fn();
	METRIC_BRIDGE_CVARS(X)
#undef X
}
#endif
