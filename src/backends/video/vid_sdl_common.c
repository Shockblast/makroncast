#include "../bridge_video.h"
#include "header/ref.h"
#include <SDL2/SDL.h>

SDL_Window* window = NULL;

extern void Bridge_Vid_DC_PreInit(void);

qboolean Bridge_Vid_Init(void)
{
	Bridge_Vid_DC_PreInit();

	if (!SDL_WasInit(SDL_INIT_VIDEO))
	{
		if (SDL_Init(SDL_INIT_VIDEO) == -1)
		{
			Com_Printf("Bridge_Vid: Couldn't init SDL video: %s.\n", SDL_GetError());
			return false;
		}
	}
	return true;
}

void Bridge_Vid_Shutdown(void)
{
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void Bridge_Vid_SwapBuffers(void)
{
	if (window)
		SDL_GL_SwapWindow(window);
}

void Bridge_Vid_AppActivate(qboolean active) {}

/* Input stubs referenced by cl_keyboard.c (used on both platforms) */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
