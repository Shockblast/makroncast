#include "header/local.h"
#include <SDL2/SDL.h>

qboolean frame_active = false;

extern void GLimp_EndFrame(void);

void RI_PlatformBeginFrame(void)
{
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	frame_active = true;
}

void RI_EndRegistration(void)
{
}

/*
 * Swaps the buffers and shows the next frame.
 */
void RI_EndFrame(void)
{
	extern void R_SetGL2D(void);
	R_SetGL2D();       // Reset to 2D ortho mode with correct viddef dimensions
	R_ApplyGLBuffer(); // Ensure all 2D/UI elements are drawn before swapping
	GLimp_EndFrame();
	frame_active = false;
}

/*
 * Returns the address of a GL function.
 */
void *RI_GetProcAddress(const char* proc)
{
	return SDL_GL_GetProcAddress(proc); 
}

/*
 * Returns whether the vsync is enabled.
 */
qboolean RI_IsVSyncActive(void)
{
	return true;
}

/*
 * Prepares the video mode.
 */
int RI_PrepareForWindow(void)
{
	return SDL_WINDOW_OPENGL; 
}

/*
 * Enables or disables the vsync.
 */
void RI_SetVsync(void)
{
	SDL_GL_SetSwapInterval(1);
}

/*
 * Initializes the OpenGL context.
 */
int RI_InitContext(void* win)
{
	if (!win) return false;

	SDL_GLContext ctx = SDL_GL_CreateContext((SDL_Window*)win);

	if (!ctx) {
		Com_Printf("RI_InitContext: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
		return false;
	}

	SDL_GL_MakeCurrent((SDL_Window*)win, ctx);

	Com_Printf("PC Native OpenGL context initialized via SDL2 window\n");
	
	gl_config.major_version = 1;
	gl_config.minor_version = 2;
	
	return true;
}

/*
 * Fills the actual size of the drawable into width and height.
 */
void RI_GetDrawableSize(int* width, int* height)
{
	extern SDL_Window* window;
	if (window)
		SDL_GL_GetDrawableSize(window, width, height);
	else
	{
		*width = 640;
		*height = 480;
	}
}

/*
 * Texture management for PC (Native GL)
 */


void RI_ShutdownContext(void)
{
	qGL_ClearTextureMap();
}

int RI_GetFrameworkVersion(void)
{
	return 2; // SDL2
}
