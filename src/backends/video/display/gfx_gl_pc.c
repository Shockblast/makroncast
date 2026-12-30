/*
 * Makroncast - gfx_gl_pc.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "header/hal_gfx.h"
#include "header/hal_video.h"
#include "../../../common/header/common.h"
#include "../vid.h"
#include <SDL2/SDL.h>
#include <GL/gl.h>
#include <stdio.h>

/* 
 * PC OpenGL implementation of the GFX Bridge 
 */

qboolean GFX_Init(void) {
	Sys_DebugPrintf("GFX: Initializing OpenGL PC Backend...\n");
	return true;
}

static qboolean retro_tex_init = false;
extern void qGL_ClearTextureMap(void);
static void Bridge_SetGL2D(void);

/* Set each frame by the GL renderer (R_SetPerspective) when the view is
 * submerged. Used by GFX_EndFrame to apply the software waterwarp. */
qboolean gfx_underwater = false;

extern cvar_t *gl_waterwarp;
extern cvar_t *gl_waterwarp_method;

/* Software waterwarp (gl_waterwarp_method 1): draws the upscaled frame as a
 * grid of quads whose vertex positions are displaced by a traveling sine
 * wave. Mirrors the removed soft renderer's D_WarpScreen per-pixel wave. */
static void DrawWaterWarpGrid(float scale_x, float scale_y, float su, float tv,
                              float time, float amp)
{
	enum { WW_GRID = 24 };
	const float wave_k = 12.0f; /* wave frequency across the screen */

	for (int gy = 0; gy < WW_GRID; gy++)
	{
		for (int gx = 0; gx < WW_GRID; gx++)
		{
			float px0 = (float)gx / WW_GRID;
			float px1 = (float)(gx + 1) / WW_GRID;
			float py0 = (float)gy / WW_GRID;
			float py1 = (float)(gy + 1) / WW_GRID;

			float x0 = -scale_x + (2.0f * scale_x) * px0;
			float x1 = -scale_x + (2.0f * scale_x) * px1;
			float y0 = -scale_y + (2.0f * scale_y) * py0;
			float y1 = -scale_y + (2.0f * scale_y) * py1;

			/* Per-corner displacement: columns bend with row phase, rows
			 * bend with column phase (same cross pattern as D_WarpScreen). */
			float dx00 = amp * sinf(time + py0 * wave_k);
			float dy00 = amp * sinf(time + px0 * wave_k);
			float dx01 = amp * sinf(time + py0 * wave_k);
			float dy01 = amp * sinf(time + px1 * wave_k);
			float dx10 = amp * sinf(time + py1 * wave_k);
			float dy10 = amp * sinf(time + px0 * wave_k);
			float dx11 = amp * sinf(time + py1 * wave_k);
			float dy11 = amp * sinf(time + px1 * wave_k);

			float u0 = su * px0, u1 = su * px1;
			float v0 = tv * py0, v1 = tv * py1;

			glBegin(GL_QUADS);
				glTexCoord2f(u0, v0); glVertex2f(x0 + dx00, y0 + dy00);
				glTexCoord2f(u1, v0); glVertex2f(x1 + dx01, y0 + dy01);
				glTexCoord2f(u1, v1); glVertex2f(x1 + dx11, y1 + dy11);
				glTexCoord2f(u0, v1); glVertex2f(x0 + dx10, y1 + dy10);
			glEnd();
		}
	}
}

void GFX_BeginFrame(void) {
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

qboolean r_skip_upscaler_this_frame = false;

void GFX_EndFrame(void) {
	/* MAKRONCAST RETRO UPSCALING (PC ONLY) */
	int win_w, win_h;
	extern SDL_Window* window;

	if (r_skip_upscaler_this_frame) {
		r_skip_upscaler_this_frame = false;
		if (window) SDL_GL_SwapWindow(window);
		return;
	}

	// 1. SAVE ALL CURRENT OPENGL STATES to prevent corrupting the engine's internal state cacher
	GLint prev_active_texture = GL_TEXTURE0;
	GLint prev_client_active_texture = GL_TEXTURE0;
	glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active_texture);
	glGetIntegerv(GL_CLIENT_ACTIVE_TEXTURE, &prev_client_active_texture);

	glActiveTexture(GL_TEXTURE0);
	GLint prev_tex0 = 0;
	glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex0);
	GLboolean prev_tex2d_enabled = glIsEnabled(GL_TEXTURE_2D);

	GLint prev_viewport[4];
	glGetIntegerv(GL_VIEWPORT, prev_viewport);

	GLboolean prev_scissor_enabled = glIsEnabled(GL_SCISSOR_TEST);

	GLboolean prev_color_mask[4];
	glGetBooleanv(GL_COLOR_WRITEMASK, prev_color_mask);

	glMatrixMode(GL_PROJECTION);
	glPushMatrix();
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix();

	// 2. APPLY OUR TEMPORARY POST-PROCESSING STATES
	Bridge_SetGL2D(); // Ensure we are in ortho mode for the blit

	if (window)
		SDL_GL_GetDrawableSize(window, &win_w, &win_h);
	else {
		win_w = viddef.width;
		win_h = viddef.height;
	}

	glActiveTexture(GL_TEXTURE0);
	glClientActiveTexture(GL_TEXTURE0);

	glBindTexture(GL_TEXTURE_2D, 999999); // Use reserved ID

	extern cvar_t *vid_smooth;
	GLint filter = (vid_smooth && vid_smooth->value != 0) ? GL_LINEAR : GL_NEAREST;
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);

	if (!retro_tex_init) {
		byte *black = (byte *)Z_TagMalloc(1024 * 1024 * 3, TAG_RENDERER);
		if (black) {
			Mem_Zero(black, 1024 * 1024 * 3);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 1024, 0, GL_RGB, GL_UNSIGNED_BYTE, black);
			Z_Free(black);
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 1024, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
		}
		retro_tex_init = true;
	}

	glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, viddef.width, viddef.height);

	glViewport(0, 0, win_w, win_h);
	glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
	glDisable(GL_SCISSOR_TEST);

	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(-1, 1, -1, 1, -1, 1);
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();

	glEnable(GL_TEXTURE_2D);
	
	float target_aspect = (float)viddef.width / (float)viddef.height;
	float win_aspect = (float)win_w / (float)win_h;
	float scale_x = 1.0f, scale_y = 1.0f;
	
	if (win_aspect > target_aspect) scale_x = target_aspect / win_aspect;
	else scale_y = win_aspect / target_aspect;

	float su = (float)viddef.width / 1024.0f;
	float tv = (float)viddef.height / 1024.0f;

	/* Software waterwarp (method 1): draw the copied frame onto a displaced
	 * sine grid instead of a single quad, reproducing the removed soft
	 * renderer's per-pixel D_WarpScreen distortion. PC-only (Dreamcast's
	 * GFX_EndFrame just swaps buffers, so it keeps method 0's frustum skew). */
	if (gfx_underwater && gl_waterwarp && gl_waterwarp->value
		&& gl_waterwarp_method && (int)gl_waterwarp_method->value == 1)
	{
		DrawWaterWarpGrid(scale_x, scale_y, su, tv,
			SDL_GetTicks() * 0.0015f, 0.012f * gl_waterwarp->value);
	}
	else
	{
		glBegin(GL_QUADS);
			glTexCoord2f(0,  0);  glVertex2f(-scale_x, -scale_y);
			glTexCoord2f(su, 0);  glVertex2f( scale_x, -scale_y);
			glTexCoord2f(su, tv); glVertex2f( scale_x,  scale_y);
			glTexCoord2f(0,  tv); glVertex2f(-scale_x,  scale_y);
		glEnd();
	}

	// 3. RESTORE ALL OPENGL STATES to their original values
	glMatrixMode(GL_PROJECTION);
	glPopMatrix();
	glMatrixMode(GL_MODELVIEW);
	glPopMatrix();

	glViewport(prev_viewport[0], prev_viewport[1], prev_viewport[2], prev_viewport[3]);

	if (prev_scissor_enabled) {
		glEnable(GL_SCISSOR_TEST);
	} else {
		glDisable(GL_SCISSOR_TEST);
	}

	glColorMask(prev_color_mask[0], prev_color_mask[1], prev_color_mask[2], prev_color_mask[3]);

	// Restore active textures and enable states
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, prev_tex0);
	if (prev_tex2d_enabled) {
		glEnable(GL_TEXTURE_2D);
	} else {
		glDisable(GL_TEXTURE_2D);
	}

	glActiveTexture(prev_active_texture);
	glClientActiveTexture(prev_client_active_texture);

	SDL_GL_SwapWindow(window);
}

void GFX_GetDrawableSize(int *width, int *height) {
	extern int target_w, target_h;
	extern SDL_Window* window;
	int win_w = 640, win_h = 480;

	if (window) SDL_GL_GetDrawableSize(window, &win_w, &win_h);

	if (target_h > 0 && win_h > 0) {
		float aspect = (float)win_w / (float)win_h;
		target_w = (int)(target_h * aspect);
		*width = target_w;
		*height = target_h;
	} else {
		*width = 640;
		*height = 480;
	}
}

void GFX_GetPhysicalSize(int *w, int *h) {
	extern SDL_Window* window;
	if (window) {
		SDL_GL_GetDrawableSize(window, w, h);
	} else {
		*w = 640;
		*h = 480;
	}
}

void GFX_Shutdown(void) {
	retro_tex_init = false;
	qGL_ClearTextureMap();
	Sys_DebugPrintf("GFX: Shutting down PC OpenGL Backend.\n");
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
	 * On PC, we mostly use this to update internal caches 
	 * or if we had a palette-based shader.
	 */
}

void GFX_DrawWorld(void *world_data) {
	/* To be implemented by the specific renderer call */
}

void GFX_DrawEntity(void *ent_data) {
	/* To be implemented by the specific renderer call */
}

void qGL_ClearTextureMap(void) {
	/* No-op on PC OpenGL backend */
}

static void Bridge_SetGL2D(void) {
	/* 
	 * Set up ortho projection for 2D blitting 
	 * Yamagi-style 1:1 mapping
	 */
	glViewport(0, 0, viddef.width, viddef.height);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();
	glOrtho(0, viddef.width, viddef.height, 0, -1, 1);
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();
}
