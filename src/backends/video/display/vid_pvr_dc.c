/*
 * Makroncast - vid_pvr_dc.c
 *
 * Dreamcast video driver for the native PVR renderer. Replaces vid_sdl_dc.c
 * when BUILD_TYPE=pvr. No SDL window, no GL context: the display is driven
 * directly by PVR_Backend_Init (vid_init + pvr_init) and the frame swap by
 * GFX_EndFrame -> PVR_EndFrame. Fixed 640x480 RGB565, cable-aware.
 */

#include "header/hal_video.h"
#include "../pvr/pvr_local.h"
#include "../ref.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

extern viddef_t viddef;

qboolean Display_InitGraphics(vid_config_t *config)
{
	/* PVR display/init already done in PVR_Backend_Init (called from R_Init /
	 * GFX_Init). Only report the fixed native mode. */
	config->width = 640;
	config->height = 480;
	viddef.width = 640;
	viddef.height = 480;
	return true;
}

void Display_ShutdownGraphics(void)
{
	/* handled by GFX_Shutdown -> PVR_Backend_Shutdown */
}

void Display_SwapBuffers(void)
{
	/* handled by GFX_EndFrame -> PVR_EndFrame (pvr_scene_finish) */
}

float Display_GetRefreshRate(void)
{
	return 60.0f;
}

qboolean Display_GetDesktopMode(int *pwidth, int *pheight)
{
	*pwidth = 640;
	*pheight = 480;
	return true;
}

void Display_GrabInput(qboolean grab) { (void)grab; }

void Display_SetVSync(qboolean enabled)
{
	/* PVR nativo: pvr_scene_finish sincroniza a 60Hz HW. No-op. */
	(void)enabled;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */