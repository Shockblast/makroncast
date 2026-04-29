/*
 * Makroncast - glimp_sdl2_pc.c
 * 
 * [Native Makroncast Module]
 * 
 * PC-specific implementation of the SDL2 video backend.
 */

#include "../../common/header/common.h"
#include "header/ref.h"
#include <SDL2/SDL.h>

extern SDL_Window* window;
extern qboolean initSuccessful;

qboolean
GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight)
{
	int width = *pwidth;
	int height = *pheight;
	int flags = 0;

	// Makroncast: Force windowed mode for PC OpenGL
	flags |= SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL;

	// Set OpenGL attributes before window creation
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 1);
	SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

	int render_flags = re.PrepareForWindow();
	if (render_flags != -1)
		flags |= render_flags;

	window = SDL_CreateWindow("Makroncast (PC)", 
							 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 
							 width, height, flags);

	if (!window)
	{
		Com_Printf("GLimp: Creating window failed: %s\n", SDL_GetError());
		return false;
	}

	if (!re.InitContext(window))
	{
		return false;
	}

	SDL_GL_GetDrawableSize(window, &width, &height);
	Com_Printf("GLimp_InitGraphics: Drawable Size: %dx%d -> Engine 640x480\n", width, height);

	// Makroncast PC: Force 640x480 logical resolution for the engine
	viddef.width = 640;
	viddef.height = 480;

	{
		extern viddef_t vid;
		vid.width = width;
		vid.height = height;
		Com_Printf("GLimp_InitGraphics: vid global sync to %dx%d\n", vid.width, vid.height);
	}

	initSuccessful = true;

	return true;
}

void
GLimp_ShutdownGraphics(void)
{
	if (window)
	{
		re.ShutdownContext();
		SDL_DestroyWindow(window);
		window = NULL;
	}
}

qboolean
GLimp_GetDesktopMode(int *pwidth, int *pheight)
{
	SDL_DisplayMode mode;

	if (SDL_GetDesktopDisplayMode(0, &mode) == 0)
	{
		*pwidth = mode.w;
		*pheight = mode.h;
		return true;
	}

	*pwidth = 640;
	*pheight = 480;

	return false;
}

void GLimp_AppActivate(qboolean active) {}

void GLimp_GrabInput(qboolean grab) {
	if (window) SDL_SetWindowGrab(window, grab ? SDL_TRUE : SDL_FALSE);
}

float GLimp_GetRefreshRate(void) { return 60.0f; }
