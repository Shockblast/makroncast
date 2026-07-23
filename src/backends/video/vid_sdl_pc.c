#include "../bridge_video.h"
#include "header/ref.h"
#include <SDL2/SDL.h>

extern SDL_Window* window;

static SDL_GLContext gl_context = NULL;

qboolean Bridge_Vid_InitGraphics(vid_config_t *config)
{
	int flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL;

	// Set OpenGL attributes before window creation
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

	int render_flags = re.PrepareForWindow();
	if (render_flags != -1)
		flags |= render_flags;

	window = SDL_CreateWindow("Makroncast (PC)", 
							 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 
							 config->width, config->height, flags);

	if (!window)
	{
		Com_Printf("Bridge_Vid: Creating window failed: %s\n", SDL_GetError());
		return false;
	}

	// Create and bind OpenGL context
	gl_context = SDL_GL_CreateContext(window);
	if (!gl_context)
	{
		Com_Printf("Bridge_Vid: Creating OpenGL Context failed: %s\n", SDL_GetError());
		return false;
	}

	if (SDL_GL_MakeCurrent(window, gl_context) < 0)
	{
		Com_Printf("Bridge_Vid: Making OpenGL Context current failed: %s\n", SDL_GetError());
		return false;
	}

	if (!re.InitContext(window))
	{
		Com_Printf("Bridge_Vid: Renderer InitContext failed.\n");
		return false;
	}

	int drawable_w, drawable_h;
	SDL_GL_GetDrawableSize(window, &drawable_w, &drawable_h);
	Com_Printf("Bridge_Vid: Window Size: %dx%d | Drawable Size: %dx%d\n", config->width, config->height, drawable_w, drawable_h);

	return true;
}

void Bridge_Vid_ShutdownGraphics(void)
{
	if (window)
	{
		re.ShutdownContext();
		if (gl_context)
		{
			SDL_GL_DeleteContext(gl_context);
			gl_context = NULL;
		}
		SDL_DestroyWindow(window);
		window = NULL;
	}
}

qboolean Bridge_Vid_GetDesktopMode(int *pwidth, int *pheight)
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

void Bridge_Vid_GrabInput(qboolean grab) {
	if (window) {
		SDL_SetWindowGrab(window, grab ? SDL_TRUE : SDL_FALSE);
		SDL_SetRelativeMouseMode(grab ? SDL_TRUE : SDL_FALSE);
	}
}

float Bridge_Vid_GetRefreshRate(void) { return 60.0f; }
