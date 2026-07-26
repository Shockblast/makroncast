/*
 * Makroncast - vid.c
 * 
 * 
 * Video API layer between the engine and the renderer.
 */

#include "../header/client.h"
#include "header/vid.h"
#include "header/ref.h"
#include <errno.h>

refexport_t re;
refimport_t ri;
viddef_t viddef;
cvar_t *vid_renderer;
cvar_t *vid_fullscreen;
cvar_t *vid_displayrefreshrate;
void VID_CheckChanges(void);
void VID_RequestRestart(ref_restart_t rs);
void VID_WriteScreenshot(int width, int height, int comp, const void* data);

int R_IsVSyncActive(void) { return 0; }

qboolean GLimp_GetDesktopMode(int *pwidth, int *pheight);

/*
==============================================================================

RENDERER WRAPPERS

These functions wrap the 're' (refexport_t) structure to provide a clean 
API for the engine.
==============================================================================
*/

void Draw_GetPicSize(int *w, int *h, const char *name)
{
	if (re.DrawGetPicSize)
		re.DrawGetPicSize(w, h, name);
}

void Draw_PicScaled(int x, int y, const char *pic, float factor)
{
	if (re.DrawPicScaled)
		re.DrawPicScaled(x, y, pic, factor);
}

void Draw_PicScaledCol(int x, int y, const char *pic, float factor, const float color[3])
{
	if (re.DrawPicScaledCol)
		re.DrawPicScaledCol(x, y, pic, factor, color);
	else
		Draw_PicScaled(x, y, pic, factor);
}

void Draw_StretchPic(int x, int y, int w, int h, const char *name)
{
	if (re.DrawStretchPic)
		re.DrawStretchPic(x, y, w, h, name);
}

void Draw_CharScaled(int x, int y, int num, float scale)
{
	if (re.DrawCharScaled)
		re.DrawCharScaled(x, y, num, scale);
}

void Draw_TileClear(int x, int y, int w, int h, const char *name)
{
	if (re.DrawTileClear)
		re.DrawTileClear(x, y, w, h, name);
}

void Draw_Fill(int x, int y, int w, int h, int c)
{
	if (re.DrawFill)
		re.DrawFill(x, y, w, h, c);
}

void Draw_FadeScreen(void)
{
	re.DrawFadeScreen();
}

void Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits)
{
	if (re.DrawStretchRaw)
		re.DrawStretchRaw(x, y, w, h, cols, rows, data, bits);
}

/* R_ wrappers */
void R_BeginRegistration(const char *map) { re.BeginRegistration(map); }
struct model_s *R_RegisterModel(const char *name) { return re.RegisterModel(name); }
struct image_s *R_RegisterSkin(const char *name) { return re.RegisterSkin(name); }
void R_SetSky(const char *name, float rotate, vec3_t axis) { re.SetSky(name, rotate, axis); }
void R_EndRegistration(void) { re.EndRegistration(); }
void R_RenderFrame(refdef_t *fd) { re.RenderFrame(fd); }
void R_SetPalette(const unsigned char *palette) { re.SetPalette(palette); }
void R_BeginFrame(float camera_separation) { re.BeginFrame(camera_separation); }
qboolean R_EndWorldRenderpass(void) { return re.EndWorldRenderpass(); }
void R_EndFrame(void)
{
	re.EndFrame();
	//Sys_DebugPrintf("VID: R_EndFrame returned control to Engine.\n");
}

struct image_s *Draw_FindPic(const char *name) { return re.DrawFindPic(name); }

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
	if (re.DrawCapturedBackground)
		re.DrawCapturedBackground(alpha, blur);
}

void Draw_LiveDitherOverlay(void)
{
	if (re.DrawLiveDitherOverlay)
		re.DrawLiveDitherOverlay();
}

void CaptureBackground(void)
{
	if (re.CaptureBackground)
		re.CaptureBackground();
}

void CaptureBackground_Cleanup(void)
{
	if (re.CaptureBackground_Cleanup)
		re.CaptureBackground_Cleanup();
}

/*
==============================================================================

VID MANAGEMENT

==============================================================================
*/

static qboolean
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
	refimport_t ri_local;

	Com_Printf("VID_LoadRenderer: Static linking to %s\n", name);

	ri_local.Sys_Error = Com_Error;
	ri_local.Cmd_AddCommand = Cmd_AddCommand;
	ri_local.Cmd_RemoveCommand = Cmd_RemoveCommand;
	ri_local.Cmd_Argc = Cmd_Argc;
	ri_local.Cmd_Argv = Cmd_Argv;
	ri_local.Cmd_ExecuteText = Cbuf_ExecuteText;
	ri_local.Com_VPrintf = Com_VPrintf;
	ri_local.FS_LoadFile = FS_LoadFile;
	ri_local.FS_FreeFile = FS_FreeFile;
	ri_local.FS_Gamedir = FS_Gamedir;
	ri_local.Cvar_Get = Cvar_Get;
	ri_local.Cvar_Set = Cvar_Set;
	ri_local.Cvar_SetValue = Cvar_SetValue;
	ri_local.Vid_GetModeInfo = (void *)VID_GetModeInfo;
	ri_local.Vid_MenuInit = VID_MenuInit;
	ri_local.Vid_WriteScreenshot = VID_WriteScreenshot;
	ri_local.GLimp_InitGraphics = GLimp_InitGraphics;
	ri_local.GLimp_GetDesktopMode = GLimp_GetDesktopMode;
	ri_local.Vid_RequestRestart = VID_RequestRestart;

	re = GetRefAPI(ri_local);

	if (re.api_version != API_VERSION)
	{
		Com_Error(ERR_FATAL, "Renderer has incompatible API version.");
	}

	if (!re.Init())
	{
		Com_Error(ERR_FATAL, "Renderer initialization failed.");
	}

	/* Update renderer's physical view size if supported */
	if (re.GetDrawableSize)
	{
		int w, h;
		re.GetDrawableSize(&w, &h);
		viddef.width = w;
		viddef.height = h;
		Com_Printf("VID_LoadRenderer: Physical drawable size synced: %dx%d\n", viddef.width, viddef.height);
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
		CPU_Memset(cl.model_clip, 0, sizeof(cl.model_clip));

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
	if (re.Shutdown)
	{
		re.Shutdown();
	}

	GLimp_Shutdown();
}
