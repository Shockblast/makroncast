#include "header/local.h"
#include "../../../backends/bridge_gfx.h"

#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

void RI_PlatformBeginFrame(void)
{
	Bridge_GFX_BeginFrame();
}

void RI_EndRegistration(void)
{
}

void RI_EndFrame(void)
{
	R_ApplyGLBuffer();
	Bridge_GFX_EndFrame();
}

void RI_GetDrawableSize(int *width, int *height)
{
	Bridge_GFX_GetDrawableSize(width, height);
}

void *RI_GetProcAddress(const char* proc)
{
	/* Procurement of GL functions is now handled by the loader/bridge if needed,
	   but the engine still expects this to exist. */
	return NULL; 
}

qboolean RI_IsVSyncActive(void)
{
	return true;
}

void RI_SetVsync(void)
{
}

int RI_PrepareForWindow(void)
{
	/* Makroncast: Bridge handles windowing */
	return 0; 
}

int RI_InitContext(void* win)
{
	return Bridge_GFX_Init();
}

void RI_ShutdownContext(void)
{
	Bridge_GFX_Shutdown();
}

int RI_GetFrameworkVersion(void)
{
	return 1;
}

static qboolean GL_CheckExtension(const char *ext)
{
	const char *extensions = (const char *)glGetString(GL_EXTENSIONS);
	if (!extensions || !ext)
		return false;

	return (strstr(extensions, ext) != NULL);
}

void Arch_InitConfig(void)
{
	Com_Printf("\n\nConfiguring GFX Bridge (Unified GL1):\n");

	/* Feature Detection */
	gl_config.pointparameters = GL_CheckExtension("GL_ARB_point_parameters");
	gl_config.palettedtexture = GL_CheckExtension("GL_EXT_paletted_texture") || 
	                            GL_CheckExtension("GL_EXT_shared_texture_palette") ||
	                            GL_CheckExtension("GL_SHARED_TEXTURE_PALETTE_EXT");

	gl_config.anisotropic = GL_CheckExtension("GL_EXT_texture_filter_anisotropic");
	if (gl_config.anisotropic)
	{
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &gl_config.max_anisotropy);
	}

	gl_config.npottextures = GL_CheckExtension("GL_ARB_texture_non_power_of_two") || 
	                         GL_CheckExtension("GL_IMG_texture_npot"); // PVR Extension

	gl_config.multitexture = gl1_multitexture->value ? true : false;
	
	Com_Printf(" - Point parameters: %s\n", gl_config.pointparameters ? "Enabled" : "Disabled");
	Com_Printf(" - Paletted texture: %s\n", gl_config.palettedtexture ? "Enabled" : "Disabled");
	Com_Printf(" - Anisotropic: %s\n", gl_config.anisotropic ? "Enabled" : "Disabled");
	Com_Printf(" - NPOT textures: %s\n", gl_config.npottextures ? "Enabled" : "Disabled");
	Com_Printf(" - Multitexturing: %s\n", gl_config.multitexture ? "Enabled" : "Disabled");
}

void GL_Init(void)
{
	/* 
	 * Makroncast: Refresh-level GL initialization.
	 * Dynamic binding (Quake2-style) is NOT used here as we link
	 * directly to GL libraries on PC and Dreamcast.
	 */
}

void GL_Shutdown(void)
{
	/* Shutdown handled by Bridge_GFX_Shutdown */
}
