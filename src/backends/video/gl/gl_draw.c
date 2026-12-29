/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Drawing of all images that are not textures
 *
 * =======================================================================
 */

#include "header/local.h"

image_t *draw_chars;
int gl_raw_texnum;

// Cinematic dimension trackers (must be globally declared inside file to reset across vid_restart)
static int draw_last_8_w = 0, draw_last_8_h = 0;
static int draw_last_16_w = 0, draw_last_16_h = 0;
static byte *vid_buffer_indexed = NULL;
static size_t vid_buffer_indexed_size = 0;
static byte *vid_buffer_rgb = NULL;
#ifdef PLATFORM_DC
static size_t vid_buffer_rgb_size = 0;
#endif

void R_DrawResetCinematicTrackers(void)
{
	draw_last_8_w = 0;
	draw_last_8_h = 0;
	draw_last_16_w = 0;
	draw_last_16_h = 0;
}

void R_DrawFreeCinematicBuffer(void)
{
	if (vid_buffer_indexed)
	{
		Z_Free(vid_buffer_indexed);
		vid_buffer_indexed = NULL;
	}
	vid_buffer_indexed_size = 0;

	if (vid_buffer_rgb)
	{
		Z_Free(vid_buffer_rgb);
		vid_buffer_rgb = NULL;
	}

	R_DrawResetCinematicTrackers();
}

extern qboolean scrap_dirty;
void Scrap_Upload(void);

void
Draw_InitLocal(void)
{
	/* load console characters */
	draw_chars = R_FindPic("conchars", (findimage_t)R_FindImage);
	if (!draw_chars)
	{
		Com_Error(ERR_FATAL, "%s: Couldn't load pics/conchars.pcx",
			__func__);
	}

	/* Initialize UI atlas (if enabled and available) */
	R_CheckAtlasCvar();

	if (r_ui_atlas && r_ui_atlas->value)
	{
		R_InitAtlas("pics/ui_atlas.def");
	}
}

/*
==================
R_CheckAtlasCvar

Prints a message when r_ui_atlas is toggled mid-game.
Called every frame from R_DrawGetPicSize.
==================
*/
void R_CheckAtlasCvar(void)
{
	if (r_ui_atlas && r_ui_atlas->modified)
	{
		Com_Printf("r_ui_atlas changed to %s - requires vid_restart to take effect.\n", r_ui_atlas->value ? "ON" : "OFF");
		r_ui_atlas->modified = false;
	}
}

/*
==============================================================================

BARS AND BOXES

==============================================================================
*/

image_t *
R_DrawFindPic(const char *name)
{
	R_CheckAtlasCvar();
	return R_FindPic(name, (findimage_t)R_FindImage);
}

void
R_DrawGetPicSize(int *w, int *h, const char *pic)
{
	const image_t *gl;

	R_CheckAtlasCvar();

	gl = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!gl)
	{
		*w = *h = -1;
		return;
	}

	*w = gl->width;
	*h = gl->height;
}

void
R_DrawCharScaled(int x, int y, int num, float scale)
{
	int row, col;
	float frow, fcol, size, scaledSize;

	num &= 255;

	if ((num & 127) == 32)
	{
		return; /* space */
	}

	if (y <= -8)
	{
		return; /* totally off screen */
	}

	row = num >> 4;
	col = num & 15;

	frow = row * 0.0625f;
	fcol = col * 0.0625f;
	size = 0.0625f;

	scaledSize = 8 * scale;

	if (scrap_dirty)
	{
		Scrap_Upload();
	}

	// Makroncast: Ensure depth test is off for console/text characters
	glDisable(GL_DEPTH_TEST);
	R_UpdateGLBuffer(buf_2d, draw_chars->texnum, 0, 0, 1);

	/* derive texture coords from the image, so this also works
	   if the font ended up inside the scrap texture */
	R_Buffer2DQuad(x, y, x + scaledSize, y + scaledSize,
		draw_chars->sl + fcol * (draw_chars->sh - draw_chars->sl),
		draw_chars->tl + frow * (draw_chars->th - draw_chars->tl),
		draw_chars->sl + (fcol + size) * (draw_chars->sh - draw_chars->sl),
		draw_chars->tl + (frow + size) * (draw_chars->th - draw_chars->tl));
}

/* Row text (see Draw_StringRow in vid.c): plain per-char loop on GL --
 * no TA state cost here, pixels identical by construction. */
void
R_DrawStringRow(int x, int y, const char *s, int n, float scale, int adv, int xor)
{
	int i;

	if (!s || n <= 0)
		return;

	for (i = 0; i < n; i++)
	{
		R_DrawCharScaled(x, y, s[i] ^ xor, scale);
		x += adv;
	}
}

void
R_DrawStretchPic(int x, int y, int w, int h, const char *pic)
{
	image_t *gl;

	gl = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!gl)
	{
		Com_Printf("%s(): Can't find pic: %s\n", __func__, pic);
		return;
	}

	if (scrap_dirty)
	{
		Scrap_Upload();
	}

	// Makroncast: Flush and disable depth for direct stretch calls (often used for backgrounds)
	R_ApplyGLBuffer();
	glDisable(GL_DEPTH_TEST);

	R_UpdateGLBuffer(buf_2d, gl->texnum, 0, 0, 1);

	R_Buffer2DQuad(x, y, x + w, y + h,
		gl->sl, gl->tl, gl->sh, gl->th);
	
	R_ApplyGLBuffer();
	glEnable(GL_DEPTH_TEST);
}

void
R_DrawPicScaled(int x, int y, const char *pic, float factor)
{
	image_t *gl;

	gl = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!gl)
	{
		Com_Printf("%s(): Can't find pic: %s\n", __func__, pic);
		return;
	}

	if (scrap_dirty)
	{
		Scrap_Upload();
	}

	if (gl->texnum == TEXNUM_SCRAPS)
	{
		R_UpdateGLBuffer(buf_2d, TEXNUM_SCRAPS, 0, 0, 1);
		R_Buffer2DQuad(x, y, x + gl->width * factor, y + gl->height * factor,
			gl->sl, gl->tl, gl->sh, gl->th);
		return;
	}

	// Makroncast: Flush the 2D buffer before direct GL calls to preserve order
	R_ApplyGLBuffer();

	R_Bind(gl->texnum);

	// Makroncast: Force blending for UI elements on PC to respect transparency
	glDisable(GL_DEPTH_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	GLfloat vtx[] = {
		x, y,
		x + gl->width * factor, y,
		x + gl->width * factor, y + gl->height * factor,
		x, y + gl->height * factor
	};

	GLfloat tex[] = {
		gl->sl, gl->tl,
		gl->sh, gl->tl,
		gl->sh, gl->th,
		gl->sl, gl->th
	};

	glEnableClientState( GL_VERTEX_ARRAY );
	glEnableClientState( GL_TEXTURE_COORD_ARRAY );

	glVertexPointer( 2, GL_FLOAT, 0, vtx );
	glTexCoordPointer( 2, GL_FLOAT, 0, tex );
	glDrawArrays( GL_TRIANGLE_FAN, 0, 4 );

	glDisableClientState( GL_VERTEX_ARRAY );
	glDisableClientState( GL_TEXTURE_COORD_ARRAY );
	glEnable(GL_DEPTH_TEST);
}

void
R_DrawPicScaledCol(int x, int y, const char *pic, float factor, const float color[3])
{
	R_DrawPicScaled(x, y, pic, factor);
}

void
R_DrawTileClear(int x, int y, int w, int h, const char *pic)
{
	const image_t *image;
	int x2;

	image = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!image)
	{
		Com_Printf("%s(): Can't find pic: %s\n", __func__, pic);
		return;
	}

	R_UpdateGLBuffer(buf_2d, image->texnum, 0, 0, 1);

	for (x2 = 0; x2 < w; x2 += image->width)
	{
		int next_x, y2, tile_w;
		float tile_sh;

		next_x = x + x2 + image->width;
		if (next_x > x + w)
		{
			next_x = x + w;
		}

		tile_w = next_x - (x + x2);

		tile_sh = image->sl +
			(image->sh - image->sl) * ((float)tile_w / image->width);

		for (y2 = 0; y2 < h; y2 += image->height)
		{
			int next_y, tile_h;
			float tile_th;

			next_y = y + y2 + image->height;
			if (next_y > y + h)
			{
				next_y = y + h;
			}

			tile_h = next_y - (y + y2);
			tile_th = image->tl +
				(image->th - image->tl) * ((float)tile_h / image->height);

			R_Buffer2DQuad(x + x2, y + y2,
				next_x,
				next_y,
				image->sl, image->tl,
				tile_sh, tile_th
			);
		}
	}
}

void
R_DrawFill(int x, int y, int w, int h, int c)
{
	union
	{
		unsigned c;
		byte v[4];
	} color;

	if ((unsigned)c > 255)
	{
		Com_Error(ERR_FATAL, "%s: bad color", __func__);
		return;
	}

	// Makroncast: Flush the 2D buffer before direct GL calls to preserve order
	R_ApplyGLBuffer();

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	color.c = pal_base[c];
	glColor4f(color.v [ 0 ] / 255.0f, color.v [ 1 ] / 255.0f,
			   color.v [ 2 ] / 255.0f, 1.0f);

	GLfloat vtx[] = {
		x, y,
		x + w, y,
		x + w, y + h,
		x, y + h
	};

	glEnableClientState( GL_VERTEX_ARRAY );

	glVertexPointer( 2, GL_FLOAT, 0, vtx );
	glDrawArrays( GL_TRIANGLE_FAN, 0, 4 );

	glDisableClientState( GL_VERTEX_ARRAY );

	glColor4f( 1, 1, 1, 1 );
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_DEPTH_TEST);
}

void
R_DrawFadeScreen(void)
{
	R_ApplyGLBuffer();
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_ALPHA_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glDisable(GL_TEXTURE_2D);
	glColor4f(0, 0, 0, 0.8);

	GLfloat vtx[] = {
		0, 0,
		viddef.width, 0,
		viddef.width, viddef.height,
		0, viddef.height
	};

	glEnableClientState( GL_VERTEX_ARRAY );

	glVertexPointer( 2, GL_FLOAT, 0, vtx );
	glDrawArrays( GL_TRIANGLE_FAN, 0, 4 );

	glDisableClientState( GL_VERTEX_ARRAY );

	glColor4f(1, 1, 1, 1);
	glDepthMask(GL_TRUE);
	glEnable(GL_TEXTURE_2D);
	glEnable(GL_ALPHA_TEST);
	glDisable(GL_BLEND);
}

void
R_DrawDitherScreen(void)
{
#ifdef DC_GLDC
	static int dither_q2id = 0;
#else
	static GLuint dither_tex = 0;
#endif
	static qboolean dither_init = false;

	R_ApplyGLBuffer();

	if (!dither_init)
	{
		/* GLdc requires textures to be at least 8x8 POT, so use an 8x8
		 * checker instead of the desktop GL 4x4 one. Expanded to RGBA:
		 * GLdc has no LUMINANCE stride/conversion, and the id comes from
		 * the q2 registry (qGL_NewTextureID) because every glBindTexture
		 * is remapped through qGL_TextureID -- a raw glGenTextures id
		 * would alias an image/lightmap slot. Mirrors the native-PVR
		 * ***dither*** slot (kept gamma-free: pure 0/255 stipple).
		 * Desktop GL has no such remap, so it keeps a raw GL id. */
		const int dw = 8, dh = 8;
		byte px[8 * 8 * 4];
		int i;

		for (i = 0; i < dw * dh; i++)
		{
			byte v = (((i + i / dw) % 2) == 0) ? 255 : 0;
			px[i * 4 + 0] = v;
			px[i * 4 + 1] = v;
			px[i * 4 + 2] = v;
			px[i * 4 + 3] = 255;
		}

#ifdef DC_GLDC
		dither_q2id = qGL_NewTextureID();

		if (dither_q2id != 0)
		{
			R_Bind(dither_q2id);
#else
		glGenTextures(1, &dither_tex);

		if (dither_tex != 0)
		{
			glBindTexture(GL_TEXTURE_2D, dither_tex);
#endif
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, dw, dh, 0,
					GL_RGBA, GL_UNSIGNED_BYTE, px);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
		}

		dither_init = true;
	}
#ifdef DC_GLDC
	else if (dither_q2id != 0)
	{
		R_Bind(dither_q2id);
	}
#else
	else if (dither_tex != 0)
	{
		glBindTexture(GL_TEXTURE_2D, dither_tex);
	}
#endif

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_ALPHA_TEST);
	glDepthMask(GL_FALSE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ZERO, GL_SRC_COLOR);

	float tc_w = (float)viddef.width / 8.0f;
	float tc_h = (float)viddef.height / 8.0f;

	glBegin(GL_QUADS);
	glTexCoord2f(0, 0); glVertex2f(0, 0);
	glTexCoord2f(tc_w, 0); glVertex2f(viddef.width, 0);
	glTexCoord2f(tc_w, tc_h); glVertex2f(viddef.width, viddef.height);
	glTexCoord2f(0, tc_h); glVertex2f(0, viddef.height);
	glEnd();

	glDisable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	glEnable(GL_ALPHA_TEST);
	glDepthMask(GL_TRUE);
	R_Bind(0);
}

void
R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits)
{
#ifdef PLATFORM_PC
	static GLfloat tex[8];
	static GLfloat vtx[8];
#endif
	int sw, sh;

	if (!data) return;

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_ALPHA_TEST);

	/* This draw is textured: make it explicit instead of inheriting the
	 * caller's texture-enable state (on a fresh boot nothing enabled it
	 * yet, and the quad then samples nothing = solid white). */
	glEnable(GL_TEXTURE_2D);

	R_Bind(gl_raw_texnum);

#ifdef PLATFORM_PC
	vtx[0] = x;     vtx[1] = y;
	vtx[2] = x + w; vtx[3] = y;
	vtx[4] = x + w; vtx[5] = y + h;
	vtx[6] = x;     vtx[7] = y + h;
#endif

#ifdef PLATFORM_PC
	// Theory 3: Strict Non-Power-of-Two (NPOT) to prevent padding offsets and Y-axis squishing
	sw = cols;
	sh = rows;

	if (bits == 8)
	{
		size_t need8 = (size_t)cols * (size_t)rows * 4;
		if (!vid_buffer_indexed || vid_buffer_indexed_size < need8)
		{
			if (vid_buffer_indexed) Z_Free(vid_buffer_indexed);
			vid_buffer_indexed = (byte *)Z_TagMalloc(need8, TAG_CINEMATIC);
			vid_buffer_indexed_size = vid_buffer_indexed ? need8 : 0;
			if (!vid_buffer_indexed) return;
		}

		uint32_t *dst = (uint32_t *)vid_buffer_indexed;

		for (int y = 0; y < rows; y++)
		{
			const byte *src_row = data + y * cols;
			uint32_t *dst_row = dst + y * cols;
			for (int x = 0; x < cols; x++)
			{
				dst_row[x] = pal_current_rgba[src_row[x]];
			}
		}

		if (cols == draw_last_8_w && rows == draw_last_8_h) {
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cols, rows, GL_RGBA, GL_UNSIGNED_BYTE, vid_buffer_indexed);
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, vid_buffer_indexed);
			draw_last_8_w = cols; draw_last_8_h = rows;
		}
	}
#else
	sw = NextPOT(cols);
	sh = NextPOT(rows);
	if (gl_config.palettedtexture && bits == 8)
	{
		size_t need8 = (size_t)sw * (size_t)sh;
		if (!vid_buffer_indexed || vid_buffer_indexed_size < need8)
		{
			if (vid_buffer_indexed) Z_Free(vid_buffer_indexed);
			vid_buffer_indexed = (byte *)Z_TagMalloc(need8, TAG_CINEMATIC);
			vid_buffer_indexed_size = vid_buffer_indexed ? need8 : 0;
			if (!vid_buffer_indexed) return;
		}

		for (int y = 0; y < rows; y++)
		{
			Mem_Copy(vid_buffer_indexed + y * sw, data + y * cols, cols);
		}

		glColorTableEXT(GL_TEXTURE_2D, GL_RGBA8, 256, GL_RGBA, GL_UNSIGNED_BYTE, pal_current_rgba);

		if (sw == draw_last_8_w && sh == draw_last_8_h) {
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, sw, sh, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, vid_buffer_indexed);
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_COLOR_INDEX8_EXT, sw, sh, 0, GL_COLOR_INDEX, GL_UNSIGNED_BYTE, vid_buffer_indexed);
			draw_last_8_w = sw; draw_last_8_h = sh;
		}
	}
#endif
	else if (bits == 16)
	{
#ifdef PLATFORM_DC
		/* GLdc has no NPOT textures; pad the frame to the next power of
		 * two (mirroring the 8-bit path) so the upload is valid. The
		 * caller passes already-cropped cols×rows. RGB565 direct upload
		 * is kept: on GLdc it samples correctly with the shared-palette
		 * state untouched (any toggle/RGBA detour washed it out white). */
		sw = NextPOT(cols);
		sh = NextPOT(rows);

		if (!vid_buffer_rgb || sw * sh * 2 > (int)vid_buffer_rgb_size)
		{
			if (vid_buffer_rgb) Z_Free(vid_buffer_rgb);
			vid_buffer_rgb = (byte *)Z_TagMalloc(sw * sh * 2, TAG_CINEMATIC);
			vid_buffer_rgb_size = vid_buffer_rgb ? sw * sh * 2 : 0;
			if (!vid_buffer_rgb) return;
		}

		for (int y = 0; y < rows; y++)
		{
			Mem_Copy(vid_buffer_rgb + y * sw * 2, (byte *)data + y * cols * 2, cols * 2);
		}

		/* Write back the CPU cache for exactly the bytes the DMA upload
		 * is about to read. Without this the upload can carry stale RAM
		 * (white quad) while the CPU-side buffer looks correct. */
		CPU_FlushCache(vid_buffer_rgb, sw * sh * 2);

		/* Always a full upload, never SubImage: after a vid_restart the
		 * texture object is reborn empty while the dim trackers still
		 * match, and a sub-upload to empty storage stays empty (white).
		 * A full upload per frame is cheap next to decoding. */
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB565_KOS, sw, sh, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, vid_buffer_rgb);
		draw_last_16_w = sw; draw_last_16_h = sh;
#else
		if (cols == draw_last_16_w && rows == draw_last_16_h) {
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cols, rows, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, cols, rows, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
			draw_last_16_w = cols; draw_last_16_h = rows;
		}
		sw = cols; sh = rows;
#endif
	}
	else
	{
		glTexImage2D(GL_TEXTURE_2D, 0, bits == 32 ? gl_tex_solid_format : GL_RGBA, 
					cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
		sw = cols; sh = rows;
	}

	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	/* CLAMP instead of the default REPEAT: with GL_LINEAR, the default wrap
	   makes the left-edge texel sample texel[-1] == texel[cols-1] (the right
	   edge), which showed up as a 1-px column of the video's right side on
	   the left of the stretched cinematic. */
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	float su = (float)cols / (float)sw;
	float sv = (float)rows / (float)sh;
#ifdef PLATFORM_DC
	/* GLdc: emit through the buffered 2D path (the same primitives menu
	 * backgrounds use via R_DrawStretchPic) instead of direct client
	 * arrays, which misbehave on a fresh GLdc context. */
	R_ApplyGLBuffer();
	R_UpdateGLBuffer(buf_2d, gl_raw_texnum, 0, 0, 1);
	R_Buffer2DQuad(x, y, x + w, y + h, 0, 0, su, sv);
	R_ApplyGLBuffer();
#else
	tex[0] = 0;  tex[1] = 0;
	tex[2] = su; tex[3] = 0;
	tex[4] = su; tex[5] = sv;
	tex[6] = 0;  tex[7] = sv;

	glEnableClientState(GL_VERTEX_ARRAY);
	glEnableClientState(GL_TEXTURE_COORD_ARRAY);

	glVertexPointer(2, GL_FLOAT, 0, vtx);
	glTexCoordPointer(2, GL_FLOAT, 0, tex);

	glColor4f(1,1,1,1);
	glDrawArrays(GL_TRIANGLE_FAN, 0, 4);

	glDisableClientState(GL_VERTEX_ARRAY);
	glDisableClientState(GL_TEXTURE_COORD_ARRAY);
#endif

	glEnable(GL_DEPTH_TEST);
}
