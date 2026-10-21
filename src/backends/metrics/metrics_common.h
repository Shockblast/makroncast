/*
 * Makroncast - metrics_common.h
 *
 * Runtime API of the metrics subsystem. Distributed bridges
 * (src/backends/<bridge>/metrics_*.c) include this header to
 * emit gauges, dispatch publishers, and register cvars.
 *
 * Difference from common/header/metrics.h:
 *   - metrics.h:        inline macros (Tier-1) used by 100+ callsites.
 *                       Display struct. Cvar pointers. Metrics_Enabled macro.
 *   - metrics_common.h: Runtime API (gauges, dispatch, cvars init) for bridges.
 *
 * In release (ENABLE_METRICS=0) the functions resolve to no-ops
 * to avoid link errors.
 */

#ifndef METRICS_COMMON_H
#define METRICS_COMMON_H

/* NOTE on includes:
 * - We do NOT include "header/common.h" or "header/metrics.h" directly:
 *   backends/ram/ compiles without the common prologue (header conflicts),
 *   so the bridge TUs that need engine services (Com_Printf,
 *   Cmd_AddCommand, ...) must include "common/header/common.h" explicitly.
 *   The old forced `-include` is gone from the Makefile; relying on
 *   transitive includes (e.g. via pvr_local.h, only present in PVR builds)
 *   breaks the other renderer targets (seen with metrics_pvr.c on GLdc).
 * - "metrics.h" IS included by name: WRAP_INC already has
 *   `-I$(MAKRONCAST_SRC)/common/header`, so it resolves from anywhere.
 */
#include "../../common/header/metrics.h"   /* for metric_display_t, ENABLE_METRICS, cvar_t */

/* === Emit a gauge (instantaneous value overwritten every frame) === */
#if ENABLE_METRICS
void Metrics_SetGauge(const char *name, double value);
#else
#define Metrics_SetGauge(name, value) ((void)0)
#endif

/* === Dispatcher: invoked from Metrics_EndFrame ===
 * Calls each registered Bridge_X_PublishMetrics(). Each distributed
 * bridge implements its own. Hardcoded list in metrics_dispatcher.c.
 */
#if ENABLE_METRICS
void Metrics_DispatchAll(void);
#else
#define Metrics_DispatchAll() ((void)0)
#endif

/* === Cvars: invoked from Metrics_Init ===
 * Registers the shared metrics cvars and delegates to each distributed
 * bridge (VRAM_CvarsInit, etc.) so it can register its own.
 */
#if ENABLE_METRICS
void Metrics_CvarsInit(void);
#else
#define Metrics_CvarsInit() ((void)0)
#endif

#endif /* METRICS_COMMON_H */
