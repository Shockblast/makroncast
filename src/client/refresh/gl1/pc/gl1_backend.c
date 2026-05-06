#include "../header/local.h"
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
static SDL_GLContext gl_ctx = NULL;

int RI_InitContext(void* win)
{
	if (!win) return false;

	if (gl_ctx) {
		SDL_GL_DeleteContext(gl_ctx);
		gl_ctx = NULL;
	}

	gl_ctx = SDL_GL_CreateContext((SDL_Window*)win);

	if (!gl_ctx) {
		Com_Printf("RI_InitContext: SDL_GL_CreateContext failed: %s\n", SDL_GetError());
		return false;
	}

	SDL_GL_MakeCurrent((SDL_Window*)win, gl_ctx);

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

	if (gl_ctx) {
		SDL_GL_DeleteContext(gl_ctx);
		gl_ctx = NULL;
	}
}

int RI_GetFrameworkVersion(void)
{
	return 2; // SDL2
}

/*
 * Checks if a specific OpenGL extension is supported.
 */
static qboolean GL_CheckExtension(const char *ext)
{
	if (!gl_config.extensions_string || !ext)
		return false;

	return (strstr(gl_config.extensions_string, ext) != NULL);
}

void Arch_InitConfig(void)
{
	Com_Printf("\n\nConfiguring for PC (Native OpenGL):\n");

	/* Point parameters */
	gl_config.pointparameters = GL_CheckExtension("GL_ARB_point_parameters");
	Com_Printf(" - Point parameters: %s\n", gl_config.pointparameters ? "Enabled" : "Disabled");

	/* Paletted texture - Usually disabled on modern PC */
	gl_config.palettedtexture = GL_CheckExtension("GL_EXT_paletted_texture") || GL_CheckExtension("GL_EXT_shared_texture_palette");
	Com_Printf(" - Paletted texture: %s\n", gl_config.palettedtexture ? "Enabled" : "Disabled");

	/* Anisotropic */
	gl_config.anisotropic = GL_CheckExtension("GL_EXT_texture_filter_anisotropic");
	if (gl_config.anisotropic)
	{
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &gl_config.max_anisotropy);
	}

	Com_Printf(" - Anisotropic: %s\n", gl_config.anisotropic ? "Enabled" : "Disabled");

	/* Non power of two textures */
	gl_config.npottextures = GL_CheckExtension("GL_ARB_texture_non_power_of_two");
	Com_Printf(" - Non power of two textures: %s\n", gl_config.npottextures ? "Okay" : "Fallback");

	/* Multitexturing - Standard in OpenGL 1.3+ */
	gl_config.multitexture = gl1_multitexture->value ? true : false;
	Com_Printf(" - Multitexturing: %s\n", gl_config.multitexture ? "Okay" : "Disabled");

	/* Lightmap copies - Not needed on PC but kept for engine state parity */
	gl_config.lightmapcopies = (gl_config.multitexture && gl1_lightmapcopies->value) ? true : false;
	
	/* Discard framebuffer - Only for tile-based mobile/embedded GPUs */
	Com_Printf(" - Discard framebuffer: Disabled\n");
}
