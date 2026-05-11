#include "../bridge_video.h"
#include "header/ref.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_video.h>

extern SDL_Window* window;
static float vid_refreshRate = -1.0f;

qboolean Bridge_Vid_InitGraphics(vid_config_t *config)
{
	int flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL;

	// Tell the renderer to prepare (e.g. set OpenGL attributes)
	int render_flags = re.PrepareForWindow();
	if (render_flags != -1)
		flags |= render_flags;

	Com_Printf("Bridge_Vid: Creating DC Window (%ix%i)\n", config->width, config->height);

	window = SDL_CreateWindow("Makroncast", 
                             SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 
                             config->width, config->height, flags);

	if (!window)
	{
		Com_Printf("Bridge_Vid: Creating window failed: %s\n", SDL_GetError());
		return false;
	}

	/* Initialize rendering context via renderer */
	if (!re.InitContext(window))
	{
		Com_Printf("Bridge_Vid: Renderer InitContext failed.\n");
		return false;
	}

	return true;
}

void Bridge_Vid_ShutdownGraphics(void)
{
	if (window)
	{
		re.ShutdownContext();
		SDL_DestroyWindow(window);
		window = NULL;
	}
	vid_refreshRate = -1.0f;
}

float Bridge_Vid_GetRefreshRate(void)
{
	extern cvar_t *vid_displayrefreshrate;
	if (vid_displayrefreshrate && (vid_displayrefreshrate->value > -1 || vid_displayrefreshrate->modified))
	{
		vid_refreshRate = vid_displayrefreshrate->value;
		vid_displayrefreshrate->modified = false;
	}
	else if (vid_refreshRate == -1)
	{
		vid_refreshRate = 60.0f; 
	}

	return vid_refreshRate;
}

qboolean Bridge_Vid_GetDesktopMode(int *pwidth, int *pheight)
{
	*pwidth = 640;
	*pheight = 480;
	return true;
}

void Bridge_Vid_GrabInput(qboolean grab) {}
