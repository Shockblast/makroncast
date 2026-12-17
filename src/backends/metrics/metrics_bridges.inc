/*
 * Single registration point for metrics bridges (Phase 4).
 *
 * Included by cvars_stub.c (cvars/commands init) and metrics_dispatcher.c
 * (per-frame publishers). To add a bridge, add it here and implement the
 * referenced functions in its metrics_*.c.
 */
#define METRIC_BRIDGE_CVARS(X) \
	X(MEM, MEM_CvarsInit) \
	X(VRAM, VRAM_CvarsInit) \
	X(PVRSTATS, PVRStats_CvarsInit) \
	X(MLOAD, MLOAD_CvarsInit)

#define METRIC_BRIDGE_PUBLISH(X) \
	X(MEM, MEM_PublishMetrics) \
	X(VRAM, VRAM_PublishMetrics) \
	X(PVRSTATS, PVR_PublishMetrics) \
	X(PERFCTR, PerfCtr_PublishMetrics)
