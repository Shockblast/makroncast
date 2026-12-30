/*
 * Makroncast - metrics_pvr.c
 *
 * PVR TA statistics publisher (debug-only). Feeds KOS's per-frame
 * hardware timings into the metrics subsystem so CPU submit vs TA
 * render time can be told apart (fill-bound vs vertex-bound).
 *
 * Source: pvr_get_stats() (dc/pvr/pvr_misc.h). All times describe the
 * last COMPLETED frame, so gauges lag one frame by design.
 *
 * Gauges: PVR_RegMs, PVR_RndMs, PVR_FrameMs, PVR_Fps, PVR_VtxBuf,
 * PVR_VtxBufMax, PVR_FrameMsMax, PVR_FpsMin. Units are carried in the
 * metric metadata. `pvr_stats` prints them to console+serial.
 *
 * Compiled in MODE=debug; on non-PVR builds the entry points are no-ops.
 */

#include "../../../backends/metrics/metrics_common.h"   /* Metrics_SetGauge, ENABLE_METRICS */
#include "../../../common/header/common.h"   /* Com_Printf, Cmd_AddCommand (no forced include; PVR builds got these via pvr_local.h) */
#include "metrics_pvr.h"

#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
#include "../pvr/pvr_local.h"   /* dc/pvr.h umbrella: pvr_get_stats */
size_t PVR_VramTrackedBytes(void) __attribute__((weak));
int PVR_VramAllocCount(void) __attribute__((weak));
int PVR_VramAllocPeak(void) __attribute__((weak));
int PVR_AliasGlowPeak(void) __attribute__((weak));
#endif

#define PVR_NS_TO_MS(ns) ((double)(ns) / 1000000.0)

void
Metrics_PVRFrzEmit(void (*emit)(const char *line))
{
	char line[192];

	if (!emit)
	{
		return;
	}
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
	{
		pvr_stats_t st;
		float regms;
		float rndms;
		float framems;
		unsigned long availkb;
		char line2[128];

		if (pvr_get_stats(&st) == 0)
		{
			regms = (float)st.reg_last_time / 1000000.0f;
			rndms = (float)st.rnd_last_time / 1000000.0f;
			framems = (float)st.frame_last_time / 1000000.0f;
			Com_sprintf(line, sizeof(line),
				"FRZ-PVR reg=%.3fms rnd=%.3fms frame=%.3fms fps=%.1f "
				"vtx=%luKB max=%luKB frames=%lu",
				regms, rndms, framems, (double)st.frame_rate,
				(unsigned long)(st.vtx_buffer_used / 1024),
				(unsigned long)(st.vtx_buffer_used_max / 1024),
				(unsigned long)st.frame_count);
			emit(line);
			availkb = (unsigned long)(pvr_mem_available() / 1024);
			if (PVR_VramTrackedBytes)
				Com_sprintf(line2, sizeof(line2),
					" avail=%luKB tracked=%luKB\n", availkb,
					(unsigned long)(PVR_VramTrackedBytes() / 1024));
			else
				Com_sprintf(line2, sizeof(line2),
					" avail=%luKB tracked=?\n", availkb);
			emit(line2);
			if (PVR_VramAllocCount && PVR_VramAllocPeak && PVR_AliasGlowPeak)
			{
				Com_sprintf(line2, sizeof(line2),
					" allocs=%d (peak %d) glowpeak=%d\n",
					PVR_VramAllocCount(), PVR_VramAllocPeak(),
					PVR_AliasGlowPeak());
				emit(line2);
			}
		}
		else
		{
			Com_sprintf(line, sizeof(line), "FRZ-PVR (no stats)\n");
			emit(line);
		}
	}
#elif defined(PLATFORM_DC)
	Com_sprintf(line, sizeof(line), "FRZ-PVR (no stats)\n");
	emit(line);
#else
	Com_sprintf(line, sizeof(line), "FRZ-PVR (PC: sin TA)\n");
	emit(line);
#endif
}

static void PVRTestTri_f(void);
static void PVRTaReg_f(void);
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
	/* Vblank count advances with the vblank IRQ even when the TA does not
	 * complete; frames only advance on pageflip (render complete).
	 * vbl corriendo + frames parado = DONE de la TA perdidos (fallo TA o
	 * IRQ ASIC); vbl parado tambien = entrega global de IRQ rota. mask es
	 * el bitmask de listas habilitadas en pvr_init (OP|TR|PT = 0x15).
	 * ta_ready es pvr_check_ready(): 0 = TA libre ahora mismo (el registro
	 * completo), <0 = ocupada. wait_ready con timeout + ta libre aqui =
	 * el atasco esta en render/pageflip, no en registro. */
	Com_Printf("PVR IRQ: vbl %lu, frames %lu, listmask 0x%lx, ta_ready %d\n",
		   (unsigned long)st.vbl_count,
		   (unsigned long)st.frame_count,
		   (unsigned long)st.enabled_list_mask,
		   pvr_check_ready());
	Com_Printf("PVR 2D: %d quads, %d verts since last publish\n",
		   PVR_2DStatQuads(), PVR_2DStatVerts());
	Com_Printf("PVR VRAM allocs: slots %d (peak %d, cap 4096), "
		   "glow queue peak %d/frame (cap 256)\n",
		   PVR_VramAllocCount(), PVR_VramAllocPeak(), PVR_AliasGlowPeak());
#else
	Com_Printf("pvr_stats: PVR renderer only\n");
#endif
}

void PVRStats_CvarsInit(void)
{
	if (!ENABLE_METRICS) return;
	Cmd_AddCommand("pvr_stats", PVRStats_Print_f);
	Cmd_AddCommand("pvr_testtri", PVRTestTri_f);
	Cmd_AddCommand("pvr_tareg", PVRTaReg_f);
}

/* TA register probe: dumps the Tile Accelerator input
 * pointers. Run it, wait a few frames, run it again:
 *   VERTBUF_POS frozen at START  : the TA ingests nothing (input path dead
 *     -- SQ mapping / TA_INIT / sync). Headers+verts vanish.
 *   VERTBUF_POS advancing, no DONE: the TA ingests but never completes a
 *     list (open strip / misparse swallowing EOLs). Data poison.
 * OPB_POS shows object-buffer pressure (overflow without the IRQ would
 * also wedge silently). */
static void PVRTaReg_f(void)
{
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
	uint32_t vb_start, vb_pos, vb_end;
	uint32_t opb_start, opb_pos, opb_end, opb_init;

	vb_start = PVR_GET(PVR_TA_VERTBUF_START);
	vb_pos = PVR_GET(PVR_TA_VERTBUF_POS);
	vb_end = PVR_GET(PVR_TA_VERTBUF_END);
	opb_start = PVR_GET(PVR_TA_OPB_START);
	opb_pos = PVR_GET(PVR_TA_OPB_POS);
	opb_end = PVR_GET(PVR_TA_OPB_END);
	opb_init = PVR_GET(PVR_TA_OPB_INIT);

	Com_Printf("PVR TA regs: VERTBUF start=0x%08lx pos=0x%08lx end=0x%08lx (+%lu KB)\n",
		(unsigned long)vb_start, (unsigned long)vb_pos,
		(unsigned long)vb_end,
		(unsigned long)((vb_pos - vb_start) / 1024));
	Com_Printf("PVR TA regs: OPB start=0x%08lx pos=0x%08lx end=0x%08lx init=0x%08lx\n",
		(unsigned long)opb_start, (unsigned long)opb_pos,
		(unsigned long)opb_end, (unsigned long)opb_init);
#endif
}

/* Minimal-scene probe: submits a standalone scene with
 * a single KNOWN-GOOD triangle (OP, untextured, EOL-terminated -- the same
 * shape as KOS's pvrmark) OUTSIDE the main frame, then the user re-reads
 * pvr_stats. Commands run between frames, never inside SCR_UpdateScreen's
 * scene, so this interleaves cleanly.
 *
 *   pvr_testtri        clean triangle. frames 1->2+ : the TA completes good
 *                      data (infra alive, our frame data is the poison).
 *                      frames stuck : infra wedged (buffers/config/IRQ).
 *   pvr_testtri empty  poison probe: OP header with ZERO verts (what an
 *                      all-spaces R_DrawStringRow emits). If frames freeze
 *                      after this (reboot first), empty strips wedge the TA.
 *                      Deliberately wedges: reboot after running it.
 *   pvr_emptyscene     recovery probe: standalone scene with NO lists at all
 *                      (KOS auto-fills blanks). frames advance : the TA still
 *                      completes clean streams (wedge is data-dependent and
 *                      recoverable -- bisect which submit poisons). frames
 *                      stuck : permanent wedge (init/config/state); try
 *                      single-buffer / strip_len 2 next. */
static void PVRTestTri_f(void)
{
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
	pvr_poly_hdr_t hdr;
	pvr_poly_cxt_t cxt;
	pvr_vertex_t v;
	pvr_stats_t st;
	float xs[3];
	float ys[3];
	int empty;
	int nosubmit;
	int i;

	empty = (Cmd_Argc() > 1 && !strcmp(Cmd_Argv(1), "empty"));
	nosubmit = (Cmd_Argc() > 1 && !strcmp(Cmd_Argv(1), "nosubmit"));

	if (pvr_get_stats(&st) < 0) {
		Com_Printf("pvr_testtri: PVR not initialized\n");
		return;
	}
	Com_Printf("pvr_testtri: before frames=%lu vbl=%lu ta_ready=%d mode=%s\n",
		(unsigned long)st.frame_count, (unsigned long)st.vbl_count,
		pvr_check_ready(), empty ? "empty-strip" : (nosubmit ? "nosubmit" : "clean"));

	pvr_wait_ready();
	pvr_scene_begin();
	if (!nosubmit) {
		if (pvr_list_begin(PVR_LIST_OP_POLY) < 0) {
			Com_Printf("pvr_testtri: list_begin failed\n");
			pvr_scene_finish();
			return;
		}
		pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
		pvr_poly_compile(&hdr, &cxt);
		pvr_prim(&hdr, sizeof(hdr));

		if (!empty) {
			xs[0] = 320.0f; ys[0] = 80.0f;
			xs[1] = 560.0f; ys[1] = 400.0f;
			xs[2] = 80.0f; ys[2] = 400.0f;
			for (i = 0; i < 3; i++) {
				v.flags = (i == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
				v.x = xs[i];
				v.y = ys[i];
				v.z = 10.0f;
				v.u = 0.0f;
				v.v = 0.0f;
				v.argb = 0xffff0000;
				v.oargb = 0;
				pvr_prim(&v, sizeof(v));
			}
		}

		pvr_list_finish();
	}
	pvr_scene_finish();
	Com_Printf("pvr_testtri: submitted, re-run pvr_stats in ~2s\n");
#endif
}

void PVR_PublishMetrics(void)
{
#if defined(PLATFORM_DC) && defined(RENDERER_PVR)
	pvr_stats_t st;
	/* Session peak frame time: the instantaneous PVR_Fps is useless
	 * if the dump happens after the dip passed; the peak survives
	 * until the next dump session reads it. */
	static uint64_t frame_peak_ns;

	if (!ENABLE_METRICS) return;

	/* Keep the 2D submit counters fresh for pvr_stats. */
	PVR_2DStatReset();

	/* Ungated (debug-only file): the serial dump needs these with the
	 * overlays off, and the overlays filter by mode anyway. */
	if (pvr_get_stats(&st) < 0)
		return;

	Metrics_SetGauge("PVR_RegMs",   PVR_NS_TO_MS(st.reg_last_time));
	Metrics_SetGauge("PVR_RndMs",   PVR_NS_TO_MS(st.rnd_last_time));
	Metrics_SetGauge("PVR_FrameMs", PVR_NS_TO_MS(st.frame_last_time));
	Metrics_SetGauge("PVR_Fps",     (double)st.frame_rate);

	/* Clamp: frame_last_time is garbage-huge across load screens
	 * (no completed frames for seconds) and would pin the peak
	 * forever. 250 ms ceiling is far above any real gameplay dip. */
	if (st.frame_last_time > frame_peak_ns &&
	    st.frame_last_time < 250000000ULL)
		frame_peak_ns = st.frame_last_time;
	Metrics_SetGauge("PVR_FrameMsMax", PVR_NS_TO_MS(frame_peak_ns));
	Metrics_SetGauge("PVR_FpsMin",
		frame_peak_ns ? 1000000000.0 / (double)frame_peak_ns : 0.0);
	Metrics_SetGauge("PVR_VtxBuf",  (double)st.vtx_buffer_used);
	Metrics_SetGauge("PVR_VtxBufMax", (double)st.vtx_buffer_used_max);

	Metrics_SetGauge("PVR_ErrISP", (double)PVR_ErrCount(16));
	Metrics_SetGauge("PVR_ErrTotal",
		(double)(PVR_ErrCount(1) + PVR_ErrCount(2) + PVR_ErrCount(4) +
			PVR_ErrCount(8) + PVR_ErrCount(16)));
#endif
}
