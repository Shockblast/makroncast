/*
 * Makroncast - glimp_sdl2_dc.c
 * 
 * [Native Makroncast Module]
 * 
 * This is the client side of the Dreamcast render backend using SDL2.
 * It implements the GLimp_* interface required by the Video API.
 * 
 * Based on Yamagi Quake II's glimp_sdl2.c, optimized for Dreamcast.
 */

#include "../../common/header/common.h"
#include "header/ref.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_video.h>

extern SDL_Window* window;
extern qboolean initSuccessful;

/*
 * Shuts the SDL render backend down
 */
static void
ShutdownGraphics(void)
{
	if (window)
	{
		SDL_DestroyWindow(window);
		window = NULL;
	}

	glimp_refreshRate = -1;
	initSuccessful = false;
}

/*
 * (Re)initializes the actual video mode.
 */
qboolean
GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight)
{
	int width = *pwidth;
	int height = *pheight;
	int flags = 0;

	// On Dreamcast, we always want fullscreen behavior
	// even if the engine asks for windowed.
	flags |= SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL;

	// Tell the renderer to prepare (e.g. set OpenGL attributes)
	int render_flags = re.PrepareForWindow();
	if (render_flags != -1)
	{
		flags |= render_flags;
	}

	Com_Printf("GLimp: Creating SDL Window (%ix%i)\n", width, height);

	window = SDL_CreateWindow("Makroncast", 
                             SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 
                             width, height, flags);

	if (!window)
	{
		Com_Printf("GLimp: Creating window failed: %s\n", SDL_GetError());
		return false;
	}

	/* Initialize rendering context. */
	if (!re.InitContext(window))
	{
		Com_Printf("GLimp: Renderer InitContext failed.\n");
		return false;
	}

	// Update viddef so the engine knows the final resolution
	viddef.width = width;
	viddef.height = height;

	Com_Printf("GLimp: Video initialization successful.\n");
	initSuccessful = true;

	return true;
}

/*
 * Shuts the graphics down.
 */
void
GLimp_ShutdownGraphics(void)
{
	if (window)
	{
		re.ShutdownContext();
		ShutdownGraphics();
	}
}

/*
 * Returns the current display refresh rate.
 */
float
GLimp_GetRefreshRate(void)
{
	extern cvar_t *vid_displayrefreshrate;
	if (vid_displayrefreshrate && (vid_displayrefreshrate->value > -1 || vid_displayrefreshrate->modified))
	{
		glimp_refreshRate = vid_displayrefreshrate->value;
		vid_displayrefreshrate->modified = false;
	}
	else if (glimp_refreshRate == -1)
	{
		glimp_refreshRate = 60.0f; // Standard for Dreamcast
	}

	return glimp_refreshRate;
}

/*
 * Detect current desktop mode (Stub for DC)
 */
qboolean
GLimp_GetDesktopMode(int *pwidth, int *pheight)
{
	*pwidth = 640;
	*pheight = 480;
	return true;
}

void GLimp_AppActivate(qboolean active) {}
void GLimp_GrabInput(qboolean grab) {}
