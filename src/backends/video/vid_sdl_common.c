#include "../bridge_video.h"
#include "header/ref.h"
#include <SDL2/SDL.h>

#ifdef PLATFORM_DC
extern void Bridge_Vid_DC_PreInit(void);
#include "../bridge_gfx.h"
#endif

SDL_Window* window = NULL;

qboolean Bridge_Vid_Init(void)
{
#ifdef PLATFORM_DC
	Bridge_Vid_DC_PreInit();
	
	// Reserve 1MB of PVR VRAM for the soft renderer staging buffer.
	// This must happen BEFORE glKosInitEx (triggered by SDL_GL_CreateContext).
	// GLdc will see 1MB less available VRAM and adjust its pool accordingly.
	Bridge_GFX_ReserveVRAM(1024 * 512 * 2);
#endif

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
