/*
 * vid_null.c
 * 
 * Null video backend for testing/headless mode.
 * Satisfies the GLimp_ and VID_ interface requirements without real video.
 */

#include "../../client/header/client.h"
#include "header/ref.h"

// Define the global refimport instance
refimport_t ri;

/*
 * GLimp_Init
 * Initialize the graphics system.
 */
qboolean GLimp_Init(void)
{
	Com_Printf("VID_Null: GLimp_Init called.\n");
	return true;
}

/*
 * GLimp_Shutdown
 * Shutdown the graphics system.
 */
void GLimp_Shutdown(void)
{
	Com_Printf("VID_Null: GLimp_Shutdown called.\n");
}

/*
 * GLimp_InitGraphics
 * Initialize the GL graphics context (simulated).
 */
qboolean GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight)
{
	Com_Printf("VID_Null: GLimp_InitGraphics called.\n");
	*pwidth = 640;
	*pheight = 480;
	return true;
}

/*
 * GLimp_ShutdownGraphics
 * Shutdown the GL graphics context.
 */
void GLimp_ShutdownGraphics(void)
{
	Com_Printf("VID_Null: GLimp_ShutdownGraphics called.\n");
}

/*
 * GLimp_GetDesktopMode
 * Get the current desktop resolution.
 */
qboolean GLimp_GetDesktopMode(int *pwidth, int *pheight)
{
	*pwidth = 640;
	*pheight = 480;
	return true;
}

/*
 * GLimp_GetFrameworkVersion
 * Returns the framework version (simulated SDL version usually).
 */
int GLimp_GetFrameworkVersion(void)
{
	return 0; // 0 or whatever version ref_gl/soft expects, likely just needs to match
}

/*
 * GLimp_EndFrame
 * Called at the end of the frame.
 */
void GLimp_EndFrame(void)
{
	// Do nothing
}

/*
 * GLimp_GetRefreshRate
 * Returns the current refresh rate (stubbed).
 */
float GLimp_GetRefreshRate(void)
{
	return 60.0f;
}

/* 
 * Stubs for potentially other missing functions if the renderer links directly 
 * to SDL symbols, but usually Ref exports handle that. 
 * These satisfy 'vid.c' calls to GLimp_*.
 */
