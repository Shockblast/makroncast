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
 * KEEP IN SYNC:
 *   - cvars_stub.c::Metrics_CvarsInit   <- registers cvars of each bridge
 *   - backends/ram/metrics_ram.c        <- defines MEM_PublishMetrics
 *   - backends/video/metrics_vram.c     <- event-driven, no VRAM_PublishMetrics
 *   - backends/video/display/metrics_pvr.c <- defines PVR_PublishMetrics
 *   - Any future metrics_*.c              <- must appear here AND in cvars_stub.c
 */

#include "../../common/header/common.h"
#include "metrics_common.h"

/* Distributed bridges that publish metrics per-frame.
 * Declared as weak so the debug binary links even when the
 * implementation does not exist yet. When a distributed bridge defines
 * the function, it overrides the weak one without conflict.
 *
 * NOTE: as of PLAN_VRAM_TRACKING, the VRAM bridge is event-driven
 * (publishes via PushAllGauges() from Account/Disaccount/etc.) and does
 * NOT need a per-frame publisher. The VRAM_PublishMetrics weak
 * stub that Plan 1 left in place was removed by PLAN_VRAM_TRACKING
 * as a retroactive cleanup (no legacy code).
 */
__attribute__((weak)) void MEM_PublishMetrics(void);   /* metrics_ram.c */
__attribute__((weak)) void PVR_PublishMetrics(void);   /* display/metrics_pvr.c (PVR TA stats) */
__attribute__((weak)) void PerfCtr_PublishMetrics(void); /* display/metrics_perfctr.c (SH4 PMCR) */
/* __attribute__((weak)) void SNDMetrics_PublishMetrics(void); */  /* future */
/* __attribute__((weak)) void Bridge_KOS_PublishMetrics(void); */    /* future */

void Metrics_DispatchAll(void) {
	if (MEM_PublishMetrics)  MEM_PublishMetrics();
	if (PVR_PublishMetrics)  PVR_PublishMetrics();
	if (PerfCtr_PublishMetrics) PerfCtr_PublishMetrics();
	/* if (SNDMetrics_PublishMetrics) SNDMetrics_PublishMetrics(); */
	/* if (Bridge_KOS_PublishMetrics) Bridge_KOS_PublishMetrics(); */
}

