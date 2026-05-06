#define QGL_NO_STUBS
#include <kos.h>
#include "../../common/header/common.h"

#include "../header/local.h"
#include <GL/gl.h>
#include <GL/glkos.h>
#include <dc/video.h>



int RI_PrepareForWindow(void)
{
	return 0; // Success
}

int RI_InitContext(void* win)
{
	GLdcConfig config;
	glKosInitConfig(&config);

	config.texture_twiddle = GL_FALSE;           // Disabled to fix UV scrambling
	config.internal_palette_format = GL_RGBA8;   // Match engine data for consistency
	config.autosort_enabled = GL_FALSE;          // We use standard GL depth sorting

	glKosInitEx(&config);

	
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
	return 1; // Success
}

void RI_ShutdownContext(void)
{
	qGL_ClearTextureMap();
	glKosShutdown();
}

#include <SDL2/SDL.h>
extern SDL_Window* window;

void RI_GetDrawableSize(int* width, int* height)
{
	if (window)
	{
		SDL_GL_GetDrawableSize(window, width, height);
	}
	else
	{
		*width = viddef.width;
		*height = viddef.height;
	}
}

void RI_SetVsync(void)
{
}

qboolean RI_IsVSyncActive(void)
{
	return true;
}

void RI_EndFrame(void)
{
	R_ApplyGLBuffer(); // Ensure all 2D/UI elements are drawn before swapping
	glKosSwapBuffers();
}

void RI_EndRegistration(void)
{
}

void RI_PlatformBeginFrame(void)
{
}

void *RI_GetProcAddress (const char* proc)
{
	return NULL;
}

int RI_GetFrameworkVersion()
{
	return 1;
}

void Arch_InitConfig(void)
{
	Com_Printf("\n\nConfiguring for GLdc/Dreamcast:\n");
	
	/* Point parameters - Not supported by GLdc */
	gl_config.pointparameters = false;
	Com_Printf(" - Point parameters: Disabled\n");

	/* Paletted texture - Supported by GLdc */
	gl_config.palettedtexture = true; 
	Com_Printf(" - Paletted texture: Enabled\n");

	/* Anisotropic - Not supported */
	gl_config.anisotropic = false;
	gl_config.max_anisotropy = 0.0;
	Com_Printf(" - Anisotropic: Failed\n");

	/* Non power of two textures - Supported by PVR */
	gl_config.npottextures = true; 
	Com_Printf(" - Non power of two textures: Okay\n");

	/* Multitexturing - Supported by GLdc (2 units) */
	gl_config.multitexture = gl1_multitexture->value ? true : false;
	Com_Printf(" - Multitexturing: %s\n", gl_config.multitexture ? "Okay" : "Disabled");

	/* Lightmap copies */
	gl_config.lightmapcopies = (gl_config.multitexture && gl1_lightmapcopies->value) ? true : false;
	Com_Printf(" - Lightmap copies: %s\n", gl_config.lightmapcopies ? "Okay" : "Disabled");

	/* Discard framebuffer - Not explicitly needed on Dreamcast via extension */
	Com_Printf(" - Discard framebuffer: Disabled\n");
}
