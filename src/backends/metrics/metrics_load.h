/*
 * Makroncast - metrics_load.h
 *
 * TEMPORAL Fase 0b (see IA/PLAN-sh4der-pvr.md): per-asset load timing
 * (textures / models / sounds / refresh registration) with a min/avg/max
 * report and an SD export for real hardware (no console, no dcload there).
 *
 * Window: MLOAD_Reset at the two precache sites (before CL_RegisterSounds,
 * so SND rows survive) .. MLOAD_FinishMap in R_EndRegistration.
 *
 * Deactivation, not deletion: this TU only links in MODE=debug
 * (METRICS_OBJS_ in objs_common.mk). In release every call below
 * compiles to a no-op.
 *
 * Runtime gate: MLOAD recording is independent of cl_metrics_profiling
 * (load reports are useful without per-frame profiling). The MLOAD-COUNTER
 * summary reads metrics registry counters, which do require
 * cl_metrics_profiling=1.
 */
#ifndef METRICS_LOAD_H
#define METRICS_LOAD_H

#include "../../common/header/metrics.h"   /* ENABLE_METRICS */

typedef enum {
	MLOAD_TEX = 0,    /* one R_FindImage real load (cache hits excluded) */
	MLOAD_MODEL = 1,  /* one Mod_ForName registration load (skins nest as TEX) */
	MLOAD_SND = 2,    /* one S_LoadSound in S_EndRegistration (fresh loads only) */
	MLOAD_MCB = 3,    /* one MCBSP render-section convert (world-internal split) */
	MLOAD_LM = 4,     /* lightmap bake+seal for the world (world-internal split) */
	MLOAD_MAP = 5,    /* whole RegisterSounds..R_EndRegistration window */
	MLOAD_PHASE = 6,  /* sub-phase aggregate (endreg purge, sky probes) */
	MLOAD_KINDS = 7
} mload_kind_t;

#if ENABLE_METRICS
void MLOAD_Record(int kind, const char *name, unsigned bytes, unsigned ms);
void MLOAD_Reset(const char *map);
void MLOAD_FinishMap(void);
void MLOAD_Report(void);      /* full table to console/serial */
void MLOAD_SaveSD(void);      /* stream full table to SD MKLOAD (+ console mirror) */
void MLOAD_CvarsInit(void);   /* loadreport / loadreport_save */
#else
#define MLOAD_Record(kind, name, bytes, ms) ((void)0)
#define MLOAD_Reset(map) ((void)0)
#define MLOAD_FinishMap() ((void)0)
#define MLOAD_Report() ((void)0)
#define MLOAD_SaveSD() ((void)0)
#define MLOAD_CvarsInit() ((void)0)
#endif

#endif /* METRICS_LOAD_H */
