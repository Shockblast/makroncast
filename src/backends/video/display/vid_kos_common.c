/*
 * Makroncast - vid_kos_common.c
 *
 * Dreamcast video-common for the Maple/no-SDL branch (WITH_SDL2=no).
 * Mirrors vid_sdl_common.c minus SDL: no window, no SDL video init.
 * Display_InitGraphics and friends live in vid_kos_dc.c (F4, GLdc
 * direct) / vid_pvr_dc.c (native PVR, already SDL-free).
 */

#include "header/hal_video.h"
#include "../ref.h"

qboolean Display_Init(void)
{
	/* No video subsystem to bring up here. PVR inits in its backend;
	 * GLdc comes up in vid_kos_dc.c Display_InitGraphics, mirroring
	 * the SDL path where SDL_CreateWindow did it. */
	return true;
}

void Display_Shutdown(void)
{
}

void Display_SwapBuffers(void)
{
#ifndef RENDERER_PVR
	/* F4 (vid_kos_dc.c). On PVR this is owned by vid_pvr_dc.c and ends
	 * up in GFX_EndFrame -> PVR_EndFrame. */
#endif
}

void Display_AppActivate(qboolean active) { (void)active; }

/* Input stubs referenced by cl_keyboard.c (same as vid_sdl_common.c) */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
