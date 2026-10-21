/*
 * Makroncast - metrics_pvr.c
 *
 * [Native Makroncast Module]
 *
 * PVR TA statistics publisher (debug-only). Feeds KOS's per-frame
 * hardware timings into the metrics subsystem so CPU submit vs TA
 * render time can be told apart empirically (fill-bound vs
 * vertex-bound) instead of by guessing.
 *
 * Source: pvr_get_stats() (dc/pvr/pvr_misc.h). All times describe the
 * last COMPLETED frame, so gauges lag one frame by design.
 *
 * Gauges (Metrics_SetGauge, visible in the mem overlay mode 6 "all"):
 *   PVR_RegMs     registration (CPU submit via SQs) in ms
 *   PVR_RndMs     render (TA+ISP) in ms
 *   PVR_FrameMs   ready-to-ready in ms
 *   PVR_Fps       KOS frame rate
 *   PVR_VtxBuf    TA vertex bytes used last frame
 *   PVR_VtxBufMax high-water vertex bytes since pvr_init
 *
 * NOTE: the mem overlay formats every gauge as MB/KB, so the ms gauges
 * read with the wrong unit letter there (2.5 "KB" = 2.5 ms). The
 * `pvr_stats` console command prints proper units to console+serial
 * (serial is the reliable channel: it never scrolls away).
 *
 * Compiled in MODE=debug; in release METRICS_OBJS_ is empty and the
 * dispatcher/cvars weak stubs keep the link clean. On non-PVR builds
 * the KOS calls compile out and both entry points are no-ops.
 */

#include "../../../backends/metrics/metrics_common.h"   /* Metrics_SetGauge, ENABLE_METRICS */
#include "../../../common/header/common.h"   /* Com_Printf, Cmd_AddCommand (no forced include; PVR builds got these via pvr_local.h) */

#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
#include "../pvr/pvr_local.h"   /* dc/pvr.h umbrella: pvr_get_stats */
#endif

#define PVR_NS_TO_MS(ns) ((double)(ns) / 1000000.0)

static void PVRStats_Print_f(void)
{
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
	pvr_stats_t st;

	if (pvr_get_stats(&st) < 0) {
		Com_Printf("pvr_stats: PVR not initialized\n");
		return;
	}
	Com_Printf("PVR TA: reg %.3f ms, rnd %.3f ms, frame %.3f ms (%.1f fps), "
		   "vtx %lu KB (max %lu KB), frames %lu\n",
		   PVR_NS_TO_MS(st.reg_last_time),
		   PVR_NS_TO_MS(st.rnd_last_time),
		   PVR_NS_TO_MS(st.frame_last_time),
		   (double)st.frame_rate,
		   (unsigned long)(st.vtx_buffer_used / 1024),
		   (unsigned long)(st.vtx_buffer_used_max / 1024),
		   (unsigned long)st.frame_count);
	Com_Printf("PVR 2D: %d quads, %d verts since last publish\n",
		   PVR_2DStatQuads(), PVR_2DStatVerts());
#else
	Com_Printf("pvr_stats: PVR renderer only\n");
#endif
}

void PVRStats_CvarsInit(void)
{
	if (!ENABLE_METRICS) return;
	Cmd_AddCommand("pvr_stats", PVRStats_Print_f);
}

void PVR_PublishMetrics(void)
{
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
	pvr_stats_t st;
	int quads, verts;

	if (!ENABLE_METRICS) return;

	/* 2D counters reset every frame even when not publishing, or the
	 * first enabled frame would report the whole session. */
	quads = PVR_2DStatQuads();
	verts = PVR_2DStatVerts();
	PVR_2DStatReset();

	/* Ungated (debug-only file): the serial dump needs these with the
	 * overlays off, and the overlays filter by mode anyway. */
	if (pvr_get_stats(&st) < 0)
		return;

	Metrics_SetGauge("PVR_RegMs",   PVR_NS_TO_MS(st.reg_last_time));
	Metrics_SetGauge("PVR_RndMs",   PVR_NS_TO_MS(st.rnd_last_time));
	Metrics_SetGauge("PVR_FrameMs", PVR_NS_TO_MS(st.frame_last_time));
	Metrics_SetGauge("PVR_Fps",     (double)st.frame_rate);
	Metrics_SetGauge("PVR_VtxBuf",  (double)st.vtx_buffer_used);
	Metrics_SetGauge("PVR_VtxBufMax", (double)st.vtx_buffer_used_max);

	/* 2D submit volume for this frame (diagnostic counters). */
	Metrics_SetGauge("PVR_2DQuads", (double)quads);
	Metrics_SetGauge("PVR_2DVerts", (double)verts);
#endif
}
