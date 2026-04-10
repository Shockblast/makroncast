/*
 * Makroncast - vid.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Video API layer between the engine and the renderer.
 * Optimized for Dreamcast:
 * - Static linking of the Refresher API (replaces dynamic library loading).
 * - Optimized resolution hand-off via viddef.
 * - Screenshot hooks preserved for future RAM-capture (Menu BG effects).
 * - Simplified renderer management for a single-binary environment.
 */

#include "header/client.h"
#include "header/vid.h"
#include <errno.h>

// Screenshots logic
// ----------------

/*
 * Writes a screenshot. 
 * Currently simplified for Dreamcast. Disk-writing (SD) is disabled to save 
 * binary space, but the structure is preserved for future In-Memory screen 
 * captures (e.g., for background blur effects in the main menu).
 */
void 
VID_WriteScreenshot(int width, int height, int comp, const void* data)
{
	Com_Printf("VID_WriteScreenshot: Disk capture is disabled on Dreamcast.\n");
	Com_Printf("Hook preserved for future Memory-to-Texture effects (Menu BG).\n");
	
	/* 
	 * TODO [Makroncast Aesthetics Phase]: 
	 * Implement Framebuffer Copy to PVR Texture here for menu dither/blur.
	 */
}

/*
 * Returns informations about the given mode.
 * Optimized for Dreamcast to use dynamic viddef instead of fixed macros.
 */
static qboolean
VID_GetModeInfo(int *width, int *height)
{
	if (viddef.width > 0 && viddef.height > 0) 
	{
		*width = viddef.width;
		*height = viddef.height;
	} 
	else 
	{
		// Default fallback for Dreamcast 
		*width = 320;
		*height = 240;
	}

	return true;
}

/*
=====================================================================

RENDERER MANAGEMENT (Statically Linked)

=====================================================================
*/

// Forward declare the GetRefAPI function from the statically linked renderer (GLdc or Software).
refexport_t GetRefAPI(refimport_t ri);

// Global console variables
cvar_t *vid_gamma;
cvar_t *vid_fullscreen;
cvar_t *vid_renderer;

// Global video state, used throughout the client
viddef_t viddef;

// Struct with the pointers exported by the renderer
refexport_t	re;

// Is a renderer loaded and active?
qboolean ref_active = false;

// Renderer restart type requested
ref_restart_t restart_state = RESTART_FULL;

static void
VID_RequestRestart(ref_restart_t rs)
{
	restart_state = rs;
}

static void
VID_Restart_f(void)
{
	restart_state = RESTART_FULL;
}

/*
 * Shuts the renderer down.
 */
static void
VID_ShutdownRenderer(void)
{
	if (ref_active)
	{
		re.Shutdown();
		GLimp_ShutdownGraphics();
		memset(&re, 0, sizeof(re));
		CL_ClearTEntModels();
	}

	ref_active = false;
}

/*
 * Loads and initializes the statically linked renderer.
 * On Dreamcast, we don't load dynamic libraries (.so/.dll). 
 * We call GetRefAPI directly.
 */
static qboolean
VID_LoadRenderer(void)
{
	refimport_t ri;

	VID_ShutdownRenderer();

	Com_Printf("----- refresher initialization (static) -----\n");
	Com_Printf("Initializing Makroncast direct-linked renderer interface...\n");

	// Fill in the struct exported to the renderer
	ri.Cmd_AddCommand = Cmd_AddCommand;
	ri.Cmd_Argc = Cmd_Argc;
	ri.Cmd_Argv = Cmd_Argv;
	ri.Cmd_ExecuteText = Cbuf_ExecuteText;
	ri.Cmd_RemoveCommand = Cmd_RemoveCommand;
	ri.Com_VPrintf = Com_VPrintf;
	ri.Cvar_Get = Cvar_Get;
	ri.Cvar_Set = Cvar_Set;
	ri.Cvar_SetValue = Cvar_SetValue;
	ri.FS_FreeFile = FS_FreeFile;
	ri.FS_Gamedir = FS_Gamedir;
	ri.FS_LoadFile = FS_LoadFile;
	ri.GLimp_InitGraphics = GLimp_InitGraphics;
	ri.Sys_Error = Com_Error;
	ri.Vid_GetModeInfo = VID_GetModeInfo;
	ri.Vid_MenuInit = VID_MenuInit;
	ri.Vid_WriteScreenshot = VID_WriteScreenshot;
	ri.Vid_RequestRestart = VID_RequestRestart;

	// Call the direct API instead of using Sys_LoadLibrary
	re = GetRefAPI(ri);

	ref_active = true;

	// Compatibility checks
	if (re.api_version != API_VERSION)
	{
		Com_Printf("Renderer error: incompatible api_version %d!\n", re.api_version);
		VID_ShutdownRenderer();
		return false;
	}
	else if (re.framework_version != GLimp_GetFrameworkVersion())
	{
		Com_Printf("Renderer error: incompatible framework_version %d!\n", re.framework_version);
		VID_ShutdownRenderer();
		return false;
	}

	if (!re.Init())
	{
		VID_ShutdownRenderer();
		Com_Printf("ERROR: Initializing Dreamcast rendering backend failed.\n");
		Com_Printf("------------------------------------\n\n");
		return false;
	}

	Key_MarkAllUp();

	Com_Printf("Successfully initialized Makroncast rendering backend.\n");
	Com_Printf("------------------------------------\n\n");

	return true;
}

void
VID_CheckChanges(void)
{
	ref_restart_t rs;

	if (restart_state == RESTART_UNDEF)
	{
		if (vid_fullscreen->modified)
			rs = RESTART_FULL;
		else
			rs = RESTART_NO;
	} 
	else 
	{
		rs = restart_state;
		restart_state = RESTART_NO;
	}

	if (rs == RESTART_FULL)
	{
		S_StopAllSounds();
		cl.refresh_prepped = false;
		cl.cinematicpalette_active = false;
		cls.disable_screen = true;

		if(!VID_LoadRenderer())
		{
			Com_Printf("ERROR: Loading renderer failed.\n");
		}

		cls.disable_screen = false;
	}

	if (rs == RESTART_PARTIAL)
	{
		cl.refresh_prepped = false;
	}
}

void
VID_Init(void)
{
	vid_gamma = Cvar_Get("vid_gamma", "1.0", CVAR_ARCHIVE);
	vid_fullscreen = Cvar_Get("vid_fullscreen", "0", CVAR_ARCHIVE);
	vid_renderer = Cvar_Get("vid_renderer", "gl1", CVAR_ARCHIVE);

	Cmd_AddCommand("vid_restart", VID_Restart_f);
	Cmd_AddCommand("vid_listmodes", VID_ListModes_f);
	Cmd_AddCommand("r_listmodes", VID_ListModes_f);

	if (!GLimp_Init())
	{
		Com_Error(ERR_FATAL, "Couldn't initialize the Dreamcast graphics subsystem!\n");
	}

	VID_CheckChanges();
}

void
VID_Shutdown(void)
{
	VID_ShutdownRenderer();
	GLimp_Shutdown();
}

/*
=====================================================================

REFRESH API WRAPPERS

=====================================================================
*/

void R_BeginRegistration(const char *map) { if (ref_active) re.BeginRegistration(map); }
struct model_s* R_RegisterModel(const char *name) { if (ref_active) return re.RegisterModel(name); return NULL; }
struct image_s* R_RegisterSkin(const char *name) { if (ref_active) return re.RegisterSkin(name); return NULL; }
void R_SetSky(const char *name, float rotate, vec3_t axis) { if (ref_active) re.SetSky(name, rotate, axis); }
void R_EndRegistration(void) { if (ref_active) re.EndRegistration(); }
void R_RenderFrame(refdef_t *fd) { if (ref_active) re.RenderFrame(fd); }
struct image_s* Draw_FindPic(const char *name) { if (ref_active) return re.DrawFindPic(name); return NULL; }
void Draw_GetPicSize(int *w, int *h, const char *name) { if (ref_active) re.DrawGetPicSize(w, h, name); }
void Draw_StretchPic(int x, int y, int w, int h, const char *name) { if (ref_active) re.DrawStretchPic(x, y, w, h, name); }
void Draw_PicScaled(int x, int y, const char *pic, float factor) { if (ref_active) re.DrawPicScaled(x, y, pic, factor); }
void Draw_CharScaled(int x, int y, int num, float scale) { if (ref_active) re.DrawCharScaled(x, y, num, scale); }
void Draw_TileClear(int x, int y, int w, int h, const char *name) { if (ref_active) re.DrawTileClear(x, y, w, h, name); }
void Draw_Fill(int x, int y, int w, int h, int c) { if (ref_active) re.DrawFill(x, y, w, h, c); }
void Draw_FadeScreen(void) { if (ref_active) re.DrawFadeScreen(); }
void Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits) { if (ref_active) re.DrawStretchRaw(x, y, w, h, cols, rows, data, bits); }
void R_SetPalette(const unsigned char *palette) { if (ref_active) re.SetPalette(palette); }
void R_BeginFrame(float camera_separation) { if (ref_active) re.BeginFrame(camera_separation); }
qboolean R_EndWorldRenderpass(void) { if(ref_active) return re.EndWorldRenderpass(); return false; }
void R_EndFrame(void) { if(ref_active) re.EndFrame(); }
qboolean R_IsVSyncActive(void) { if (ref_active) return re.IsVSyncActive(); return false; }
