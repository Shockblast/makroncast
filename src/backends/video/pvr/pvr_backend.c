/*
 * Makroncast - pvr_backend.c
 *
 * Owns the PVR init and the per-frame scene structure, replacing GLdc's init
 * and the SDL_GL swap. See pvr_local.h for the big picture.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR
#include <dc/asic.h>

int     pvr_frame_list = PVR_LIST_NONE;
float   pvr_depth_bias = 0.0f;   /* added to submitted 1/w (view weapon) */

#if ENABLE_METRICS
__attribute__((weak)) void FrzReport_AutoHook(void);
__attribute__((weak)) void FrzReport_Flush(void);
#endif

static unsigned pvr_lists_done;  /* bitmask of lists already finished */
static qboolean pvr_inited;
static float    pvr_clear[3] = { 0.0f, 0.0f, 0.0f };
#if ENABLE_METRICS
static qboolean frz_dumped;
static unsigned long frz_last_frame;
static qboolean frz_have_last;
static int frz_stall_n;
#endif
/* Per-frame stats cache: fetched once in PVR_BeginFrame (stall
 * detector) and reused by PVR_TAHot, which is called per entity/flare
 * pass -- pvr_get_stats per call was pure waste. Stats describe the
 * last completed frame (1-frame lag, already the design). */
static pvr_stats_t pvr_frame_stats;
static qboolean pvr_frame_stats_valid;
static qboolean pvr_scene_open;

/* TA error IRQs (experiment 1): KOS only hooks ISP_OUTOFMEM / STRIP_HALT /
 * OPB_OUTOFMEM / TA_INPUT_ERR / TA_INPUT_OVERFLOW under PVR_RENDER_DBG, so on
 * a stock KOS a faulted TA dies silently (ta_busy stuck, every wait_ready
 * times out at ~100 ms). Hook them unconditionally; the handler only sets
 * bits (IRQ context), the report runs deferred in PVR_BeginFrame. */
static volatile unsigned pvr_err_mask;
static unsigned pvr_err_counts[5];   /* per fault bit, by bit position */

/* Occurrence count for one fault bit (1/2/4/8/16), for metrics dumps. */
unsigned
PVR_ErrCount(unsigned bitmask)
{
	int b = 0;

	while (b < 5 && !(bitmask & (1u << b)))
		b++;
	if (b >= 5)
		return 0;
	return pvr_err_counts[b];
}

static void PVR_ErrHook(uint32_t code, void *data)
{
	(void)data;

	if (code == ASIC_EVT_PVR_STRIP_HALT)
		pvr_err_mask |= 1u;
	else if (code == ASIC_EVT_PVR_TA_INPUT_ERR)
		pvr_err_mask |= 2u;
	else if (code == ASIC_EVT_PVR_TA_INPUT_OVERFLOW)
		pvr_err_mask |= 4u;
	else if (code == ASIC_EVT_PVR_OPB_OUTOFMEM)
		pvr_err_mask |= 8u;
	else if (code == ASIC_EVT_PVR_ISP_OUTOFMEM)
		pvr_err_mask |= 16u;
}

static void PVR_HookTAErrors(void)
{
	pvr_err_mask = 0;
	asic_evt_set_handler(ASIC_EVT_PVR_STRIP_HALT, PVR_ErrHook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_STRIP_HALT, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_TA_INPUT_ERR, PVR_ErrHook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_TA_INPUT_ERR, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_TA_INPUT_OVERFLOW, PVR_ErrHook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_TA_INPUT_OVERFLOW, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_OPB_OUTOFMEM, PVR_ErrHook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_OPB_OUTOFMEM, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_ISP_OUTOFMEM, PVR_ErrHook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_ISP_OUTOFMEM, ASIC_IRQ_DEFAULT);
}

#define FRZ_STALL_FRAMES 30

/* PVR TA config (validated by QuakeSpasm-DC / GLdc): small 8-word OPBs, 1 MB
 * TA vertex buffer (doubled by KOS's 2 TA buffers), store queues
 * (dma_enabled = 0), hardware autosort for the TR list, 2 OPB-overflow sets so
 * heavy scenes don't flicker at tile boundaries. 640 KB matched GLdc
 * (PVR_VERTEX_BUF_SIZE 2560*256) but bench_enemies pegged vtx/max at 640 KB
 * (26 entities, 6409 prims/34k idx ~= 1 MB); VRAM had ~3.3 MB free, so 1 MB
 * leaves ~2.5 MB for textures.
 *
 * NOTE: start from pvr_default_params at init (not a static initializer) so
 * a future KOS field with a nonzero recommended value is picked up
 * automatically -- a static initializer would silently zero-fill it.
 * Overrides below stay designated-by-assignment per field for the same
 * reason positional init is avoided. */
static pvr_init_params_t pvr_params;

void PVR_Backend_Init(void)
{
	int dm;

	if (pvr_inited)
		return;

	switch (vid_check_cable()) {
	case CT_VGA:
		dm = DM_640x480_VGA;
		break;
	case CT_RGB:
	case CT_COMPOSITE:
	default:
		dm = DM_640x480;
		break;
	}
	vid_init(dm, PM_RGB565);

	pvr_params = pvr_default_params;
	/* OPB sizing (measured on HW metrics dumps, base1 heavy views):
	   8-word bins + 2 overflow sets (~57.6 KB) fired ISP_OUTOFMEM
	   repeatedly (up to 887 events, overflow peak 45.9 KB = 80%).
	   16-word bins + 4 sets cut overflow usage ~3x at the same view
	   (29.6 KB -> 19.5 KB peak) and the event rate ~8x, but 32-word
	   bins gave no further visual improvement (tile-square artifacts
	   in motion persisted unchanged at 16 and 32), so the events are
	   per-tile overflow notifications, not the artifact cause; 16 is
	   the measured sweet spot. VRAM sits at ~25% used. */
	pvr_params.opb_sizes[0] = PVR_BINSIZE_16;	/* OP */
	pvr_params.opb_sizes[1] = PVR_BINSIZE_0;	/* OP-mod */
	pvr_params.opb_sizes[2] = PVR_BINSIZE_16;	/* TR */
	pvr_params.opb_sizes[3] = PVR_BINSIZE_0;	/* TR-mod */
	pvr_params.opb_sizes[4] = PVR_BINSIZE_16;	/* PT */
	pvr_params.vertex_buf_size = PVR_VERTBUF_W * PVR_VERTBUF_H;	/* 1 MB VRAM */
	pvr_params.dma_enabled = 0;		/* store queues, no vertex DMA */
	pvr_params.fsaa_enabled = 0;
	pvr_params.autosort_disabled = 0;	/* 0 = PVR autosorts translucents */
	pvr_params.opb_overflow_count = 4;
	pvr_params.vbuf_doublebuf_disabled = 0;	/* keep vertex double-buffering */

	if (pvr_init(&pvr_params) < 0)
		Sys_Error("PVR_Backend_Init: pvr_init failed");

	pvr_set_bg_color(pvr_clear[0], pvr_clear[1], pvr_clear[2]);
	PVR_PaletteInit();
	PVR_TexAlloc_Init();
	PVR_LM_PrewarmScratch();   /* cached load scratch while zone is empty */
	PVR_HookTAErrors();
	Com_Printf("PVR backend: TA-error hooks installed (diag experiment 1)\n");
	pvr_inited = true;

	Com_Printf("PVR backend: VRAM avail=%zu (%zu bytes vertex/frames)\n",
		   pvr_mem_available(), PVR_VERTBUF_W * PVR_VERTBUF_H * 2 + 2 * PVR_FB_W * PVR_FB_H * PVR_FB_BPP);
	Com_Printf("PVR backend: cfg bufmode=%s strip=%d vbuf=%luKB opb=%d,%d,%d overflow=%d diaground=%d (diag experiment 1)\n",
		   pvr_params.vbuf_doublebuf_disabled ? "single" : "double",
		   (int)PVR_STRIP_LEN_6,
		   (unsigned long)pvr_params.vertex_buf_size / 1024,
		   pvr_params.opb_sizes[0], pvr_params.opb_sizes[2],
		   pvr_params.opb_sizes[4], pvr_params.opb_overflow_count,
		   PVR_DIAG_ROUND);
}

void PVR_Backend_Shutdown(void)
{
	if (!pvr_inited)
		return;
	PVR_TexAlloc_Shutdown();
	pvr_shutdown();
	pvr_inited = false;
}

void PVR_SetClearColor(float r, float g, float b)
{
	pvr_clear[0] = r; pvr_clear[1] = g; pvr_clear[2] = b;
	if (pvr_inited)
		pvr_set_bg_color(r, g, b);
}

/*--------------------------------------------------------------------------
 * PVR_DrawTestTriangle -- pipeline smoke test
 *
 * One untextured Gouraud triangle in the OP list. Proves init + scene + list +
 * header + first pvr_dr fire before any real geometry is ported. Call between
 * PVR_BeginFrame and PVR_EndFrame.
 *------------------------------------------------------------------------*/
void PVR_DrawTestTriangle(void)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	pvr_vertex_t *vp;

	PVR_ListBegin(PVR_LIST_OP_POLY);

	pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
	pvr_poly_compile(&hdr, &cxt);
	pvr_prim(&hdr, sizeof(hdr));

	vp = pvr_dr_target(NULL);
	vp->flags = PVR_CMD_VERTEX;     vp->x = 320; vp->y =  80; vp->z = PVR_2D_Z;
	vp->argb  = PVR_PACK_TEST_RED;         pvr_dr_commit(vp);

	vp = pvr_dr_target(NULL);
	vp->flags = PVR_CMD_VERTEX;     vp->x = 560; vp->y = 400; vp->z = PVR_2D_Z;
	vp->argb  = PVR_PACK_TEST_GREEN;         pvr_dr_commit(vp);

	vp = pvr_dr_target(NULL);
	vp->flags = PVR_CMD_VERTEX_EOL; vp->x =  80; vp->y = 400; vp->z = PVR_2D_Z;
	vp->argb  = PVR_PACK_TEST_BLUE;         pvr_dr_commit(vp);
}

/*--------------------------------------------------------------------------
 * Frame lifecycle: one scene per frame; lists open lazily in HW order.
 *------------------------------------------------------------------------*/
void PVR_BeginFrame(void)
{
	int wr;
	static int fpscr_bad_frames = 0;

	/* Own timer: this is passive TA/ISP backpressure (genwait on ta_busy
	 * until the previous scene's render can start), not CPU work. Keeping
	 * it out of R_BeginFrame's bucket makes the dump read as CPU submit
	 * (R_RenderFrame ≈ PVR_RegMs) vs raster wait (this) vs render (RndMs). */
	Metrics_Begin("PVR_WaitReady");
	wr = pvr_wait_ready();
	Metrics_End();   /* PVR_WaitReady */
	pvr_frame_stats_valid = (wr >= 0 &&
		pvr_get_stats(&pvr_frame_stats) == 0);
#if ENABLE_METRICS
	if (wr < 0) {
		if (!frz_dumped) {
			frz_dumped = true;
			Com_Printf("PVR_BeginFrame: pvr_wait_ready timeout (TA hung?)\n");
			if (FrzReport_AutoHook)
				FrzReport_AutoHook();
		}
		frz_have_last = false;
		frz_stall_n = 0;
	} else if (!frz_dumped) {
		/* Render-stall detector: the TA still accepts scenes (wait_ready
		 * ok) but the ISP/TSP never completes -> frame_count stalls,
		 * the screen stays frozen while the game runs slow. The TA
		 * timeout hook never fires in that case. */
		if (pvr_frame_stats_valid) {
			if (!frz_have_last) {
				frz_last_frame = pvr_frame_stats.frame_count;
				frz_have_last = true;
				frz_stall_n = 0;
			} else if (pvr_frame_stats.frame_count == frz_last_frame) {
				frz_stall_n++;
				if (frz_stall_n >= FRZ_STALL_FRAMES) {
					frz_dumped = true;
					Com_Printf("PVR_BeginFrame: render stall (%d frames without completing)\n",
						frz_stall_n);
					if (FrzReport_AutoHook)
						FrzReport_AutoHook();
				}
			} else {
				frz_last_frame = pvr_frame_stats.frame_count;
				frz_stall_n = 0;
			}
		}
	} else {
		/* Already dumped for this stall: only re-arm on progress. */
		if (pvr_frame_stats_valid && frz_have_last &&
		    pvr_frame_stats.frame_count != frz_last_frame) {
			frz_dumped = false;
			frz_last_frame = pvr_frame_stats.frame_count;
			frz_stall_n = 0;
		} else if (pvr_frame_stats_valid && !frz_have_last) {
			frz_last_frame = pvr_frame_stats.frame_count;
			frz_have_last = true;
			frz_stall_n = 0;
		}
	}
#else
	if (wr < 0) {
		static qboolean wait_timed_out;
		if (!wait_timed_out) {
			wait_timed_out = true;
			Com_Printf("PVR_BeginFrame: pvr_wait_ready timeout (TA hung?)\n");
		}
	}
#endif
	/* Deferred TA-fault report (see PVR_ErrHook): count silently,
	 * print only the first occurrence. Console/serial output on DC
	 * costs milliseconds per line -- a per-shot fault (ISP_OOM on
	 * every muzzle flash) must not hitch gameplay to inform about
	 * itself. Counts are published as PVR_Err* gauges for dumps. */
	if (pvr_err_mask) {
		static qboolean err_printed;
		int b;

		for (b = 0; b < 5; b++)
		{
			if (pvr_err_mask & (1u << b))
				pvr_err_counts[b]++;
		}
		pvr_err_mask = 0;

		if (!err_printed)
		{
			err_printed = true;
			Com_Printf("PVR-ERR TA fault reported (counts in metrics dump)\n");
		}
	}
	/* Defensive: a second BeginFrame without EndFrame (stereo path in
	 * shared cl_screen) would append to the open TA stream. Finish the
	 * previous scene first so the stream is never spliced. */
	if (pvr_scene_open)
		PVR_EndFrame();
	pvr_scene_begin();
	pvr_scene_open = true;
	pvr_frame_list = PVR_LIST_NONE;
	pvr_lists_done = 0;
	pvr_depth_bias = 0.0f;

	/* The TA forgets all poly headers on scene_begin: drop any cached
	 * header or the first draw of the frame would reuse a stale one. */
	PVR_ResetState();

	/* FPU state: FTRV/XMTRX (and all FP math) require FPSCR.PR=0, but the
	 * compiler doesn't know it -- a stray double op can leave PR=1 dirty
	 * and the next FTRV is undefined (Flycast warns, real HW hangs the
	 * TA). Re-assert PR=0 instead of only warning. (Com_Printf already
	 * echoes to serial via Sys_ConsoleOutput, so never add a second
	 * Sys_DebugPrintf for the same line.) */

	if (__builtin_sh_get_fpscr() & (1u << PVR_FPSCR_PR_BIT)) {
		extern void CPU_SetupFPU(void);
		CPU_SetupFPU();
		if (++fpscr_bad_frames == 1)
			Com_Printf("PVR_BeginFrame: FPSCR.PR=1 detected, re-asserted PR=0 (double math in a render path?)\n");
	}

}

/* TA budget guard: true when the last completed frame used >= 80% of the
 * vertex buffer (pvr_get_stats lags one frame by design, which is fine as
 * a same-viewpoint predictor). Hysteresis: engages at 80%, releases below
 * 60%, so borderline scenes don't flicker the gated passes on/off every
 * frame. Pure eye candy (glow/flares/lens) checks this; world/entities/
 * particles never skip. Keeps the fanstrip + skin-sort fast paths
 * untouched. */
qboolean
PVR_TAHot(void)
{
	pvr_stats_t st;
	size_t budget;
	size_t used;
	static qboolean hot = false;

	if (!pvr_inited)
		return false;
	if (pvr_frame_stats_valid)
	{
		used = (size_t)pvr_frame_stats.vtx_buffer_used;
	}
	else if (pvr_get_stats(&st) == 0)
	{
		used = (size_t)st.vtx_buffer_used;
	}
	else
	{
		return hot;
	}
	budget = (size_t)pvr_params.vertex_buf_size;
	if (budget == 0)
		return hot;
	if (!hot && used >= budget - budget / 5)
		hot = true;
	else if (hot && used < budget * 3 / 5)
		hot = false;
	return hot;
}

/* Entity-glow gate: r_glow on/off plus the reactive TA guard.
 * The count gate over *glowing* entities lives at the alias-flush site
 * (it owns s_glow_n); counting total entities here would kill glow in
 * scenes with many entities of which few actually glow. PVR-only; the
 * GL build never calls this. World (map) glow bypasses the count gate
 * (its cost follows glowing surfaces, not entities) and honors only
 * the TA guard at its site. */
qboolean
PVR_GlowAllowed(void)
{
	if (!r_glow || !r_glow->value)
		return false;
	return !PVR_TAHot();
}

void PVR_ListBegin(int list)
{
	if (pvr_frame_list == list)
		return;

	/* Each list opens at most once per scene, in hardware order. Reopening an
	 * already-finished list would trip KOS ("attempt to open already closed
	 * list") and corrupt the scene: drop it instead. */
	if (pvr_lists_done & (1u << list)) {
		Com_DPrintf("%s: list %d already closed this frame\n", __func__, list);
		return;
	}

	if (pvr_frame_list != PVR_LIST_NONE) {
		pvr_list_finish();
		pvr_lists_done |= (1u << pvr_frame_list);
	}
	pvr_list_begin(list);
	pvr_frame_list = list;
}

void PVR_EndFrame(void)
{
	if (pvr_frame_list != PVR_LIST_NONE) {
		pvr_list_finish();
		pvr_lists_done |= (1u << pvr_frame_list);
		pvr_frame_list = PVR_LIST_NONE;
	}
	pvr_scene_finish();
	pvr_scene_open = false;
	/* Deferred SD flush: heavy I/O outside BeginFrame. */
#if ENABLE_METRICS
	if (FrzReport_Flush)
		FrzReport_Flush();
#endif
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */