#include "header/hal_gfx.h"
#include <dc/pvr.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <GL/glkos.h>
#include <GL/glext.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include "../../../backends/hal_ram.h"

/* Hold the video state (from Yamagi Quake II) */
typedef struct {
	int height;
	int width;
} viddef_t;

extern viddef_t viddef;

#ifndef GL_SHARED_TEXTURE_PALETTE_8_KOS
#define GL_SHARED_TEXTURE_PALETTE_8_KOS 0x8033
#endif

#ifndef GL_SHARED_TEXTURE_PALETTE_EXT
#define GL_SHARED_TEXTURE_PALETTE_EXT GL_SHARED_TEXTURE_PALETTE_8_KOS
#endif

#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif

extern void glColorTableEXT(GLenum target, GLenum internalFormat, GLsizei width, GLenum format, GLenum type, const GLvoid *table);

/* 
 * Dreamcast GLDC implementation of the GFX Bridge 
 */

/* Set each frame by the GL renderer (R_SetPerspective) when the view is
 * submerged. The DC backend does not apply the software mesh warp (GL
 * frustum skew is used), but the symbol is still referenced by shared code. */
qboolean gfx_underwater = false;

static qboolean gl_initialized = false;
static void *g_reserved_vram = NULL;

/* ── VRAM Pre-Reservation (two-phase init) ── */

void *GFX_ReserveVRAM(size_t size) {
#ifdef PLATFORM_DC
	if (!g_reserved_vram) {
		g_reserved_vram = pvr_mem_malloc(size);
		if (g_reserved_vram)
			Sys_DebugPrintf("GFX: Reserved %zu bytes PVR VRAM\n", size);
	}
#endif
	return g_reserved_vram;
}

void GFX_ReleaseVRAM(void) {
#ifdef PLATFORM_DC
	if (g_reserved_vram) {
		pvr_mem_free(g_reserved_vram);
		g_reserved_vram = NULL;
		Sys_DebugPrintf("GFX: Released reserved PVR VRAM\n");
	}
#endif
}

void *GFX_GetReservedVRAM(void) {
	return g_reserved_vram;
}

qboolean GFX_Init(void) {
	Sys_DebugPrintf("GFX: Initializing Dreamcast GLDC Backend...\n");
	
	// GLdc is already initialized and configured by SDL_GL_CreateContext
	// with the correct options (autosort_enabled = GL_FALSE, internal_palette_format = GL_RGBA4).
	// Re-initializing it here by shutting it down would crash SDL2's context!
	
	gl_initialized = true;
	return true;
}

void GFX_Shutdown(void) {
	Sys_DebugPrintf("GFX: Shutting down GLDC Backend.\n");
	gl_initialized = false;
	// glKosShutdown is handled by SDL_GL_DeleteContext in vid_sdl_dc.c.
	// Calling it here would double-shutdown the PVR driver.
}

void GFX_BeginFrame(void) {
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void GFX_EndFrame(void) {
	extern void R_ApplyGLBuffer(void);
	R_ApplyGLBuffer(); // Ensure all 2D/UI elements are drawn before swapping
	glKosSwapBuffers();
}

void GFX_GetDrawableSize(int *width, int *height) {
	*width = viddef.width;
	*height = viddef.height;
}

void GFX_SetBlend(gfx_blend_t mode) {
	switch (mode) {
		case GFX_BLEND_NONE:
			glDisable(GL_BLEND);
			break;
		case GFX_BLEND_ALPHA:
			glEnable(GL_BLEND);
			glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			break;
		case GFX_BLEND_ADD:
			glEnable(GL_BLEND);
			glBlendFunc(GL_ONE, GL_ONE);
			break;
		case GFX_BLEND_FILTER:
			glEnable(GL_BLEND);
			glBlendFunc(GL_DST_COLOR, GL_ZERO);
			break;
		case GFX_BLEND_PUNCHTHROUGH:
			glEnable(GL_ALPHA_TEST);
			glAlphaFunc(GL_GREATER, 0.5f);
			glDisable(GL_BLEND);
			break;
	}
}

void GFX_SetCull(gfx_cull_t mode) {
	if (mode == GFX_CULL_NONE) {
		glDisable(GL_CULL_FACE);
	} else {
		glEnable(GL_CULL_FACE);
		glCullFace((mode == GFX_CULL_FRONT) ? GL_FRONT : GL_BACK);
	}
}

void GFX_SetDepth(qboolean test, qboolean write) {
	if (test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
	glDepthMask(write ? GL_TRUE : GL_FALSE);
}

void GFX_SetScissor(int x, int y, int w, int h) {
	if (w > 0 && h > 0) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(x, y, w, h);
	} else {
		glDisable(GL_SCISSOR_TEST);
	}
}

void GFX_SetPalette(const uint32_t *pal256) {
	/* 
	 * Update the hardware shared palette bank 0.
	 * GLdc handles the PVR palette RAM upload via glColorTableEXT.
	 * We use GL_SHARED_TEXTURE_PALETTE_8_KOS to target the 256-color palette bank.
	 */
	if (!gl_initialized) {
		return;
	}

	glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_8_KOS, GL_RGBA8, 256, GL_RGBA, GL_UNSIGNED_BYTE, pal256);
}

void GFX_DrawWorld(void *world_data) {
	/* Native SH-4 vertex transformation goes here */
}

void GFX_DrawEntity(void *ent_data) {
	/* Model rendering using GLDC */
}
