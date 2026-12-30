/*
 * Makroncast - vid_sdl_common.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "header/hal_video.h"
#include "../ref.h"
#include <SDL2/SDL.h>

#ifdef PLATFORM_DC
extern void Display_DC_PreInit(void);
#endif

SDL_Window* window = NULL;

qboolean Display_Init(void)
{
#ifdef RENDERER_PVR
	/* Native PVR renderer: no SDL video, no window. SDL stays for input only
	 * (joystick/events, initialized by in_sdl_dc.c). */
	if (!SDL_WasInit(SDL_INIT_JOYSTICK)) {
		SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_EVENTS);
	}
	return true;
#else
#ifdef PLATFORM_DC
	Display_DC_PreInit();
#endif

	if (!SDL_WasInit(SDL_INIT_VIDEO))
	{
		if (SDL_Init(SDL_INIT_VIDEO) == -1)
		{
			Com_Printf("Video-Backend: Couldn't init SDL video: %s.\n", SDL_GetError());
			return false;
		}
	}
	return true;
#endif
}

void Display_Shutdown(void)
{
#ifndef RENDERER_PVR
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
#endif
}

void Display_SwapBuffers(void)
{
#ifndef RENDERER_PVR
	if (window)
		SDL_GL_SwapWindow(window);
#endif
}

void Display_AppActivate(qboolean active) {}

/* Input stubs referenced by cl_keyboard.c (used on both platforms) */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
