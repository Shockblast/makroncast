#include "../hal_video.h"
#include "../../client/vid/header/ref.h"
#include <SDL2/SDL.h>

#ifdef PLATFORM_DC
extern void Display_DC_PreInit(void);
#include "../hal_gfx.h"
#endif

SDL_Window* window = NULL;

qboolean Display_Init(void)
{
#ifdef PLATFORM_DC
	Display_DC_PreInit();
	
	// Reserve 1MB of PVR VRAM for the soft renderer staging buffer.
	// This must happen BEFORE glKosInitEx (triggered by SDL_GL_CreateContext).
	// GLdc will see 1MB less available VRAM and adjust its pool accordingly.
	GFX_ReserveVRAM(1024 * 512 * 2);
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

void Display_Shutdown(void)
{
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void Display_SwapBuffers(void)
{
	if (window)
		SDL_GL_SwapWindow(window);
}

void Display_AppActivate(qboolean active) {}

/* Input stubs referenced by cl_keyboard.c (used on both platforms) */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
