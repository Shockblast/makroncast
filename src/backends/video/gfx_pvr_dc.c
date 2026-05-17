#include "../bridge_gfx.h"
#include <GL/gl.h>
#include <GL/glu.h>
#include <GL/glkos.h>
#include <GL/glext.h>
#include <ramcast.h>
#include <stdio.h>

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

#include <dc/pvr.h>

extern uint16_t pal_rgb565[256];
static int pvr_tex_w, pvr_tex_h;
static void *pvr_tex_ptr = NULL;
static int pvr_pages_allocated = 0;

void *Bridge_GFX_InitSoftwareBuffer(int width, int height) {
	pvr_tex_w = 512; // Power of two
	pvr_tex_h = 256; 
	
	if (width > 512 || height > 256) {
		pvr_tex_w = 1024;
		pvr_tex_h = 512;
	}

	pvr_pages_allocated = 1; // Double buffering managed by caller or bridge?
	
	if (pvr_tex_ptr) pvr_mem_free(pvr_tex_ptr);
	
	pvr_tex_ptr = pvr_mem_malloc(pvr_tex_w * pvr_tex_h * 2 * pvr_pages_allocated);
	return pvr_tex_ptr;
}

void Bridge_GFX_ShutdownSoftwareBuffer(void *buffer) {
	if (pvr_tex_ptr) {
		pvr_mem_free(pvr_tex_ptr);
		pvr_tex_ptr = NULL;
	}
}

qboolean Bridge_GFX_Init(void) {
	Sys_DebugPrintf("GFX: Initializing Dreamcast GLDC Backend...\n");
	
	GLdcConfig config;
	glKosInitConfig(&config);

	config.texture_twiddle = GL_FALSE;           // Disabled to fix UV scrambling
	config.internal_palette_format = GL_RGBA8;   // Match engine data for consistency
	config.autosort_enabled = GL_FALSE;          // We use standard GL depth sorting

	glKosInitEx(&config);
	return true;
}

void Bridge_GFX_Shutdown(void) {
	Sys_DebugPrintf("GFX: Shutting down GLDC Backend.\n");
	glKosShutdown();
}

void Bridge_GFX_BeginFrame(void) {
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void Bridge_GFX_EndFrame(void) {
	extern void R_ApplyGLBuffer(void);
	R_ApplyGLBuffer(); // Ensure all 2D/UI elements are drawn before swapping
	glKosSwapBuffers();
}

void Bridge_GFX_GetDrawableSize(int *width, int *height) {
	*width = viddef.width;
	*height = viddef.height;
}

void Bridge_GFX_SetBlend(gfx_blend_t mode) {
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

void Bridge_GFX_SetCull(gfx_cull_t mode) {
	if (mode == GFX_CULL_NONE) {
		glDisable(GL_CULL_FACE);
	} else {
		glEnable(GL_CULL_FACE);
		glCullFace((mode == GFX_CULL_FRONT) ? GL_FRONT : GL_BACK);
	}
}

void Bridge_GFX_SetDepth(qboolean test, qboolean write) {
	if (test) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
	glDepthMask(write ? GL_TRUE : GL_FALSE);
}

void Bridge_GFX_SetScissor(int x, int y, int w, int h) {
	if (w > 0 && h > 0) {
		glEnable(GL_SCISSOR_TEST);
		glScissor(x, y, w, h);
	} else {
		glDisable(GL_SCISSOR_TEST);
	}
}

gfx_tex_handle_t Bridge_GFX_Tex_Upload(void *data, int w, int h, int bytes_per_pixel, gfx_filter_t filter) {
	static GLuint sw_tex = 0;

	if (bytes_per_pixel == 1) {
		/* Software Renderer Path: 8bpp -> RGB565 Upload using GLDC */
		if (!sw_tex) glGenTextures(1, &sw_tex);

		glBindTexture(GL_TEXTURE_2D, sw_tex);
		
		/* 
		 * SH-4 Store Queue Optimization:
		 * We use ramcast to upload directly to the pre-allocated PVR buffer 
		 * and then tell GLDC to use that pointer.
		 */
		Mem_Upload8to16(pvr_tex_ptr, data, w, h, pvr_tex_w, pal_rgb565);
		
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, pvr_tex_ptr);
		
		GLint filter_mode = (filter == GFX_TEX_NEAREST) ? GL_NEAREST : GL_LINEAR;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter_mode);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter_mode);
		
		return (gfx_tex_handle_t)sw_tex;
	}

	return 0;
}

void Bridge_GFX_Tex_Bind(gfx_tex_handle_t tex) {
	glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
}

void Bridge_GFX_Tex_Free(gfx_tex_handle_t tex) {
	GLuint gl_tex = (GLuint)tex;
	glDeleteTextures(1, &gl_tex);
}

void Bridge_GFX_BeginScene(void) {
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void Bridge_GFX_EndScene(void) {
	/* GLdc optimized swap */
	glKosSwapBuffers();
}

void Bridge_GFX_SetPalette(const uint32_t *pal256) {
	/* 
	 * Update the hardware shared palette bank 0.
	 * GLdc handles the PVR palette RAM upload via glColorTableEXT.
	 * We use GL_SHARED_TEXTURE_PALETTE_8_KOS to target the 256-color palette bank.
	 */
	glColorTableEXT(GL_SHARED_TEXTURE_PALETTE_8_KOS, GL_RGBA8, 256, GL_RGBA, GL_UNSIGNED_BYTE, pal256);
}

void Bridge_GFX_DrawQuad2D(int x, int y, int w, int h, float s1, float t1, float s2, float t2, uint32_t color) {
	/* Standard GL 2D Projection for GLDC */
	glDisable(GL_DEPTH_TEST);
	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glLoadIdentity();
	glOrtho(0, viddef.width, viddef.height, 0, -1, 1);
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();
	glLoadIdentity();

	glBegin(GL_QUADS);
	glColor4ub((color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF, (color >> 24) & 0xFF);
	glTexCoord2f(s1, t1); glVertex2i(x, y);
	glTexCoord2f(s2, t1); glVertex2i(x + w, y);
	glTexCoord2f(s2, t2); glVertex2i(x + w, y + h);
	glTexCoord2f(s1, t2); glVertex2i(x, y + h);
	glEnd();

	glMatrixMode(GL_PROJECTION);
	glPopMatrix();
	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();
	glEnable(GL_DEPTH_TEST);
}

void Bridge_GFX_DrawWorld(void *world_data) {
	/* Native SH-4 vertex transformation goes here */
}

void Bridge_GFX_DrawEntity(void *ent_data) {
	/* Model rendering using GLDC */
}
