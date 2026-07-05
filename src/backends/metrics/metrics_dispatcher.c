/*
 * Makroncast - metrics_dispatcher.c
 *
 * Hardcoded list of publishers. Each distributed bridge exposes
 * Bridge_X_PublishMetrics() and is called from here once per frame
 * (via Metrics_DispatchAll, invoked by Metrics_EndFrame).
 *
 * Conditional compilation: the .o is only linked in MODE=debug.
 * No #ifdef ENABLE_METRICS inside the functions -- the whole file
 * is debug-only.
 *
 * NOTE on includes: the forced include in Makefile:37 brings in common.h
 * (and transitively metrics.h). We do NOT include "header/common.h" here
 * because the path breaks when located under backends/metrics/.
 *
 * KEEP IN SYNC:
 *   - cvars_stub.c::Metrics_CvarsInit   <- registers cvars of each bridge
 *   - backends/ram/metrics_ram.c        <- defines Bridge_RAM_PublishMetrics
 *   - Plan 2 cont.: backends/video/metrics_vram.c <- defines Bridge_VRAM_PublishMetrics
 *   - Any future metrics_*.c              <- must appear here AND in cvars_stub.c
 */

#include "metrics_common.h"

/* Distributed bridges that publish metrics.
 * Declared as weak so the debug binary links even when the
 * implementation does not exist yet. When a distributed bridge defines
 * the function, it overrides the weak one without conflict.
 */
__attribute__((weak)) void Bridge_RAM_PublishMetrics(void);   /* metrics_ram.c */
__attribute__((weak)) void Bridge_VRAM_PublishMetrics(void);  /* next */
/* __attribute__((weak)) void Bridge_Sound_PublishMetrics(void); */  /* future */
/* __attribute__((weak)) void Bridge_KOS_PublishMetrics(void); */    /* future */

void Metrics_DispatchAll(void) {
	if (Bridge_RAM_PublishMetrics)  Bridge_RAM_PublishMetrics();
	if (Bridge_VRAM_PublishMetrics) Bridge_VRAM_PublishMetrics();
	/* if (Bridge_Sound_PublishMetrics) Bridge_Sound_PublishMetrics(); */
	/* if (Bridge_KOS_PublishMetrics) Bridge_KOS_PublishMetrics(); */
}

