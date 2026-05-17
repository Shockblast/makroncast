#include "../bridge_video.h"
#include "../bridge_gfx.h"
#include "header/ref.h"

/* Global state for the video system */
viddef_t viddef;
qboolean initSuccessful = false;

/* Globals for linker compatibility */
float glimp_refreshRate = 60.0f;
int target_w = 640;
int target_h = 480;

/*
==============================================================================
QUAKE II GLimp INTERFACE
These functions are called by the renderers (Ref) or the engine (VID).
They dispatch to the platform-specific Bridge.
==============================================================================
*/

qboolean GLimp_Init(void)
{
	if (!Bridge_Vid_Init()) return false;
	return Bridge_GFX_Init();
}

void GLimp_Shutdown(void)
{
	Bridge_GFX_Shutdown();
	Bridge_Vid_Shutdown();
}

qboolean GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight)
{
	vid_config_t config;
	config.width = *pwidth;
	config.height = *pheight;
	config.fullscreen = fullscreen;
	config.refresh_rate = 60.0f; // Default

	if (!Bridge_Vid_InitGraphics(&config))
	{
		initSuccessful = false;
		return false;
	}

	/* Update engine's viddef with final values */
	viddef.width = config.width;
	viddef.height = config.height;
	
	initSuccessful = true;
	return true;
}

void GLimp_ShutdownGraphics(void)
{
	Bridge_Vid_ShutdownGraphics();
	initSuccessful = false;
}

void GLimp_EndFrame(void)
{
	Bridge_GFX_EndScene();
	Bridge_Vid_SwapBuffers();
}

float GLimp_GetRefreshRate(void)
{
	return Bridge_Vid_GetRefreshRate();
}

qboolean GLimp_GetDesktopMode(int *pwidth, int *pheight)
{
	return Bridge_Vid_GetDesktopMode(pwidth, pheight);
}

void GLimp_AppActivate(qboolean active)
{
	Bridge_Vid_AppActivate(active);
}

void GLimp_GrabInput(qboolean grab)
{
	Bridge_Vid_GrabInput(grab);
}

int GLimp_GetFrameworkVersion(void) { return 2; }
