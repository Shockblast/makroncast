/*
 * Makroncast - metrics_perfctr.c
 *
 * SH-4 hardware performance counters (KOS dc/perfctr.h) as metrics
 * counters. PRFC0 belongs to KOS's ns timer; PRFC1 is unused
 * internally and owned here. One counter counts ONE event at a
 * time, so the bridge rotates through the events that matter for
 * this engine every ~300 frames and accumulates per-mode deltas
 * into HW_* counters (frame value = last frame, total = lifetime,
 * via the AccumulateCount dual reading).
 *
 * Flycast may not emulate PMCR faithfully (zeros/garbage possible);
 * on real hardware these are exact. Debug-only TU (METRICS_OBJS_).
 */

#include "../../metrics/metrics_common.h"   /* Metrics_AccumulateCount, ENABLE_METRICS */

#if defined(PLATFORM_DC) && ENABLE_METRICS
#include <dc/perfctr.h>

typedef struct {
	perf_cntr_event_t mode;
	const char *counter_name;
} perfctr_mode_t;

static const perfctr_mode_t perfctr_modes[] = {
	{ PMCR_OPERAND_CACHE_MISS_MODE,             "HW_DCMiss" },
	{ PMCR_INSTRUCTION_CACHE_MISS_MODE,         "HW_ICMiss" },
	{ PMCR_PIPELINE_FREEZE_BY_DCACHE_MISS_MODE, "HW_FrzDC" },
	{ PMCR_PIPELINE_FREEZE_BY_ICACHE_MISS_MODE, "HW_FrzIC" },
	{ PMCR_FPU_INSTRUCTION_ISSUED_MODE,         "HW_FPU" },
	{ PMCR_BRANCH_TAKEN_MODE,                   "HW_BrTaken" },
};

#define PERFCTR_MODE_FRAMES 300

static int perfctr_idx;
static uint64_t perfctr_last;
static int perfctr_frames;
static qboolean perfctr_started;

static void
PerfCtr_SwitchMode(void)
{
	perfctr_idx = (perfctr_idx + 1) %
		(int)(sizeof(perfctr_modes) / sizeof(perfctr_modes[0]));
	perf_cntr_stop(PRFC1);
	perf_cntr_clear(PRFC1);
	perf_cntr_start(PRFC1, perfctr_modes[perfctr_idx].mode,
		PMCR_COUNT_CPU_CYCLES);
	perfctr_last = perf_cntr_count(PRFC1);
	perfctr_frames = 0;
}

void
PerfCtr_PublishMetrics(void)
{
	uint64_t now, delta;

	if (!perfctr_started)
	{
		perf_cntr_start(PRFC1, perfctr_modes[0].mode,
			PMCR_COUNT_CPU_CYCLES);
		perfctr_last = perf_cntr_count(PRFC1);
		perfctr_started = true;
		return;
	}

	now = perf_cntr_count(PRFC1);
	delta = now - perfctr_last;
	perfctr_last = now;

	if (delta)
	{
		Metrics_AccumulateCount(perfctr_modes[perfctr_idx].counter_name,
			delta);
	}

	if (++perfctr_frames >= PERFCTR_MODE_FRAMES)
		PerfCtr_SwitchMode();
}

#else /* !PLATFORM_DC or release: no-op stubs keep the dispatcher linkable */

void
PerfCtr_PublishMetrics(void)
{
}

#endif
