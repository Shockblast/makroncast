/*
 * Makroncast - pvr_backend.c
 *
 * Owns the PVR init and the per-frame scene structure, replacing GLdc's init
 * and the SDL_GL swap. See pvr_local.h for the big picture.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

int     pvr_frame_list = PVR_LIST_NONE;
float   pvr_depth_bias = 0.0f;   /* added to submitted 1/w (view weapon) */

static unsigned pvr_lists_done;  /* bitmask of lists already finished */
static qboolean pvr_inited;
static float    pvr_clear[3] = { 0.0f, 0.0f, 0.0f };

/* PVR TA config (validated by QuakeSpasm-DC / GLdc): small 8-word OPBs, 640KB
 * TA vertex buffer (doubled by KOS's 2 TA buffers), store queues
 * (dma_enabled = 0), hardware autosort for the TR list, 2 OPB-overflow sets so
 * heavy scenes don't flicker at tile boundaries. 640KB matches GLdc
 * (PVR_VERTEX_BUF_SIZE 2560*256) and leaves ~4.3MB for textures.
 *
 * NOTE: designated initializers on purpose -- KOS has extended this struct
 * before (e.g. vbuf_doublebuf_disabled) and may do so again. Positional init
 * would silently misassign fields after such a change; designated init keeps
 * each value bound to its field and zero-fills anything new (all current
 * opt-in fields default to 0 = KOS-recommended behavior). */
static pvr_init_params_t pvr_params = {
	.opb_sizes = { PVR_BINSIZE_8, PVR_BINSIZE_0, PVR_BINSIZE_8,
			PVR_BINSIZE_0, PVR_BINSIZE_8 }, /* OP, OP-mod, TR, TR-mod, PT */
	.vertex_buf_size = PVR_VERTBUF_W * PVR_VERTBUF_H,	/* 640KB VRAM */
	.dma_enabled = 0,		/* store queues, no vertex DMA */
	.fsaa_enabled = 0,
	.autosort_disabled = 0,		/* 0 = PVR autosorts translucents */
	.opb_overflow_count = 2,
	.vbuf_doublebuf_disabled = 0,	/* keep vertex double-buffering */
};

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

	if (pvr_init(&pvr_params) < 0)
		Sys_Error("PVR_Backend_Init: pvr_init failed");

	pvr_set_bg_color(pvr_clear[0], pvr_clear[1], pvr_clear[2]);
	PVR_PaletteInit();
	PVR_TexAlloc_Init();
	pvr_inited = true;

	Com_Printf("PVR backend: VRAM avail=%zu (%zu bytes vertex/frames)\n",
		   pvr_mem_available(), PVR_VERTBUF_W * PVR_VERTBUF_H * 2 + 2 * PVR_FB_W * PVR_FB_H * PVR_FB_BPP);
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
	pvr_wait_ready();
	pvr_scene_begin();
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
	static int fpscr_bad_frames = 0;

	if (__builtin_sh_get_fpscr() & (1u << PVR_FPSCR_PR_BIT)) {
		extern void CPU_SetupFPU(void);
		CPU_SetupFPU();
		fpscr_bad_frames++;
	}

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
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */