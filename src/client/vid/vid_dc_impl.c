/*
 * Copyright (C) 2010 Yamagi Burmeister
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * This is the client side of the render backend, implemented for Dreamcast.
 *
 * =======================================================================
 */

#include <kos.h>
#include "../../common/header/common.h"
#include "header/ref.h"

float glimp_refreshRate = -1.0f;

static cvar_t *vid_displayrefreshrate;
static qboolean initSuccessful = false;

/*
 * Shuts the Dreamcast render backend down
 */
static void
ShutdownGraphics(void)
{
	// make sure that after vid_restart the refreshrate will be queried again.
	glimp_refreshRate = -1;
	initSuccessful = false;
}

/*
 * Initializes the video subsystem.
 */
qboolean
GLimp_Init(void)
{
	vid_displayrefreshrate = Cvar_Get("vid_displayrefreshrate", "-1", CVAR_ARCHIVE);

	Com_Printf("-------- vid initialization --------\n");
	Com_Printf("Dreamcast native video initialization\n");
	Com_Printf("------------------------------------\n\n");

	return true;
}

/*
 * Shuts the video subsystem down.
 */
void
GLimp_Shutdown(void)
{
	ShutdownGraphics();
}

/*
 * (Re)initializes the actual video mode.
 */
qboolean
GLimp_InitGraphics(int *pwidth, int *pheight)
{
	int width = *pwidth;
	int height = *pheight;

	// Dynamic resolution selection based on requested width
	if (width >= 640) {
		width = 640;
		height = 480;
		Com_Printf("GLimp: Setting 640x480 Mode\n");
	} else {
		width = 320;
		height = 240;
		Com_Printf("GLimp: Setting 320x240 Mode\n");
	}

	*pwidth = width;
	*pheight = height;

	int kos_mode = (width >= 640) ? DM_640x480 : DM_320x240;
	// Initialize video output for both Software and GLdc.
	// Use vid_set_mode instead of vid_init to avoid conflicting with GLdc's pvr_init.
	// PM_RGB565 is the standard Dreamcast pixel format.
	vid_set_mode(kos_mode, PM_RGB565);

	cvar_t *r_vsync = Cvar_Get("r_vsync", "1", 0);
	if (r_vsync) {
		// KOS/Dreamcast vsync control normally handled by pvr/vid
		// vid_wait_vbl(); etc.
	}

	/* Let renderer prepare things. */
	if (re.PrepareForWindow() == -1)
	{
		return false;
	}

	// CRITICAL: Set viddef BEFORE InitContext so RI_GetDrawableSize can read it
	viddef.width = width;
	viddef.height = height;

	/* Initialize rendering context. We pass a dummy pointer as window for native KOS. */
	if (!re.InitContext((void*)1)) 
	{
		return false;
	}

	// Verify the drawable size matches what we set
	int check_w, check_h;
	re.GetDrawableSize(&check_w, &check_h);

	Com_Printf("Drawable size: %ix%i\n", check_w, check_h);

	initSuccessful = true;

	return true;
}

/*
 * Shuts the graphics down.
 */
void
GLimp_ShutdownGraphics(void)
{
	ShutdownGraphics();
}

/*
 * Returns the current display refresh rate.
 */
float
GLimp_GetRefreshRate(void)
{
	if (vid_displayrefreshrate->value > -1 ||
			vid_displayrefreshrate->modified)
	{
		glimp_refreshRate = vid_displayrefreshrate->value;
		vid_displayrefreshrate->modified = false;
	}
	else if (glimp_refreshRate == -1)
	{
		glimp_refreshRate = 60; // Default for Dreamcast
	}

	return glimp_refreshRate;
}

int
GLimp_GetFrameworkVersion(void)
{
	return 1; // Native
}
