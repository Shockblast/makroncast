/*
 * Makroncast - glimp_sdl2.c
 * 
 * [Native Makroncast Module]
 * 
 * This is the client side of the PC render backend using SDL2.
 * It implements the GLimp_* interface required by the Video API.
 */

#include "../../common/header/common.h"
#include "header/ref.h"
#include <SDL2/SDL.h>

float glimp_refreshRate = -1.0f;
SDL_Window* window = NULL;
qboolean initSuccessful = false;

qboolean
GLimp_Init(void)
{
	if (!SDL_WasInit(SDL_INIT_VIDEO))
	{
		if (SDL_Init(SDL_INIT_VIDEO) == -1)
		{
			Com_Printf("GLimp_Init: Couldn't init SDL video: %s.\n", SDL_GetError());
			return false;
		}
	}
	return true;
}

void
GLimp_Shutdown(void)
{
	if (window)
	{
		SDL_DestroyWindow(window);
		window = NULL;
	}
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void GLimp_EndFrame(void) {
	if (window)
		SDL_GL_SwapWindow(window);
}

int GLimp_GetFrameworkVersion(void) { return 2; }

#ifndef __sh__
/* Maple/DC Specific globals that shouldn't be in PC but are used in common code */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
#endif
