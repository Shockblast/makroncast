/*
 * Makroncast - vid_sdl_dc.c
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
#include <SDL2/SDL_video.h>

#ifdef PLATFORM_DC
#include <dc/video.h>
extern void SDL_DC_ShowAskHz(SDL_bool value);
extern void SDL_DC_Default60Hz(SDL_bool value);

int8_t vid_check_cable(void)
{
	return 0; // Force CT_VGA (Progressive 640x480 @ 60Hz) to ensure host emulator stability and avoid interlacing GL errors.
}
#endif

/* Called from vid_sdl_common.c::Display_Init() before SDL_Init(SDL_INIT_VIDEO).
 * kosaio's SDL2-DC fork selects the video backend (OpenGL vs framebuffer) via
 * this runtime hint. Without it, DREAMCAST_CreateDevice() chooses the
 * software framebuffer path and GL_CreateContext stays NULL, making
 * SDL_CreateWindow fail on SDL_WINDOW_OPENGL. */
void Display_DC_PreInit(void)
{
#ifdef PLATFORM_DC
	SDL_SetHint(SDL_HINT_DC_VIDEO_MODE, "SDL_DC_OPENGL_VIDEO");
#endif
}

extern SDL_Window* window;
static float vid_refreshRate = -1.0f;
static SDL_GLContext gl_context = NULL;

qboolean Display_InitGraphics(vid_config_t *config)
{
#ifdef PLATFORM_DC
	SDL_DC_ShowAskHz(SDL_FALSE);
	SDL_DC_Default60Hz(SDL_TRUE);
#endif

	int flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_OPENGL;

	// Tell the renderer to prepare (e.g. set OpenGL attributes)
	int render_flags = R_PrepareForWindow();
	if (render_flags != -1)
		flags |= render_flags;

	Com_Printf("Video-Backend: Creating DC Window (%ix%i)\n", config->width, config->height);

	window = SDL_CreateWindow("Makroncast", 
                             SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, 
                             config->width, config->height, flags);

	if (!window)
	{
		Com_Printf("Video-Backend: Creating window failed: %s\n", SDL_GetError());
		return false;
	}

	// Create and bind OpenGL context
	gl_context = SDL_GL_CreateContext(window);

	if (!gl_context)
	{
		Com_Printf("Video-Backend: Creating OpenGL Context failed: %s\n", SDL_GetError());
		return false;
	}

	/* Initialize rendering context via renderer */
	if (!R_InitContext(window))
	{
		Com_Printf("Video-Backend: Renderer InitContext failed.\n");
		return false;
	}

	return true;
}

void Display_ShutdownGraphics(void)
{
	if (window)
	{
		R_ShutdownContext();
		if (gl_context)
		{
			SDL_GL_DeleteContext(gl_context);
			gl_context = NULL;
		}

		SDL_DestroyWindow(window);
		window = NULL;
	}
	vid_refreshRate = -1.0f;
}

float Display_GetRefreshRate(void)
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

qboolean Display_GetDesktopMode(int *pwidth, int *pheight)
{
	*pwidth = 640;
	*pheight = 480;
	return true;
}

void Display_GrabInput(qboolean grab) {}

void Display_SetVSync(qboolean enabled)
{
	/* GLdc via SDL on Dreamcast: vblank es HW (VGA 640x480@60Hz), sin
	 * intervalo configurable. No-op: R_IsVSyncActive() ya refleja r_vsync
	 * para el pacing de frame.c, el swap recorta a 60 de todos modos. */
	(void)enabled;
}
