#include "../bridge_video.h"
#include "header/ref.h"
#include <SDL2/SDL.h>
#include <SDL2/SDL_video.h>

#ifdef PLATFORM_DC
#include <dc/video.h>
#include <GL/glkos.h>
extern void SDL_DC_ShowAskHz(SDL_bool value);
extern void SDL_DC_Default60Hz(SDL_bool value);

int8_t vid_check_cable(void)
{
	return 0; // Force CT_VGA (Progressive 640x480 @ 60Hz) to ensure host emulator stability and avoid interlacing GL errors.
}
#endif

/* Called from vid_sdl_common.c::Bridge_Vid_Init() before SDL_Init(SDL_INIT_VIDEO).
 * kosaio's SDL2-DC fork selects the video backend (OpenGL vs framebuffer) via
 * this runtime hint. Without it, DREAMCAST_CreateDevice() chooses the
 * software framebuffer path and GL_CreateContext stays NULL, making
 * SDL_CreateWindow fail on SDL_WINDOW_OPENGL. */
void Bridge_Vid_DC_PreInit(void)
{
#ifdef PLATFORM_DC
	SDL_SetHint(SDL_HINT_DC_VIDEO_MODE, "SDL_DC_OPENGL_VIDEO");
#endif
}

extern SDL_Window* window;
static float vid_refreshRate = -1.0f;
static SDL_GLContext gl_context = NULL;

qboolean Bridge_Vid_InitGraphics(vid_config_t *config)
{
#ifdef PLATFORM_DC
	SDL_DC_ShowAskHz(SDL_FALSE);
	SDL_DC_Default60Hz(SDL_TRUE);
#endif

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

	// Create and bind OpenGL context
	gl_context = SDL_GL_CreateContext(window);

	if (!gl_context)
	{
		Com_Printf("Bridge_Vid: Creating OpenGL Context failed: %s\n", SDL_GetError());
		return false;
	}

#ifdef PLATFORM_DC
	// Re-apply GLdc config explicitly for consistency.
	// SDL2-DC may set different defaults (e.g. texture_twiddle=GL_FALSE).
	// glKosInitEx is reentrant and safe to call multiple times.
	{
		GLdcConfig glcfg;
		glKosInitConfig(&glcfg);
		glcfg.autosort_enabled = GL_FALSE;
		glcfg.fsaa_enabled = GL_FALSE;
		glcfg.texture_twiddle = GL_TRUE;
		glcfg.internal_palette_format = GL_RGBA4;
		glKosInitEx(&glcfg);
	}
#endif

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
