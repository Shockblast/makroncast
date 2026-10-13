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
extern int abort_cinematic;
extern void R_SetGL2D(void);

#ifdef PLATFORM_DC
static pvr_ptr_t roq_textures[2] = {0, 0};
#endif

int roq_free_texture() { return 1; }
int roq_free_audio() { return 1; }

#ifdef PLATFORM_DC
static int roq_current_frame = 0;
static float roq_video_delay;
static float roq_first_frame_t;
static int roq_frame_count = 0;
static int roq_audio_samples = 0;
static int roq_audio_started = 0;
static int roq_paused = 0;
/* GLdc present: stride-cropped RGB565 copy, TIGHT width×height rows (no POT
 * padding here; gl_draw pads for upload). Tight layout so the explicit
 * cache flush below covers exactly the bytes the driver will read. */
static byte *roq_compact = NULL;
static int roq_compact_size = 0;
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

/* Cbuf ROQ-park guard (see Cbuf_SetRoqGuard): reports whether the blocking
 * player owns the main thread. Registered once, always safe to call. */
static int SCR_RoqBusy(void) { return roq_busy; }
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

static int cl_roq_quit_cb() {
	IN_Update();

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
#ifdef DEBUG_BUILD
			Com_Printf("ROQ PVR2: paused (menu open)\n");
#endif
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
#ifdef DEBUG_BUILD
				Com_Printf("ROQ PVR2: game-flow command deferred, unwinding movie\n");
#endif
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
#ifdef DEBUG_BUILD
				Com_Printf("ROQ PVR2: client state changed, unwinding movie\n");
#endif
				roq_unwound = 1;
				break;
			}
			SCR_UpdateScreen();
			/* The main loop is parked inside roq_play: without this pump
			 * menu beeps never submit (S_Update) and the stream starves. */
			S_Update(cl.refdef.vieworg, cl.v_forward, cl.v_right, cl.v_up);
			KOS_Stream_Poll();
			thd_pass();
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
		KOS_Stream_Pause(false);
		roq_video_delay = (float)Sys_Milliseconds() / 1000.0f;
		roq_frame_count = 0;
#ifdef DEBUG_BUILD
		Com_Printf("ROQ PVR2: resume\n");
#endif
		return 0;
	}

	if (abort_cinematic < INT_MAX) return 1;
	return 0;
}

static int cl_roq_render_cb(unsigned short *buf, int width, int height, int stride, int tex_height) {
#ifdef PLATFORM_DC
	if (roq_paused)
		return ROQ_SUCCESS; /* menu/console open: leave its frame on screen */

	/* Nominal clock: our ROQs are cooked at 14fps (cook/vid.py -r 14).
	 * The previous measured-audio pacing (samples/frames) was derived from
	 * bursty, silence-padded delivery and oscillated frame to frame. */
	const float frame_dur = 1.0f / 14.0f;
	float now = (float)Sys_Milliseconds() / 1000.0f;

	if (!roq_audio_started) {
		if (KOS_Stream_IsActive()) {
			roq_audio_started = 1;
			roq_video_delay = now;
			roq_frame_count = 0;
		} else if (roq_audio_samples == 0 &&
		           (now - roq_first_frame_t) > 2.0f) {
			/* Silent movie (no audio track at all): pace nominally. */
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

	float expected_time = roq_video_delay + (roq_frame_count * frame_dur);

	if (KOS_Stream_IsActive()) {
		/* A/V servo: 1 ring byte ~= 1/88200 s of stereo-16 @22050. The SPU
		 * clock and the wall clock drift apart (measured ~0.2%/frame on
		 * long movies: ring grows unboundedly = audio lags video more
		 * every minute). Pull the video grid toward the target level with
		 * a small proportional correction (no windup: absolute grid). */
		int ring = KOS_Stream_RawLevel();
		float corr = ((float)(ring - (24 * 1024)) / 88200.0f) * 0.05f;

		if (corr > 0.003f) corr = 0.003f;
		if (corr < -0.003f) corr = -0.003f;
		expected_time += corr;
	}

	float current_time = (float)Sys_Milliseconds() / 1000.0f;
	while (current_time < expected_time) {
		/* roq_play() blocks the main loop so the per-frame KOS_Stream_Poll
		 * never runs: refill at video cadence too, otherwise the SPU
		 * drains mid-wait (micro-cuts that sound like desync). */
		KOS_Stream_Poll();
		thd_pass();
		current_time = (float)Sys_Milliseconds() / 1000.0f;
	}

#ifdef DEBUG_BUILD
	/* Serial telemetry (~every 10s): frame count + ring equilibrium shows
	 * whether A/V stays aligned or the stream over/under-buffers. */
	if ((roq_frame_count % 140) == 0)
		Com_Printf("ROQ PVR2: frame %d ring %d\n", roq_frame_count, KOS_Stream_RawLevel());
#endif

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
		 * copy left most rows unflushed (white quad). */
		if (width > 0 && height > 0) {
			int need = width * height * 2;

			if (!roq_compact || need > roq_compact_size) {
				if (roq_compact) Z_Free(roq_compact);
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
	return ROQ_SUCCESS;
}
#endif

qboolean SCR_PlayRoq(const char *arg, const char *dot) {
#ifdef PLATFORM_DC
	if (roq_busy) {
		/* Nested request (e.g. a loop-alias firing from the Cbuf pump in
		 * the menu loop): refuse instead of recursing roq_play. Returning
		 * true keeps the caller off the CIN fallback path. */
		Com_Printf("ROQ PVR2: already playing, nested request ignored\n");
		return true;
	}
	char roq_name[MAX_OSPATH];
	char os_path[MAX_OSPATH];
	int base_len = dot ? (dot - arg) : strlen(arg);

	Com_sprintf(roq_name, sizeof(roq_name), "video/%.*s.roq", base_len, arg);
	
	fileHandle_t ft_check;
	FS_FOpenFile(roq_name, &ft_check, false);
	if (ft_check) {
		FS_FCloseFile(ft_check);

		Com_sprintf(os_path, sizeof(os_path), "/cd/%s/%s", FS_Gamedir(), roq_name);
		FILE *ft_os = fopen(os_path, "rb");
		if (!ft_os) {
			Com_sprintf(os_path, sizeof(os_path), "/cd/baseq2/%s", roq_name);
		} else {
			fclose(ft_os);
		}

		SCR_EndLoadingPlaque();
		cls.state = ca_active;
		
		roq_frame_count = 0; // reset syncer
		roq_audio_samples = 0;
		roq_audio_started = 0;
		roq_paused = 0;
		roq_first_frame_t = (float)Sys_Milliseconds() / 1000.0f;
		/* Build marker: proves this binary has the PVR2 roq fixes (serial). */
		#ifdef DEBUG_BUILD
		Com_Printf("ROQ PVR2: play %s\n", roq_name);
		#endif
		KOS_Stream_BeginCinema();
		Cbuf_SetRoqGuard(SCR_RoqBusy);
		roq_entry_state = cls.state;
		roq_entry_servercount = cl.servercount;
		roq_busy = 1;
		roq_play(os_path, 0, cl_roq_render_cb, cl_roq_audio_cb, cl_roq_quit_cb);
		roq_busy = 0;
		KOS_Stream_EndCinema();

		if (roq_unwound) {
			/* Someone else took over (deferred chain or state change):
			 * drop the stale nextserver instead of running it. */
			Cvar_Set("nextserver", "");
			roq_unwound = 0;
		} else {
			void SCR_FinishCinematic(void);
			SCR_FinishCinematic();
		}
		
		/* Dreamcast: Ensure loading plaque doesn't stomp on next video */
		cl.cinematictime = -1;
		SCR_BeginLoadingPlaque();
		if (cl.cinematictime == -1)
			cl.cinematictime = 0;
		if (roq_textures[0]) {
			pvr_mem_free(roq_textures[0]); roq_textures[0] = 0;
			pvr_mem_free(roq_textures[1]); roq_textures[1] = 0;
		}
		if (roq_compact) {
			Z_Free(roq_compact); roq_compact = NULL; roq_compact_size = 0;
		}
		roq_hdrs_valid = 0;
		roq_paused = 0;
		roq_audio_started = 0;
		return true;
	}

	/* Loud missing-file diagnostic: without this a requested movie that is
	 * not on the disc (e.g. minimal CDI without the file synced) skips
	 * silently into SCR_FinishCinematic/nextserver and looks like the
	 * player "won't play" it. */
	Com_Printf("ROQ PVR2: %s not found on disc, skipping\n", roq_name);
#endif
	return false;
}
