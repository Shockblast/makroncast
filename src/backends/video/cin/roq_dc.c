/*
 * Makroncast - roq.c
 * 
 * [Native Makroncast Module]
 * 
 * ROQ Cinematic Support for Dreamcast.
 * Implements high-performance video playback using libdreamroq with 
 * custom PVR and AICA integration.
 */

#ifdef PLATFORM_DC
#include <kos.h>
#include <dc/pvr.h>
#include <dc/sq.h>
#include <kos/thread.h>
#include <dreamroq/dreamroqlib.h>
#include "../../sound/kos_stream.h"
#else
#define ROQ_SUCCESS 0
#define pvr_ptr_t void*
#endif

#include "../../../client/header/client.h"
#include "../../../client/input/header/input.h"

extern cvar_t *vid_renderer;
extern cvar_t *busywait;
extern int abort_cinematic;
extern void R_SetGL2D(void);

#ifdef PLATFORM_DC
static pvr_ptr_t roq_textures[2] = {0, 0};
#endif

/* No roq_free_texture/roq_free_audio stubs: libdreamroq's cleanup hooks
 * are weak references now, so the core links without the DC player object
 * (and without duplicating these symbols). The textures this file
 * allocates are freed in the SCR_PlayRoq tail below. */

#ifdef PLATFORM_DC
static int roq_current_frame = 0;
static float roq_video_delay;
static float roq_first_frame_t;
static int roq_frame_count = 0;
static int roq_audio_samples = 0;
static int roq_audio_started = 0;
static int roq_paused = 0;
/* ROQ timing telemetry (ms, Sys_Milliseconds): decode is estimated as
   callback-entry minus previous callback-exit (the lib decodes between
   callbacks); wait = pacing loop; present = upload+submit after the
   wait. Printed at movie end to tell decode-bound judder (decode >71 ms
   frame budget) apart from pacing-bound judder. Reset per movie. */
static int roq_prev_exit_ms;
static int roq_dec_total_ms, roq_dec_max_ms, roq_dec_frames;
static int roq_late_frames, roq_late_max_ms;
static int roq_wait_total_ms, roq_wait_max_ms;
static int roq_pres_total_ms, roq_pres_max_ms, roq_pres_frames;
#ifdef RENDERER_PVR
/* Vblank count at the current delay anchor (lazily set at frame_count==1):
   the PVR pacing grid origin for vblank-quantized submits. */
static int roq_vbl_epoch = -1;
static int roq_vbl_next;
static int roq_vbl_acc; /* Bresenham remainder, units of 1/10000 vblank */
#endif
/* GLdc present: stride-cropped RGB565 copy, TIGHT width×height rows (no POT
 * padding here; gl_draw pads for upload). Tight layout so the explicit
 * cache flush below covers exactly the bytes the driver will read. */
static byte *roq_compact = NULL;
static int roq_compact_size = 0;
static int roq_compact_on_hunk = 0;
/* Reentrancy guard: the menu loop below pumps Cbuf_Execute so options work
 * mid-movie (vanilla .cin behavior). Without this, a queued `cinematic`
 * command (e.g. a loop-alias) would start a nested roq_play and recurse
 * once per loop iteration until the stack blows. */
static int roq_busy = 0;
static int roq_entry_state = -1;
static int roq_entry_servercount = -1;
/* Set by the menu loop when the movie is unwound (deferred game-flow or
 * client-state change). The tail below must then drop the stale nextserver
 * instead of running it: it belongs to the previous flow (e.g. the demo
 * loop's d2, which would hijack back to idlog) while the deferred chain
 * carries its own nextserver (e.g. gamemap base1 after ntro). */
static int roq_unwound = 0;
/* True while a dedicated static VMU LCD icon (idlog) owns the VMU screen;
 * the render callback then skips the default idle animation. */
static int roq_vmu_static = 0;

/* Pace-wait yield following the engine busywait knob, so one menu toggle
   A/Bs gameplay spin and cinematic pacing together (the ROQ loops used
   to hardcode thd_pass): 2 = thd_pass (full context switch to self),
   otherwise HW spin via Sys_CpuPause (5 us). */
static void roq_yield(void)
{
	if (busywait && (int)busywait->value == 2)
		thd_pass();
	else
		Sys_CpuPause();
}

/* Cbuf ROQ-park guard (see Cbuf_SetRoqGuard): reports whether the blocking
 * player owns the main thread. Registered once, always safe to call. */
static int SCR_RoqBusy(void) { return roq_busy; }

/* Public version for UI code (menu backdrop, etc.): true while the
 * blocking RoQ player owns the main thread, including its parked
 * menu/console loop. */
qboolean SCR_RoqPlaying(void) { return roq_busy ? true : false; }
static pvr_poly_hdr_t roq_hdrs[2];
static int roq_hdrs_valid = 0;

static int cl_roq_audio_cb(unsigned char *buf, int size, int channels) {
	if (roq_paused)
		return ROQ_SUCCESS; /* menu/console open: don't buffer while paused */
	int count = size / (2 * channels);
	roq_audio_samples += count;
	S_RawSamples(count, 22050, 2, channels, buf, Cvar_VariableValue("s_volume"));
	/* roq_play() blocks the main loop, so S_Update() (and the per-frame
	 * KOS_Stream_Poll) never runs during the cinematic. Refill the stream
	 * here instead, at the audio cadence. */
	KOS_Stream_Poll();
	return ROQ_SUCCESS;
}

static int cl_roq_quit_cb(void) {
	IN_Update();

	/* The blocking player starves the main loop, so deferred commands
	 * would otherwise land AFTER the abort below is read: opening the
	 * console from a gamepad binding queues `toggleconsole` through
	 * Cbuf (unlike the K_CONSOLE key, which toggles inline), so the
	 * keypress marked abort_cinematic while key_dest was still
	 * key_game and the movie died into nextserver instead of pausing.
	 * Pump Cbuf here like the main loop does, so UI toggles take
	 * effect before the abort is evaluated. Game-flow lines stay
	 * deferred by the ROQ guard and unwind below exactly like in the
	 * park loop. */
	Cbuf_Execute();
	if (Cbuf_ConsumeRoqDeferred() ||
	    cls.state != roq_entry_state ||
	    cl.servercount != roq_entry_servercount) {
		roq_unwound = 1;
		return 1;
	}

	/* Pause with the menu/console open (original Q2 behavior). The decode
	 * loop stays parked here, so the movie can neither advance in the
	 * background (a loop-alias would otherwise hit EOF and re-fire while
	 * the menu is up) nor be killed by navigation keys: Key_Event marks
	 * abort_cinematic on any non-ESCAPE key, menu arrows included.
	 * Only keys pressed in-game still count as skip. */
	if (cls.key_dest == key_menu || cls.key_dest == key_console) {
		abort_cinematic = INT_MAX; /* swallow keys pressed on the way in */
		if (!roq_paused) {
			roq_paused = 1;
			KOS_Stream_Pause(true);
		}
		extern void SCR_UpdateScreen(void);
		roq_unwound = 0;
		while (cls.key_dest == key_menu || cls.key_dest == key_console) {
			IN_Update();
			/* cls.realtime freezes while roq_play blocks the main loop;
			 * without this the menu cursor animation (uis.realtime) and
			 * all time-based menu visuals stay stuck. CL_Frame overwrites
			 * it on resume, so this is harmless. */
			cls.realtime = Sys_Milliseconds();
			/* Menu actions (pushmenu/popmenu/options) are Cbuf commands;
			 * Cbuf_Execute only runs in the blocked main loop, so without
			 * this pump options queue up and never open mid-movie. This
			 * matches vanilla .cin behavior (Cbuf runs every CL_Frame).
			 * A nested `cinematic` request is refused via roq_busy. */
			Cbuf_Execute();
			/* A denied game-flow line (map/connect/...) was re-queued and
			 * execution yielded: unwind so the chain reruns on the main
			 * loop with frames pumping (otherwise e.g. a cinematic server
			 * is born and killed without the client ever seeing it). */
			if (Cbuf_ConsumeRoqDeferred()) {
				roq_unwound = 1;
				break;
			}
			/* Starting a game (campaign/map/disconnect) from the menu
			 * changes client state synchronously. Unwind the parked movie
			 * instead of leaving it on the stack over the new game: the
			 * new game owns the screen now, and any cinematic it requests
			 * must start fresh (roq_busy back to 0, resources freed). */
			if (cls.state != roq_entry_state ||
			    cl.servercount != roq_entry_servercount) {
				roq_unwound = 1;
				break;
			}
			SCR_UpdateScreen();
			/* Menu/console over a cinematic: show the default idle
			 * animation on the VMU LCD instead of freezing the static
			 * idlog icon or the last movie frame. */
			FS_VMU_LCDUpdate(false, false, Sys_Milliseconds());
			/* The main loop is parked inside roq_play: without this pump
			 * menu beeps never submit (S_Update) and the stream starves. */
			S_Update(cl.refdef.vieworg, cl.v_forward, cl.v_right, cl.v_up);
			KOS_Stream_Poll();
			roq_yield();
			/* Swallow navigation aborts every lap, not just on entry:
			 * arrows keep arriving while browsing. */
			abort_cinematic = INT_MAX;
		}
		if (roq_unwound) {
			/* Game took over: take the abort path so the tail below
			 * frees textures, restores the stream and clears roq_busy. */
			return 1;
		}
		/* Resume: unpause audio and re-anchor the video clock so the
		 * paused interval doesn't turn into a catch-up burst. */
		roq_paused = 0;
		if (roq_vmu_static)
		{
			if (FS_VMU_LCDShowFile("pics/vmu_idlogo.lcd") != 0)
			{
				FS_VMU_LCDClear();
			}
		}
		KOS_Stream_Pause(false);
		roq_video_delay = (float)Sys_Milliseconds() / 1000.0f;
		roq_frame_count = 0;
		return 0;
	}

	if (abort_cinematic < INT_MAX) return 1;
	return 0;
}

static int cl_roq_render_cb(unsigned short *buf, int width, int height, int stride, int tex_height) {
#ifdef PLATFORM_DC
	if (roq_paused)
		return ROQ_SUCCESS; /* menu/console open: leave its frame on screen */

	/* No dedicated cinematic VMU icon: keep the default idle animation
	 * (scrolling Quake II wordmark) running while the movie blocks the
	 * client loop. */
	if (!roq_vmu_static)
	{
		FS_VMU_LCDUpdate(false, false, Sys_Milliseconds());
	}

	/* Nominal clock: our ROQs are cooked at 14fps (cook/vid.py -r 14). */
	const float frame_dur = 1.0f / 14.0f;
	float now = (float)Sys_Milliseconds() / 1000.0f;
	int cb_entry_ms;
	int cb_wait_end_ms;
	int cb_d;
#ifdef RENDERER_PVR
	int cb_entry_vbl;
#endif

	if (!roq_audio_started) {
		if (KOS_Stream_IsActive()) {
			roq_audio_started = 1;
			roq_video_delay = now;
			roq_frame_count = 0;
		} else if ((now - roq_first_frame_t) > 2.0f) {
			/* No stream after 2s: silent movie (no audio track at
			 * all), or a track too short/sparse to ever fill the
			 * start cushion. The old roq_audio_samples == 0 gate
			 * never fired once a single blip arrived, parking the
			 * video on the first frame forever. Pace nominally;
			 * any late audio joins when it crosses threshold. */
			roq_audio_started = 1;
			roq_video_delay = now;
			roq_frame_count = 0;
		} else {
			/* Pre-roll: audio still filling the ring. Hold the video
			 * clock (present this frame unpaced would bake the buffered
			 * audio length in as a permanent A/V offset), keep polling
			 * so the ring fills. */
			KOS_Stream_Poll();
			return ROQ_SUCCESS;
		}
	}

	if (roq_frame_count == 0) {
		roq_video_delay = now;
	}
	roq_frame_count++;
#ifdef RENDERER_PVR
	if (roq_frame_count == 1) {
		roq_vbl_epoch = pvr_get_vbl_count();
		roq_vbl_next = roq_vbl_epoch;
		roq_vbl_acc = 0;
	}
#endif

	/* Decode estimate for this frame: entry minus previous present exit. */
	cb_entry_ms = Sys_Milliseconds();
#ifdef RENDERER_PVR
	cb_entry_vbl = pvr_get_vbl_count();
#endif
	if (roq_prev_exit_ms) {
		cb_d = cb_entry_ms - roq_prev_exit_ms;
		if (cb_d > 0) {
			roq_dec_total_ms += cb_d;
			roq_dec_frames++;
			if (cb_d > roq_dec_max_ms)
				roq_dec_max_ms = cb_d;
		}
	}

	float expected_time = roq_video_delay + (roq_frame_count * frame_dur);

	if (KOS_Stream_IsActive()) {
		/* A/V servo: 1 ring byte ~= 1/88200 s of stereo-16 @22050. The SPU
		 * clock and the wall clock drift apart on long movies (ring grows
		 * unboundedly = audio lags video more every minute). Pull the
		 * video grid toward the target level with a small proportional
		 * correction (no windup: absolute grid). */
		int ring = KOS_Stream_RawLevel();
		float corr = ((float)(ring - (24 * 1024)) / 88200.0f) * 0.05f;

		if (corr > 0.003f) corr = 0.003f;
		if (corr < -0.003f) corr = -0.003f;
		expected_time += corr;
	}

#ifdef RENDERER_PVR
	/* Vblank-quantized pacing: the PVR flips at the vblank grid, so
	   submitting on the wall-clock grid made each 14 fps frame hold for
	   a jittery 4/5 vblanks as the submit phase drifted (visible cuts;
	   audio rides the SPU clock and is unaffected). Target the first
	   vblank at/after the NOMINAL slot instead of expected_time:
	   feeding the A/V servo correction (+-3 ms, sawtoothing with the
	   ring level) into the quantizer shifted slots by +-1 vblank
	   irregularly at rounding boundaries — same visible cuts. The
	   servo still runs for the GL path; on PVR the nominal grid keeps
	   holds at a regular 4/5 pattern. Slots advance by Bresenham at
	   the real vblank rate (59.94 Hz: 59.94/14 = 4.2814 vblanks per
	   frame) — assuming 60.000 made slots drift +0.12% against the
	   display over a long movie. Integer math only (FPSCR.PR). */
	int target_vbl;

	if (roq_vbl_epoch < 0) {
		roq_vbl_epoch = pvr_get_vbl_count();
		roq_vbl_next = roq_vbl_epoch;
		roq_vbl_acc = 0;
	}
	roq_vbl_acc += 42814; /* 4.2814 vblanks/frame, scaled x10000 */
	roq_vbl_next += roq_vbl_acc / 10000;
	roq_vbl_acc %= 10000;
	target_vbl = roq_vbl_next;

	/* Late-frame accounting in the vblank domain: entry past this
	   frame's slot edge. (Wall-domain lateness just measures the
	   59.94-vs-60 grid mismatch accumulated over the movie.) */
	cb_d = cb_entry_vbl - target_vbl;
	if (cb_d > 0) {
		roq_late_frames++;
		if (cb_d > roq_late_max_ms)
			roq_late_max_ms = cb_d;
	}
	while ((int32_t)(pvr_get_vbl_count() - target_vbl) < 0) {
		/* Poll only well before the slot: near the edge a blocking DMA
		   refill inside KOS_Stream_Poll would delay exit detection past
		   the vblank and slip the flip by a whole vblank (visible cut). */
		if ((int32_t)(target_vbl - pvr_get_vbl_count()) > 2)
			KOS_Stream_Poll();
		roq_yield();
		if ((float)Sys_Milliseconds() / 1000.0f > expected_time + 0.25f)
			break; /* vblank IRQ stalled: don't park the movie */
	}
#else
	/* Late-frame accounting (GL path, wall domain): entry past slot. */
	cb_d = cb_entry_ms - (int)(expected_time * 1000.0f + 0.5f);
	if (cb_d > 0) {
		roq_late_frames++;
		if (cb_d > roq_late_max_ms)
			roq_late_max_ms = cb_d;
	}
	float current_time = (float)Sys_Milliseconds() / 1000.0f;
	while (current_time < expected_time) {
		/* roq_play() blocks the main loop so the per-frame KOS_Stream_Poll
		 * never runs: refill at video cadence too, otherwise the SPU
		 * drains mid-wait (micro-cuts that sound like desync). */
		KOS_Stream_Poll();
		roq_yield();
		current_time = (float)Sys_Milliseconds() / 1000.0f;
	}
#endif

	cb_wait_end_ms = Sys_Milliseconds();
	cb_d = cb_wait_end_ms - cb_entry_ms;
	if (cb_d > 0) {
		roq_wait_total_ms += cb_d;
		if (cb_d > roq_wait_max_ms)
			roq_wait_max_ms = cb_d;
	}
	if (cb_d > 100)
		Com_Printf("ROQ long wait %d ms at frame %d\n", cb_d, roq_frame_count);

	/* The direct-PVR path is the ONLY correct one on the native PVR renderer:
	 * it owns a self-contained scene per frame (scene_begin -> quad ->
	 * scene_finish), and dreamroq's stride/tex_height are already POT-padded.
	 * config.cfg may carry vid_renderer "gl" from a GLdc session, so gate on
	 * the build, not the cvar. GLdc/soft keep the GL-style branch below. */
#ifdef RENDERER_PVR
	if (1)
#else
	if (vid_renderer && Q_stricmp(vid_renderer->string, "soft") == 0)
#endif
	{
		if (!roq_textures[0] || !roq_textures[1]) {
			if (roq_textures[0]) { pvr_mem_free(roq_textures[0]); roq_textures[0] = 0; }
			if (roq_textures[1]) { pvr_mem_free(roq_textures[1]); roq_textures[1] = 0; }
			roq_textures[0] = pvr_mem_malloc(stride * tex_height * 2);
			roq_textures[1] = pvr_mem_malloc(stride * tex_height * 2);
			/* Precompile once per (stride x tex_height): the old code
			 * rebuilt the header every frame. Bilinear is plenty for
			 * video and cheaper than trilinear on non-mipped textures. */
			roq_hdrs_valid = 0;
			if (roq_textures[0] && roq_textures[1]) {
				pvr_poly_cxt_t pcxt;
				pvr_poly_cxt_txr(&pcxt, PVR_LIST_OP_POLY,
					PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
					stride, tex_height, roq_textures[0], PVR_FILTER_BILINEAR);
				pvr_poly_compile(&roq_hdrs[0], &pcxt);
				pvr_poly_cxt_txr(&pcxt, PVR_LIST_OP_POLY,
					PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
					stride, tex_height, roq_textures[1], PVR_FILTER_BILINEAR);
				pvr_poly_compile(&roq_hdrs[1], &pcxt);
				roq_hdrs_valid = 1;
			}
		}

		pvr_wait_ready();
		pvr_scene_begin();
		pvr_list_begin(PVR_LIST_OP_POLY);

		if (roq_textures[roq_current_frame] && roq_hdrs_valid) {
			pvr_txr_load(buf, roq_textures[roq_current_frame], stride * tex_height * 2);
			/* Drain the store queues before the TA can read the texture:
			   SQ writes are posted — without this the tail of the upload
			   can still be in flight when rendering starts (HW-only
			   partial-texture artifacts; Flycast copies instantly). */
			sq_wait();
			pvr_prim(&roq_hdrs[roq_current_frame], sizeof(pvr_poly_hdr_t));
		} else {
			/* VRAM exhausted: solid black frame instead of crashing the upload. */
			pvr_poly_cxt_t cxt;
			pvr_poly_hdr_t hdr;
			pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
			pvr_poly_compile(&hdr, &cxt);
			pvr_prim(&hdr, sizeof(pvr_poly_hdr_t));
		}

		pvr_vertex_t vert[4];
		for (int i=0; i<4; i++) {
			vert[i].z = 1.0f;
			vert[i].argb = PVR_PACK_COLOR(1.0f, 1.0f, 1.0f, 1.0f);
			vert[i].oargb = 0;
			vert[i].flags = PVR_CMD_VERTEX;
		}
		vert[3].flags = PVR_CMD_VERTEX_EOL;

		float u_max = (float)width / stride;
		float v_max = (float)height / tex_height;

		int draw_w = viddef.width;
		int draw_h = draw_w * height / width;
		if (draw_h > viddef.height) {
			draw_h = viddef.height;
			draw_w = draw_h * width / height;
		}
		float x0 = (viddef.width - draw_w) / 2.0f;
		float y0 = (viddef.height - draw_h) / 2.0f;
		float x1 = x0 + draw_w;
		float y1 = y0 + draw_h;

		vert[0].x = x0; vert[0].y = y0; vert[0].u = 0.0f;  vert[0].v = 0.0f;
		vert[1].x = x1; vert[1].y = y0; vert[1].u = u_max; vert[1].v = 0.0f;
		vert[2].x = x0; vert[2].y = y1; vert[2].u = 0.0f;  vert[2].v = v_max;
		vert[3].x = x1; vert[3].y = y1; vert[3].u = u_max; vert[3].v = v_max;
		
		for (int i=0; i<4; i++) pvr_prim(&vert[i], sizeof(pvr_vertex_t));

		pvr_list_finish();
		pvr_scene_finish();
		roq_current_frame = !roq_current_frame;
	} else 
#endif
	{
		int draw_w = viddef.width;
		int draw_h = (width > 0) ? (draw_w * height / width) : 0;
		if (draw_h > viddef.height) {
			draw_h = viddef.height;
			draw_w = (height > 0) ? (draw_h * width / height) : 0;
		}
		int x0 = (viddef.width - draw_w) / 2;
		int y0 = (viddef.height - draw_h) / 2;

		/* 2D reset (same state menu frames establish via R_BeginFrame):
		 * without it the quad inherits 3D projection (corner box). */
		R_SetGL2D();

		/* Tight width×height copy (NOT stride) so the dcache writeback
		 * covers exactly what the driver will read - a loose/strided
		 * copy left most rows unflushed (white quad). Hunk when roomy
		 * (same pressure as the cinema ring: heap holds the ~705 KB
		 * cinematic server during the movie), heap otherwise; freed /
		 * abandoned in the SCR_PlayRoq tail. */
		if (width > 0 && height > 0) {
			int need = width * height * 2;

			if (!roq_compact || need > roq_compact_size) {
				if (roq_compact && !roq_compact_on_hunk) Z_Free(roq_compact);
				roq_compact = NULL; roq_compact_on_hunk = 0; roq_compact_size = 0;
				if (hunk_island && MEM_GetIslandFree(TAG_MAP) >= (size_t)need + MEM_MB(1)) {
					roq_compact = Hunk_Alloc(need);
					if (roq_compact)
						roq_compact_on_hunk = 1;
				}
				if (!roq_compact)
					roq_compact = Z_TagMalloc(need, TAG_CINEMATIC);
				roq_compact_size = roq_compact ? need : 0;
			}

			if (roq_compact) {
				unsigned short *c_dst = (unsigned short *)roq_compact;

				for (int cy = 0; cy < height; cy++)
					Mem_Copy(c_dst + cy * width, buf + cy * stride, width * 2);

				CPU_FlushCache(roq_compact, need);
			}
		}

		R_DrawFill(0, 0, viddef.width, viddef.height, 0);

		if (roq_compact)
			R_DrawStretchRaw(x0, y0, draw_w, draw_h, width, height, roq_compact, 16);
		else
			R_DrawStretchRaw(x0, y0, draw_w, draw_h, stride, tex_height, (byte*)buf, 16);

		R_EndFrame();
	}

	cb_d = Sys_Milliseconds() - cb_wait_end_ms;
	if (cb_d > 0) {
		roq_pres_total_ms += cb_d;
		if (cb_d > roq_pres_max_ms)
			roq_pres_max_ms = cb_d;
	}
	roq_pres_frames++;
	roq_prev_exit_ms = Sys_Milliseconds();
	return ROQ_SUCCESS;
}
#endif

#ifdef PLATFORM_DC
/* Pre-scan: the lib frees its decode buffers unconditionally at the end
 * of roq_play, so a file that never yields an INFO chunk (empty,
 * truncated, garbage) used to corrupt the heap (fixed in the lib, but
 * the installed .a may predate it). Reject such files here with a clear
 * log instead of playing 0 frames. */
static qboolean
roq_has_info(const char *os_path)
{
	FILE *f;
	unsigned char hdr[8];
	unsigned char info[4];
	int n;
	int id;
	unsigned int size;
	int w, h;

	f = fopen(os_path, "rb");

	if (!f)
		return false;

	if (fread(hdr, 8, 1, f) != 1)
	{
		fclose(f);
		return false;
	}

	if ((hdr[0] | (hdr[1] << 8)) != 0x1084)
	{
		fclose(f);
		return false;
	}

	for (n = 0; n < 4096; n++)
	{
		if (fread(hdr, 8, 1, f) != 1)
			break;

		id = hdr[0] | (hdr[1] << 8);
		size = (unsigned int)hdr[2] | ((unsigned int)hdr[3] << 8) |
			((unsigned int)hdr[4] << 16) | ((unsigned int)hdr[5] << 24);

		if (id == 0x1001)
		{
			if (fread(info, 4, 1, f) != 1)
				break;

			w = info[0] | (info[1] << 8);
			h = info[2] | (info[3] << 8);
			fclose(f);
			return (w >= 8 && w <= 1024 && h >= 8 && h <= 1024 &&
				!(w & 15) && !(h & 15));
		}

		/* Payloads are at most 64 KB; anything larger means garbage. */
		if (size > (64u * 1024u))
			break;

		if (fseek(f, (long)size, SEEK_CUR) != 0)
			break;
	}

	fclose(f);
	return false;
}
#endif

qboolean SCR_PlayRoq(const char *arg, const char *dot) {
#ifdef PLATFORM_DC
	/* A previous abnormal exit (Com_Error inside roq_play) may have left
	 * the cinema arena armed; disarm so only this playback diverts. */
	MEM_CinemaArena(false);
	if (roq_busy) {
		/* Nested request (e.g. a loop-alias firing from the Cbuf pump in
		 * the menu loop): refuse instead of recursing roq_play. Returning
		 * true keeps the caller off the CIN fallback path. */
		return true;
	}
	char roq_name[MAX_OSPATH];
	char os_path[MAX_OSPATH];
	int base_len = dot ? (dot - arg) : strlen(arg);
	FILE *ft_os;
	int roq_rc;
	const char *ns;
	const char *basedir;
	qboolean chained;
	qboolean lcd_shown;

	Com_sprintf(roq_name, sizeof(roq_name), "video/%.*s.roq", base_len, arg);

	fileHandle_t ft_check;
	FS_FOpenFile(roq_name, &ft_check, false);
	if (ft_check) {
		FS_FCloseFile(ft_check);

		/* dreamroq reads loose OS files only. FS_Gamedir() is already
		 * absolute (e.g. /sd/quake2/baseq2 or /cd/baseq2), so use it
		 * directly first, then baseq2 under the basedir (for mods) and
		 * the legacy CDI path as fallbacks. Do NOT prepend basedir to
		 * FS_Gamedir(): that duplicated the prefix and made every
		 * cinematic skip on SD boots. */
		Com_sprintf(os_path, sizeof(os_path), "%s/%s",
			FS_Gamedir(), roq_name);
		ft_os = fopen(os_path, "rb");

		basedir = Cvar_VariableString("basedir");
		if (!ft_os && basedir && basedir[0]) {
			Com_sprintf(os_path, sizeof(os_path), "%s/baseq2/%s",
				basedir, roq_name);
			ft_os = fopen(os_path, "rb");
		}

		if (!ft_os) {
			Com_sprintf(os_path, sizeof(os_path), "/cd/baseq2/%s", roq_name);
			ft_os = fopen(os_path, "rb");
		}

		if (!ft_os) {
			/* FS sees it (pak/pk3/search path) but dreamroq only
			 * reads loose files: report instead of
			 * hanging on a bogus path and skipping silently. */
			Com_Printf("ROQ: %s found in FS but not loose (%s/baseq2), skipping\n",
				roq_name, basedir ? basedir : "?");
			SCR_EndLoadingPlaque();
			SCR_FinishCinematic();
			cl.cinematictime = 0;
			return true;
		}

		fclose(ft_os);

		if (!roq_has_info(os_path))
		{
			/* Empty/truncated/garbage file: the decoder would play 0
			 * frames (and heap-corrupt on libs predating the frame-init
			 * fix). Skip like a missing file, but say why. */
			Com_Printf("ROQ: %s has no valid INFO chunk, skipping\n", roq_name);
			SCR_EndLoadingPlaque();
			SCR_FinishCinematic();
			cl.cinematictime = 0;
			return true;
		}

		Com_DPrintf("ROQ: playing %s\n", os_path);
		SCR_EndLoadingPlaque();
		cls.state = ca_active;
		
		roq_frame_count = 0; // reset syncer
		roq_audio_samples = 0;
		roq_audio_started = 0;
		roq_paused = 0;
		roq_prev_exit_ms = 0;
		roq_dec_total_ms = roq_dec_max_ms = roq_dec_frames = 0;
		roq_late_frames = roq_late_max_ms = 0;
		roq_wait_total_ms = roq_wait_max_ms = 0;
		roq_pres_total_ms = roq_pres_max_ms = roq_pres_frames = 0;
		roq_first_frame_t = (float)Sys_Milliseconds() / 1000.0f;
		KOS_Stream_BeginCinema();
		Cbuf_SetRoqGuard(SCR_RoqBusy);
		roq_entry_state = cls.state;
		roq_entry_servercount = cl.servercount;
		roq_busy = 1;
		/* Decode frames (2 x stride*texh*2) come from the lib's plain
		 * malloc: divert large blocks to the hunk arena, which is
		 * nearly empty during cinematic servers, instead of the
		 * fragmented 2.5 MB managed heap (see MEM_CinemaArena). */
		lcd_shown = false;
		roq_vmu_static = 0;
		FS_VMU_LCDGameplayStop();
		if (!Q_stricmp(roq_name, "video/idlog.roq"))
		{
			if (FS_VMU_LCDShowFile("pics/vmu_idlogo.lcd") == 0)
			{
				lcd_shown = true;
				roq_vmu_static = 1;
			}
			else
			{
				FS_VMU_LCDClear();
				Com_DPrintf("ROQ: VMU LCD icon pics/vmu_idlogo.lcd missing\n");
			}
		}
		MEM_CinemaArena(true);
		roq_rc = roq_play(os_path, 0, cl_roq_render_cb, cl_roq_audio_cb, cl_roq_quit_cb);
		MEM_CinemaArena(false);
		if (lcd_shown)
		{
			FS_VMU_LCDClear();
		}
		roq_vmu_static = 0;
		Com_DPrintf("ROQ: finished %s (rc=%d, %d frames, %d audio samples)\n",
			os_path, roq_rc, roq_frame_count, roq_audio_samples);
		Com_DPrintf("ROQ timing: decode avg %d ms max %d (%d frames), wait avg %d max %d, present avg %d max %d (budget 71 ms), late %d frames max %d (vbl PVR / ms GL)\n",
			roq_dec_frames ? roq_dec_total_ms / roq_dec_frames : 0,
			roq_dec_max_ms, roq_dec_frames,
			roq_pres_frames ? roq_wait_total_ms / roq_pres_frames : 0,
			roq_wait_max_ms,
			roq_pres_frames ? roq_pres_total_ms / roq_pres_frames : 0,
			roq_pres_max_ms,
			roq_late_frames, roq_late_max_ms);
		roq_busy = 0;
		KOS_Stream_EndCinema();

		if (roq_unwound) {
			/* Someone else took over (deferred chain or state change):
			 * drop the stale nextserver instead of running it. Plaque
			 * only if a server may still follow: after killserver
			 * (disconnected) nobody plaques after us, so a plaque here
			 * would freeze on loading. The deferred chain reruns on the
			 * main loop and plaques on its own spawn. */
			Cvar_Set("nextserver", "");
			roq_unwound = 0;
			if (cls.state != ca_disconnected) {
				cl.cinematictime = -1;
				SCR_BeginLoadingPlaque();
				if (cl.cinematictime == -1)
					cl.cinematictime = 0;
			} else {
				cl.cinematictime = 0;
			}
		} else {
			ns = Cvar_VariableString("nextserver");
			chained = (ns && ns[0]) ? true : false;
			void SCR_FinishCinematic(void);
			SCR_FinishCinematic();
			if (chained) {
				/* Another server follows (demo loop): cover the gap
				 * with the loading plaque; the next movie/map head
				 * clears it via SCR_EndLoadingPlaque. */
				cl.cinematictime = -1;
				SCR_BeginLoadingPlaque();
				if (cl.cinematictime == -1)
					cl.cinematictime = 0;
			} else {
				/* Terminal: nobody follows. Vanilla sends
				 * `nextserver %i` and the server answers with
				 * killserver when the cvar is empty (clean
				 * disconnect back to console) instead of leaving
				 * the cinematic server idling on a black frame.
				 * Replicate that locally. */
				Cbuf_AddText("killserver\n");
				SCR_StopCinematic();
			}
		}
		if (roq_textures[0]) {
			pvr_mem_free(roq_textures[0]); roq_textures[0] = 0;
			pvr_mem_free(roq_textures[1]); roq_textures[1] = 0;
		}
		if (roq_compact) {
			if (!roq_compact_on_hunk)
				Z_Free(roq_compact);
			roq_compact = NULL; roq_compact_size = 0; roq_compact_on_hunk = 0;
		}
		roq_hdrs_valid = 0;
		roq_paused = 0;
		roq_audio_started = 0;
		return true;
	}

	/* Missing file: skip silently into SCR_FinishCinematic/nextserver
	 * (e.g. minimal CDI without the file synced). */
#endif
	return false;
}
