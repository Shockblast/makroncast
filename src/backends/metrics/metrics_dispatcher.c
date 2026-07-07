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
 *   - backends/video/metrics_vram.c     <- event-driven, no Bridge_VRAM_PublishMetrics
 *   - Any future metrics_*.c              <- must appear here AND in cvars_stub.c
 */

#include "metrics_common.h"

/* Distributed bridges that publish metrics per-frame.
 * Declared as weak so the debug binary links even when the
 * implementation does not exist yet. When a distributed bridge defines
 * the function, it overrides the weak one without conflict.
 *
 * NOTE: as of PLAN_VRAM_TRACKING, the VRAM bridge is event-driven
 * (publishes via PushAllGauges() from Account/Disaccount/etc.) and does
 * NOT need a per-frame publisher. The Bridge_VRAM_PublishMetrics weak
 * stub that Plan 1 left in place was removed by PLAN_VRAM_TRACKING
 * as a retroactive cleanup (no legacy code).
 */
__attribute__((weak)) void Bridge_RAM_PublishMetrics(void);   /* metrics_ram.c */
/* __attribute__((weak)) void Bridge_Sound_PublishMetrics(void); */  /* future */
/* __attribute__((weak)) void Bridge_KOS_PublishMetrics(void); */    /* future */

void Metrics_DispatchAll(void) {
	if (Bridge_RAM_PublishMetrics)  Bridge_RAM_PublishMetrics();
	/* if (Bridge_Sound_PublishMetrics) Bridge_Sound_PublishMetrics(); */
	/* if (Bridge_KOS_PublishMetrics) Bridge_KOS_PublishMetrics(); */
}

