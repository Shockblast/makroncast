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
static SDL_Window* window = NULL;
static qboolean initSuccessful = false;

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

qboolean
GLimp_InitGraphics(int fullscreen, int *pwidth, int *pheight)
{
	int width = *pwidth;
	int height = *pheight;
	int flags = 0;

	// Makroncast: Force windowed mode for PC OpenGL
	flags |= SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;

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

void GLimp_EndFrame(void) {
	if (window)
		SDL_GL_SwapWindow(window);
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

float GLimp_GetRefreshRate(void) { return 60.0f; }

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
int GLimp_GetFrameworkVersion(void) { return 2; }

/* Maple/DC Specific globals that shouldn't be in PC but are used in common code */
int joy_current_lbls = 0;
qboolean joy_altselector_pressed = false;
