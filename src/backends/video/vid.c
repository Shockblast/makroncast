/*
 * Makroncast - vid.c
 * 
 * 
 * Video API layer between the engine and the renderer.
 */

#include "../../client/header/client.h"
#include "vid.h"
#include "ref.h"
#include <errno.h>

viddef_t viddef;
cvar_t *vid_renderer;
cvar_t *vid_fullscreen;
cvar_t *vid_displayrefreshrate;
void VID_CheckChanges(void);
void VID_RequestRestart(ref_restart_t rs);
void VID_WriteScreenshot(int width, int height, int comp, const void* data);

qboolean GLimp_GetDesktopMode(int *pwidth, int *pheight);

/*
==============================================================================

DRAW WRAPPERS

These functions provide the engine-facing Draw_* API, forwarding to the
renderer's R_Draw* implementations.
==============================================================================
*/

void Draw_GetPicSize(int *w, int *h, const char *name)
{
	R_DrawGetPicSize(w, h, name);
}

void Draw_PicScaled(int x, int y, const char *pic, float factor)
{
	R_DrawPicScaled(x, y, pic, factor);
}

void Draw_PicScaledCol(int x, int y, const char *pic, float factor, const float color[3])
{
	R_DrawPicScaledCol(x, y, pic, factor, color);
}

void Draw_StretchPic(int x, int y, int w, int h, const char *name)
{
	R_DrawStretchPic(x, y, w, h, name);
}

void Draw_CharScaled(int x, int y, int num, float scale)
{
	R_DrawCharScaled(x, y, num, scale);
}

void Draw_TileClear(int x, int y, int w, int h, const char *name)
{
	R_DrawTileClear(x, y, w, h, name);
}

void Draw_Fill(int x, int y, int w, int h, int c)
{
	R_DrawFill(x, y, w, h, c);
}

void Draw_FadeScreen(void)
{
	R_DrawFadeScreen();
}

void Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits)
{
	R_DrawStretchRaw(x, y, w, h, cols, rows, data, bits);
}

struct image_s *Draw_FindPic(const char *name) { return R_DrawFindPic(name); }

/* Makroncast Native Extensions Implementation */

void Draw_NumScaled(int x, int y, int value, int width, float scale)
{
	char str[16];
	char format[16];
	snprintf(format, sizeof(format), "%%%di", width);
	snprintf(str, sizeof(str), format, value);
	DrawStringScaled(x, y, str, scale);
}

void Draw_CapturedBackground(float alpha, qboolean blur)
{
	R_DrawCapturedBackground(alpha, blur);
}

void Draw_LiveDitherOverlay(void)
{
	R_DrawLiveDitherOverlay();
}

void CaptureBackground(void)
{
	R_CaptureBackground();
}

void CaptureBackground_Cleanup(void)
{
	R_CaptureBackground_Cleanup();
}

/*
==============================================================================

VID MANAGEMENT

==============================================================================
*/

qboolean
VID_GetModeInfo(int *width, int *height, int mode)
{
	cvar_t *r_customwidth = Cvar_Get("r_customwidth", "1024", CVAR_ARCHIVE);
	cvar_t *r_customheight = Cvar_Get("r_customheight", "768", CVAR_ARCHIVE);

	if (mode == -1 || mode == 3) // Custom resolution
	{
		*width = r_customwidth ? (int)r_customwidth->value : 640;
		*height = r_customheight ? (int)r_customheight->value : 480;
		return true;
	}

	if (mode == 1) // 480p (640x480)
	{
		*width = 640;
		*height = 480;
	}
	else // 240p (320x240 - Default / mode 0)
	{
		*width = 320;
		*height = 240;
	}

	return true;
}

void 
VID_LoadRenderer(const char *name)
{
	Com_Printf("VID_LoadRenderer: Static linking to %s\n", name);

	if (!R_Init())
	{
		Com_Error(ERR_FATAL, "Renderer initialization failed.");
	}
}

static ref_restart_t vid_restart_state = RESTART_UNDEF;

extern void Key_MarkAllUp(void);
extern void IN_Update(void);
extern void GLimp_GrabInput(qboolean grab);

void 
VID_CheckChanges(void)
{
	if (vid_restart_state == RESTART_FULL)
	{
		vid_restart_state = RESTART_NO;
		Com_Printf("VID: Restarting renderer (Safe)...\n");
		
		VID_Shutdown();
		VID_Init();

		// Reset cinematic palette state after renderer restart
		cl.cinematicpalette_active = false;

		// Notify client that a re-prep is required for the new renderer instance
		cl.refresh_prepped = false;
		cl.force_refdef = true;

		/* vid_restart: Preserve hunk and mod_known[].
		   The map did not change — collision data and BSP model data
		   in the hunk are still valid. Only the GL context was destroyed
		   and recreated. CL_PrepRefresh will find all models cached in
		   mod_known[] (in globals_island, which survives the restart)
		   and re-register their textures without reloading from disk.
		   Clearing the hunk here would create corruption windows where
		   CM_HeadnodeForBox writes into reused memory during reload. */
		Mem_Zero(cl.model_clip, sizeof(cl.model_clip));

		// Reset input states, pump SDL events and re-grab input focus
		Key_MarkAllUp();
		IN_Update();
		GLimp_GrabInput(true);
	}
}

void 
VID_WriteScreenshot(int width, int height, int comp, const void* data)
{
	/* 
	 * Forward to the GFX Bridge if it supports screenshots. 
	 * On PC/Dreamcast, this usually triggers an async write or a TGA/PNG dump.
	 */
	Com_Printf("VID: Screenshot requested (%dx%d %dbpp)\n", width, height, comp * 8);
	// GFX_WriteScreenshot(width, height, comp, data); 
}

void 
VID_RequestRestart(ref_restart_t rs)
{
	vid_restart_state = rs;
}

void 
VID_Restart_f(void)
{
	vid_restart_state = RESTART_FULL;
}

void 
VID_Init(void)
{

#ifdef RENDERER_GL
	const char *default_renderer = "gl";
#else
	const char *default_renderer = "soft";
#endif

	vid_renderer = Cvar_Get("vid_renderer", default_renderer, CVAR_ARCHIVE);
	vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_displayrefreshrate = Cvar_Get("vid_displayrefreshrate", "-1", CVAR_ARCHIVE);

	Cmd_AddCommand("vid_restart", VID_Restart_f);

	// Makroncast: Initialize logical resolution to a safe default
	viddef.width = 640;
	viddef.height = 480;

	if (!GLimp_Init())
	{
		Com_Error(ERR_FATAL, "Couldn't initialize the graphics subsystem!\n");
	}

	VID_LoadRenderer(vid_renderer->string);
}

void 
VID_Shutdown(void)
{
	R_Shutdown();

	GLimp_Shutdown();
}
