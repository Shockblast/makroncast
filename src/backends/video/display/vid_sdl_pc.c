/*
 * Makroncast - vid_sdl_pc.c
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
#include <GL/gl.h>

extern SDL_Window* window;

static SDL_GLContext gl_context = NULL;

qboolean Display_InitGraphics(vid_config_t *config)
{
	int flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_OPENGL;

	// Set OpenGL attributes before window creation
	SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
	SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
	SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

	int render_flags = R_PrepareForWindow();
	if (render_flags != -1)
		flags |= render_flags;

	window = SDL_CreateWindow("Makroncast (PC)", 
							 SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 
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

	if (SDL_GL_MakeCurrent(window, gl_context) < 0)
	{
		Com_Printf("Video-Backend: Making OpenGL Context current failed: %s\n", SDL_GetError());
		return false;
	}

	if (!R_InitContext(window))
	{
		Com_Printf("Video-Backend: Renderer InitContext failed.\n");
		return false;
	}

	int drawable_w, drawable_h;
	SDL_GL_GetDrawableSize(window, &drawable_w, &drawable_h);
	Com_Printf("Video-Backend: Window Size: %dx%d | Drawable Size: %dx%d\n", config->width, config->height, drawable_w, drawable_h);

	return true;
}

void Display_ShutdownGraphics(void)
{
	if (window)
	{
		R_ShutdownContext();
		/* Drain in-flight work and disarm vsync while the old
		 * context/drawable are still alive, then unbind before
		 * delete. NVIDIA's vsync wait (drmSyncobjTimelineWait)
		 * wedges (~5s/frame, black screen) on windows recreated
		 * after a vsync-armed teardown; Mesa tolerates it.
		 * R_InitContext re-arms per r_vsync via Display_SetVSync. */
		glFinish();
		SDL_GL_SetSwapInterval(0);
		SDL_GL_MakeCurrent(window, NULL);
		if (gl_context)
		{
			SDL_GL_DeleteContext(gl_context);
			gl_context = NULL;
		}
		SDL_DestroyWindow(window);
		window = NULL;
	}
}

qboolean Display_GetDesktopMode(int *pwidth, int *pheight)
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

void Display_GrabInput(qboolean grab) {
	if (window) {
		SDL_SetWindowGrab(window, grab ? SDL_TRUE : SDL_FALSE);
		SDL_SetRelativeMouseMode(grab ? SDL_TRUE : SDL_FALSE);
	}
}

void Display_SetVSync(qboolean enabled)
{
	if (!window || !gl_context)
	{
		return;
	}

	if (SDL_GL_SetSwapInterval(enabled ? 1 : 0) < 0)
	{
		Com_Printf("Video-Backend: SDL_GL_SetSwapInterval(%d) failed: %s\n",
			enabled ? 1 : 0, SDL_GetError());
	}
}

float Display_GetRefreshRate(void)
{
	extern cvar_t *vid_displayrefreshrate;
	SDL_DisplayMode mode;

	if (vid_displayrefreshrate &&
		(vid_displayrefreshrate->value > -1 || vid_displayrefreshrate->modified))
	{
		vid_displayrefreshrate->modified = false;
		return vid_displayrefreshrate->value;
	}

	if (window)
	{
		if (SDL_GetWindowDisplayMode(window, &mode) == 0 && mode.refresh_rate > 0)
		{
			return (float)mode.refresh_rate;
		}
	}

	if (SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.refresh_rate > 0)
	{
		return (float)mode.refresh_rate;
	}

	return 60.0f;
}
