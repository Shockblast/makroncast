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
		Com_Printf("r_ui_atlas changed to %s — requires vid_restart to take effect.\n",
			   r_ui_atlas->value ? "ON" : "OFF");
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

	frow = row * 0.0625;
	fcol = col * 0.0625;
	size = 0.0625;

	scaledSize = 8 * scale;

	// Makroncast: Ensure depth test is off for console/text characters
	glDisable(GL_DEPTH_TEST);
	R_UpdateGLBuffer(buf_2d, draw_chars->texnum, 0, 0, 1);

	R_Buffer2DQuad(x, y, x + scaledSize, y + scaledSize,
		fcol, frow, fcol + size, frow + size);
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

	image = R_FindPic(pic, (findimage_t)R_FindImage);

	if (!image)
	{
		Com_Printf("%s(): Can't find pic: %s\n", __func__, pic);
		return;
	}

	R_UpdateGLBuffer(buf_2d, image->texnum, 0, 0, 1);

	R_Buffer2DQuad(x, y, x + w, y + h, x / 64.0, y / 64.0,
		( x + w ) / 64.0, ( y + h ) / 64.0);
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
	}

	// Makroncast: Flush the 2D buffer before direct GL calls to preserve order
	R_ApplyGLBuffer();

	glDisable(GL_DEPTH_TEST);
	glDisable(GL_TEXTURE_2D);

	color.c = pal_base[c];
	glColor4f(color.v [ 0 ] / 255.0, color.v [ 1 ] / 255.0,
			   color.v [ 2 ] / 255.0, 1);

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
	R_ApplyGLBuffer();	// draw what needs to be hidden
	glEnable(GL_BLEND);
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
	glEnable(GL_TEXTURE_2D);
	glDisable(GL_BLEND);
}

extern qboolean r_skip_upscaler_this_frame;

void
R_DrawStretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits)
{
	static GLfloat tex[8];
	static GLfloat vtx[8];
	int sw, sh;

	// Makroncast: Force 2D logical viewport context, since during early loading/intro 
	// cinematics, the 3D world is disabled and R_SetGL2D isn't automatically called,
	// leaving the GL state polluted by the physical window scale of the Retro Upscaler.
	extern void R_SetGL2D(void);
	R_SetGL2D();

	// Makroncast: Flush the batched 2D UI buffer before we override the quad matrix
	R_ApplyGLBuffer();

#ifdef PLATFORM_PC
	// Makroncast: Cinematic Direct-to-Screen Bypass
	// We skip the Retro Upscaler and draw the cinematic directly scaled to the physical window bounds,
	// while retaining exact internal aspect-ratio proportionality (Pillarbox/Letterbox).
	extern void GFX_GetPhysicalSize(int *width, int *height);
	int win_w = 640, win_h = 480;
	GFX_GetPhysicalSize(&win_w, &win_h);

	float target_aspect = (float)viddef.width / (float)viddef.height;
	float win_aspect = (float)win_w / (float)win_h;
	float scale_x = 1.0f, scale_y = 1.0f;

	if (win_aspect > target_aspect) scale_x = target_aspect / win_aspect;
	else scale_y = win_aspect / target_aspect;

	// Let the engine think it's drawing the raw quad natively to 4:3
	x = 0;
	y = 0;
	w = viddef.width;
	h = viddef.height;
	
	// Temporarily hijack OpenGL to the physical window bounds, and center the Ortho camera
	glViewport(0, 0, win_w, win_h);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity();

	float ortho_w = (float)viddef.width / scale_x;
	float ortho_h = (float)viddef.height / scale_y;
	glOrtho(0, ortho_w, ortho_h, 0, -99999, 99999);
	
	// Translate the camera to center the cinematic in the screen
	glTranslatef((ortho_w - viddef.width) / 2.0f, (ortho_h - viddef.height) / 2.0f, 0);

	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity();

	// Alert the Retro Upscaler to NOT process this frame
	r_skip_upscaler_this_frame = true;
#endif

	if (!data) return;
	
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_ALPHA_TEST);

	R_Bind(gl_raw_texnum);

	vtx[0] = x;     vtx[1] = y;
	vtx[2] = x + w; vtx[3] = y;
	vtx[4] = x + w; vtx[5] = y + h;
	vtx[6] = x;     vtx[7] = y + h;

#ifdef PLATFORM_PC
	// Theory 3: Strict Non-Power-of-Two (NPOT) to prevent padding offsets and Y-axis squishing
	sw = cols;
	sh = rows;

	if (bits == 8)
	{
		if (!vid_buffer_indexed)
		{
			vid_buffer_indexed = (byte *)Z_TagMalloc(cols * rows * 4, TAG_CINEMATIC);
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
		if (!vid_buffer_indexed)
		{
			vid_buffer_indexed = (byte *)Z_TagMalloc(512 * 512, TAG_CINEMATIC);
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
		if (cols == draw_last_16_w && rows == draw_last_16_h) {
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cols, rows, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
		} else {
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, cols, rows, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, data);
			draw_last_16_w = cols; draw_last_16_h = rows;
		}
		sw = cols; sh = rows;
	}
	else
	{
		glTexImage2D(GL_TEXTURE_2D, 0, bits == 32 ? gl_tex_solid_format : GL_RGBA, 
					cols, rows, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
		sw = cols; sh = rows;
	}

	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

	float su = (float)cols / (float)sw;
	float sv = (float)rows / (float)sh;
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

	glEnable(GL_DEPTH_TEST);
}

/*
==============================================================================

MAKRONCAST: BACKBUFFER CAPTURE AND RETRO EFFECTS

==============================================================================
*/

qboolean capture_tex_init = false;

static void R_InitCaptureTexture(void)
{
	if (capture_tex_init) return;

	R_Bind(999998);

	// Create a temporary black buffer to initialize the texture
	byte *black = (byte *)Z_TagMalloc(1024 * 1024 * 3, TAG_RENDERER);
	if (black) {
		Mem_Zero(black, 1024 * 1024 * 3);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 1024, 0, GL_RGB, GL_UNSIGNED_BYTE, black);
		Z_Free(black);
	} else {
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 1024, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
	}
	
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	capture_tex_init = true;
}

void R_CaptureBackground(void)
{
	extern void glActiveTexture(GLenum texture);
	extern void glClientActiveTexture(GLenum texture);
	glActiveTexture(GL_TEXTURE0);
	glClientActiveTexture(GL_TEXTURE0);

	R_InitCaptureTexture(); // Ensure the texture is fully initialized before glCopyTexSubImage2D!
	R_Bind(999998);
	
	if (viddef.width > 0 && viddef.height > 0)
		glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, viddef.width, viddef.height);
}

void R_CaptureBackground_Cleanup(void)
{
	capture_tex_init = false;
	extern qboolean dither_init;
	dither_init = false;
}

static uint32_t dither_texnum = 0;
qboolean dither_init = false;

static void CreateDitherTexture(void)
{
	if (dither_init) return;

	dither_texnum = 999997;
	R_Bind(dither_texnum);

	byte data[4*4];
	for(int i=0; i<16; i++) data[i] = ( (i+i/4)%2 == 0 ) ? 255 : 200;

	glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 4, 4, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, data);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	dither_init = true;
}

void R_DrawLiveDitherOverlay(void)
{
	CreateDitherTexture();
	R_Bind(dither_texnum);
	glDisable(GL_DEPTH_TEST); // must ignore depth: weapon geometry leaves values in depth buffer
	glEnable(GL_BLEND);
	glBlendFunc(GL_ZERO, GL_SRC_COLOR); 

	float tc_w = (float)viddef.width / 4.0f;
	float tc_h = (float)viddef.height / 4.0f;

	glBegin(GL_QUADS);
	glTexCoord2f(0, 0); glVertex2f(0, 0);
	glTexCoord2f(tc_w, 0); glVertex2f(viddef.width, 0);
	glTexCoord2f(tc_w, tc_h); glVertex2f(viddef.width, viddef.height);
	glTexCoord2f(0, tc_h); glVertex2f(0, viddef.height);
	glEnd();

	glDisable(GL_BLEND);
}

void R_DrawCapturedBackground(float alpha, qboolean dither)
{
	R_ApplyGLBuffer();
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_BLEND);
	glDisable(GL_ALPHA_TEST);
	
	R_InitCaptureTexture(); // Ensure the texture is fully initialized before drawing!
	R_Bind(999998);

	glColor4f(alpha, alpha, alpha, 1.0f);
	
	float su = (float)viddef.width / 1024.0f;
	float sv = (float)viddef.height / 1024.0f;

	glBegin(GL_QUADS);
	glTexCoord2f(0, sv); glVertex2f(0, 0);
	glTexCoord2f(su, sv); glVertex2f(viddef.width, 0);
	glTexCoord2f(su, 0); glVertex2f(viddef.width, viddef.height);
	glTexCoord2f(0, 0); glVertex2f(0, viddef.height);
	glEnd();

	if (dither) R_DrawLiveDitherOverlay();

	glColor4f(1, 1, 1, 1);
	glEnable(GL_DEPTH_TEST);
}
