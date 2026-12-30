/*
 * Makroncast - vid_main.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "header/hal_video.h"
#include "header/hal_gfx.h"
#include "../ref.h"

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
	/* Makroncast: Only initialize the video/window subsystem here.
	 * GFX/GLDC initialization (GFX_Init / glKosInitEx) is deferred
	 * until RI_InitContext(), which is called after SDL_CreateWindow().
	 * Calling GFX_Init() here would cause a double glKosInitEx() crash
	 * on Dreamcast because SDL_CreateWindow with SDL_WINDOW_OPENGL already
	 * triggers GLDC initialization internally via GPF-SDL2. */
	return Display_Init();
}

void GLimp_Shutdown(void)
{
	GFX_Shutdown();
	Display_Shutdown();
}

qboolean GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight)
{
	vid_config_t config;
	config.width = *pwidth;
	config.height = *pheight;
	config.fullscreen = fullscreen;
	config.refresh_rate = 60.0f; // Default

	if (!Display_InitGraphics(&config))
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
	Display_ShutdownGraphics();
	initSuccessful = false;
}

float GLimp_GetRefreshRate(void)
{
	return Display_GetRefreshRate();
}

qboolean GLimp_GetDesktopMode(int *pwidth, int *pheight)
{
	return Display_GetDesktopMode(pwidth, pheight);
}

void GLimp_AppActivate(qboolean active)
{
	Display_AppActivate(active);
}

void GLimp_GrabInput(qboolean grab)
{
	Display_GrabInput(grab);
}

int GLimp_GetFrameworkVersion(void) { return 2; }
