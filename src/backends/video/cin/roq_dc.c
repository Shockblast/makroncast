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

#ifdef PLATFORM_DC
static pvr_ptr_t roq_textures[2] = {0, 0};
#endif

int roq_free_texture() { return 1; }
int roq_free_audio() { return 1; }

#ifdef PLATFORM_DC
static int roq_current_frame = 0;
static float roq_video_delay;
static int roq_frame_count = 0;
static int roq_audio_samples = 0;

static int cl_roq_audio_cb(unsigned char *buf, int size, int channels) {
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
	if (abort_cinematic < INT_MAX) return 1;

	if (cls.key_dest == key_menu || cls.key_dest == key_console) {
		extern void SCR_UpdateScreen(void);
		while (cls.key_dest == key_menu || cls.key_dest == key_console) {
			IN_Update();
			SCR_UpdateScreen();
			thd_pass();
			if (abort_cinematic < INT_MAX) return 1;
		}
		roq_frame_count = 0;
	}
	return 0;
}

static int cl_roq_render_cb(unsigned short *buf, int width, int height, int stride, int tex_height) {
#ifdef PLATFORM_DC
	if (roq_frame_count == 0) {
		roq_video_delay = (float)Sys_Milliseconds() / 1000.0f;
	}
	roq_frame_count++;

	/* Pace the video by the measured audio rate instead of a fixed 14fps.
	 * The Q2 cinematics are 15fps (1470 samples/frame @22050); throttling to
	 * 14fps delivers audio at 93% of real-time, draining the stream buffer
	 * (audible silence) and making the movie play slightly slow-mo, which
	 * drifts worse over long cinematics. Audio is the master clock here. */
	float frame_dur = 1.0f / 15.0f;
	if (roq_audio_samples > 0 && roq_frame_count > 0) {
		frame_dur = (float)roq_audio_samples / (float)roq_frame_count / 22050.0f;
		if (frame_dur < 1.0f / 30.0f) frame_dur = 1.0f / 30.0f;
		if (frame_dur > 1.0f / 8.0f) frame_dur = 1.0f / 8.0f;
	}

	float expected_time = roq_video_delay + (roq_frame_count * frame_dur);
	float current_time = (float)Sys_Milliseconds() / 1000.0f;
	while (current_time < expected_time) {
		thd_pass();
		current_time = (float)Sys_Milliseconds() / 1000.0f;
	}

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
		}

		pvr_wait_ready();
		pvr_scene_begin();
		pvr_list_begin(PVR_LIST_OP_POLY);
		
		pvr_poly_cxt_t cxt;
		pvr_poly_hdr_t hdr;
		if (roq_textures[roq_current_frame]) {
			pvr_txr_load(buf, roq_textures[roq_current_frame], stride * tex_height * 2);
			pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED, stride, tex_height, roq_textures[roq_current_frame], PVR_FILTER_TRILINEAR2);
		} else {
			/* VRAM exhausted: solid black frame instead of crashing the upload. */
			pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
		}
		pvr_poly_compile(&hdr, &cxt);
		pvr_prim(&hdr, sizeof(pvr_poly_hdr_t));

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

		R_DrawFill(0, 0, viddef.width, viddef.height, 0);
		R_DrawStretchRaw(x0, y0, draw_w, draw_h, stride, tex_height, (byte*)buf, 16);
		R_EndFrame();
	}
	return ROQ_SUCCESS;
}
#endif

qboolean SCR_PlayRoq(const char *arg, const char *dot) {
#ifdef PLATFORM_DC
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
		roq_play(os_path, 0, cl_roq_render_cb, cl_roq_audio_cb, cl_roq_quit_cb);
		
		void SCR_FinishCinematic(void);
		SCR_FinishCinematic();
		
		/* Dreamcast: Ensure loading plaque doesn't stomp on next video */
		cl.cinematictime = -1;
		SCR_BeginLoadingPlaque();
		if (cl.cinematictime == -1)
			cl.cinematictime = 0;
		if (roq_textures[0]) {
			pvr_mem_free(roq_textures[0]); roq_textures[0] = 0;
			pvr_mem_free(roq_textures[1]); roq_textures[1] = 0;
		}
		return true;
	}
#endif
	return false;
}
