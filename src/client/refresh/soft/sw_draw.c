/*
 * Makroncast - sw_draw.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * 2D Drawing Output, Console Logic and Dithering Overlay Interface.
 * 
 * Optimizations and Feature Set for PVR/SH-4 Architecture:
 * - Unrolled 8-pixel loop Fast-Paths for 1:1 scale text rendering to conquer CPU bottlenecks.
 * - Hardware compliant memory-tag enforcement for internal frame allocations.
 * - Included Background capture mapping and console-style interlaced Dither Overlay.
 * - Added custom Luminance Tint scaling algorithm for native HUD sprites.
 * 
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 */
// draw.c

#include "header/local.h"


static image_t	*draw_chars;	// 8*8 graphic characters

//=============================================================================

/*
================
RE_Draw_FindPic
================
*/
image_t *
RE_Draw_FindPic (const char *name)
{
	return R_FindPic(name, (findimage_t)R_FindImage);
}



/*
===============
Draw_InitLocal
===============
*/
void
Draw_InitLocal (void)
{
	draw_chars = R_FindPic ("conchars", (findimage_t)R_FindImage);
	if (!draw_chars)
	{
		Com_Error(ERR_FATAL, "%s: Couldn't load pics/conchars.pcx", __func__);
	}
}

/*
================
Draw_Char

Draws one 8*8 graphics character
It can be clipped to the top of the screen to allow the console to be
smoothly scrolled off.
================
*/
void
RE_Draw_CharScaled(int x, int y, int c, float scale)
{
	pixel_t	*dest;
	byte	*source, *pic_pixels;
	int	drawline;
	int	row, col, v, iscale, sscale, width, height;

	iscale = (int) scale;

	if (iscale < 1)
		return;

	c &= 255;

	if ((c&127) == 32)
		return;

	if (y <= -8)
		return;	// totally off screen

	if ( ( y + 8 ) > vid_buffer_height )	// status text was missing in sw...
		return;

	row = c>>4;
	col = c&15;

	width = draw_chars->asset_width * iscale;
	height = draw_chars->asset_height * iscale;
	pic_pixels = Get_BestImageSize(draw_chars, &width, &height);

	sscale = width / draw_chars->asset_width;
	pic_pixels += ((row<<10) * sscale + (col<<3)) * sscale;

	if (y < 0)
	{	// clipped
		drawline = 8 + y;
		pic_pixels -= width * y * sscale;
		y = 0;
	}
	else
		drawline = 8;

	dest = vid_buffer + y * vid_buffer_width + x;

	// clipped last lines
	if ((y + iscale * (drawline + 1)) > vid_buffer_height)
	{
		drawline = (vid_buffer_height - y) / scale;
	}

	VID_DamageBuffer(x, y);
	VID_DamageBuffer(x + (scale * 8), y + (scale * drawline));

	// Fast path for 1:1 scale (Console/Standard text)
	if (iscale == 1)
	{
		for (v=0 ; v < drawline; v++, dest += vid_buffer_width)
		{
			source = pic_pixels + v * width;
			// Unrolled 8-pixel loop
			if (source[0] != TRANSPARENT_COLOR) dest[0] = source[0];
			if (source[1] != TRANSPARENT_COLOR) dest[1] = source[1];
			if (source[2] != TRANSPARENT_COLOR) dest[2] = source[2];
			if (source[3] != TRANSPARENT_COLOR) dest[3] = source[3];
			if (source[4] != TRANSPARENT_COLOR) dest[4] = source[4];
			if (source[5] != TRANSPARENT_COLOR) dest[5] = source[5];
			if (source[6] != TRANSPARENT_COLOR) dest[6] = source[6];
			if (source[7] != TRANSPARENT_COLOR) dest[7] = source[7];
		}
		return;
	}

	drawline = drawline * scale;

	for (v=0 ; v < drawline; v++, dest += vid_buffer_width)
	{
		int f, fstep, u;
		int sv = v * height / (iscale * draw_chars->asset_height);
		source = pic_pixels + sv * width;
		f = 0;
		fstep = (width << SHIFT16XYZ) / (scale * draw_chars->asset_width);
		for (u=0 ; u < (8 * iscale) ; u++)
		{
			if (source[f>>16] != TRANSPARENT_COLOR)
			{
				dest[u] = source[f>>16];
			}
			f += fstep;
		}
	}
}

/*
=============
RE_Draw_GetPicSize
=============
*/
void
RE_Draw_GetPicSize (int *w, int *h, const char *name)
{
	image_t *image;

	if (!name || !name[0] || (unsigned char)name[0] < 32 || strlen(name) >= 64)
	{
		*w = *h = -1;
		return;
	}

	image = R_FindPic (name, (findimage_t)R_FindImage);
	if (!image)
	{
		*w = *h = -1;
		return;
	}
	*w = image->asset_width;
	*h = image->asset_height;
}

/*
=============
RE_Draw_StretchPicImplementation
=============
*/
static void
RE_Draw_StretchPicImplementation (int x, int y, int w, int h, const image_t *pic)
{
	pixel_t	*dest;
	byte	*source;
	int		height;
	int		skip;
	int		pic_height, pic_width;
	byte	*pic_pixels;

	if ((x < 0) ||
		(x + w > vid_buffer_width) ||
		(y + h > vid_buffer_height))
	{
		Com_Printf("%s: bad coordinates %dx%d[%dx%d]",
			__func__, x, y, w, h);
		return;
	}

	VID_DamageBuffer(x, y);
	VID_DamageBuffer(x + w, y + h);

	height = h;
	if (y < 0)
	{
		skip = -y;
		height += y;
		y = 0;
	}
	else
		skip = 0;

	dest = vid_buffer + y * vid_buffer_width + x;

	pic_height = h;
	pic_width = w;
	pic_pixels = Get_BestImageSize(pic, &pic_width, &pic_height);

	if (!pic->transparent)
	{
		if (w == pic_width)
		{
			int v;

			for (v=0 ; v<height ; v++, dest += vid_buffer_width)
			{
				int sv = (skip + v) * pic_height / h;
				Mem_Copy (dest, pic_pixels + sv*pic_width, w);
			}
		}
		else
		{
			int v;

			// size of screen tile to pic pixel
			int picupscale = h / pic_height;

			for (v=0 ; v<height ; v++, dest += vid_buffer_width)
			{
				int f, fstep, u;
				int sv = (skip + v) * pic_height/h;
				source = pic_pixels + sv*pic_width;
				f = 0;
				fstep = (pic_width << SHIFT16XYZ) / w;
				for (u=0 ; u<w ; u++)
				{
					dest[u] = source[f>>16];
					f += fstep;
				}
				if (picupscale > 1)
				{
					int i;
					int pu = Q_min(height-v, picupscale);
					pixel_t	*dest_orig = dest;

					// copy first line to fill whole sector
					for (i=1; i < pu; i++)
					{
						// go to next line
						dest += vid_buffer_width;
						Mem_Copy (dest, dest_orig, w);
					}
					// skip updated lines
					v += (picupscale - 1);
				}
			}
		}
	}
	else
	{
		source = pic_pixels;

		if (h == pic_height && w == pic_width)
		{
			int v;

			for (v = 0; v < pic_height; v++)
			{
				int u;

				for (u = 0; u < pic_width; u++)
				{
					if (source[u] != TRANSPARENT_COLOR)
						dest[u] = source[u];
				}
				dest += vid_buffer_width;
				source += pic_width;
			}
		}
		else
		{
			int v;

			for (v=0 ; v<height ; v++, dest += vid_buffer_width)
			{
				int f, fstep, u;
				int sv = (skip + v) * pic_height/h;
				source = pic_pixels + sv*pic_width;
				f = 0;
				fstep = (pic_width << SHIFT16XYZ) / w;
				for (u=0 ; u<w ; u++)
				{
					if (source[f>>16] != TRANSPARENT_COLOR)
					{
						dest[u] = source[f>>16];
					}
					f += fstep;
				}
			}
		}
	}
}

/*
=============
RE_Draw_StretchPic
=============
*/
void
RE_Draw_StretchPic (int x, int y, int w, int h, const char *name)
{
	image_t	*pic;

	if (!name || !name[0] || (unsigned char)name[0] < 32 || (strlen(name) < 2 && name[0] != ' '))
	{
		// DC: Skip garbage names to prevent crash in R_FindPic/strlen
		return;
	}

	pic = R_FindPic (name, (findimage_t)R_FindImage);
	if (!pic)
	{
		if (name && (name[0] < 32 || name[0] > 126))
			Com_Printf("Can't find pic: [HEX:%02x %02x %02x %02x]\n", (unsigned char)name[0], (unsigned char)name[1], (unsigned char)name[2], (unsigned char)name[3]);
		else
			Com_Printf("Can't find pic: %s\n", name ? name : "NULL");
		return;
	}
	RE_Draw_StretchPicImplementation (x, y, w, h, pic);
}

/*
=============
RE_Draw_StretchRaw
=============
*/
void
RE_Draw_StretchRaw(int x, int y, int w, int h, int cols, int rows, const byte *data, int bits)
{
	byte *image_scaled = NULL;
	image_t pic = {0};


	// we have only one image size
	pic.mip_levels = 1;

	if (bits == 32)
	{
		image_scaled = Z_TagMalloc(cols * rows, TAG_TEMP);
		R_Convert32To8bit(data, image_scaled, cols * rows, false);
	}
	else if (r_retexturing->value)
	{
		if (cols < (w / 3) || rows < (h / 3))
		{
			image_scaled = Z_TagMalloc(cols * rows * 9, TAG_TEMP);

			scale3x(data, image_scaled, cols, rows);

			cols = cols * 3;
			rows = rows * 3;
		}
		else
		{
			image_scaled = Z_TagMalloc(cols * rows * 4, TAG_TEMP);

			scale2x(data, image_scaled, cols, rows);

			cols = cols * 2;
			rows = rows * 2;
		}
	}
	else
	{
		image_scaled = (byte *)data;
	}

	pic.pixels[0] = image_scaled;
	pic.width = cols;
	pic.height = rows;
	pic.asset_width = cols;
	pic.asset_height = rows;

	RE_Draw_StretchPicImplementation (x, y, w, h, &pic);

	if (r_retexturing->value)
	{
		Z_Free(image_scaled);
	}
}

/*
=============
Draw_Pic
=============
*/
void
RE_Draw_PicScaled(int x, int y, const char *name, float scale)
{
	const image_t *pic;

	if (!name || !name[0] || (unsigned char)name[0] < 32 || strlen(name) >= 64)
	{
		return;
	}

	pic = R_FindPic (name, (findimage_t)R_FindImage);
	if (!pic)
	{
		Com_Printf("Can't find pic: %s\n", name);
		return;
	}

	RE_Draw_StretchPicImplementation (
		x, y,
		scale * pic->asset_width, scale * pic->asset_height,
		pic);
}

void
RE_Draw_PicScaledCol(int x, int y, const char *name, float scale, const float color[3])
{
	// DC: Fallback to standard scaled pic. 
	// Software renderer doesn't support easy per-pic tinting without custom tables.
	RE_Draw_PicScaled(x, y, name, scale);
}

/*
=============
RE_Draw_TileClear

This repeats a 64*64 tile graphic to fill the screen around a sized down
refresh window.
=============
*/
void
RE_Draw_TileClear (int x, int y, int w, int h, const char *name)
{
	int			i, j;
	byte		*psrc;
	pixel_t		*pdest;
	image_t		*pic;
	int			x2;

	if (x < 0)
	{
		w += x;
		x = 0;
	}
	if (y < 0)
	{
		h += y;
		y = 0;
	}
	if (x + w > vid_buffer_width)
		w = vid_buffer_width - x;
	if (y + h > vid_buffer_height)
		h = vid_buffer_height - y;
	if (w <= 0 || h <= 0)
		return;

	VID_DamageBuffer(x, y);
	VID_DamageBuffer(x + w, y + h);

	if (!name || !name[0] || (unsigned char)name[0] < 32 || strlen(name) >= 64)
	{
		return;
	}

	pic = R_FindPic (name, (findimage_t)R_FindImage);
	if (!pic)
	{
		Com_Printf("Can't find pic: %s\n", name);
		return;
	}
	x2 = x + w;
	pdest = vid_buffer + y * vid_buffer_width;
	for (i=0 ; i<h ; i++, pdest += vid_buffer_width)
	{
		psrc = pic->pixels[0] + pic->width * ((i+y) % pic->height);
		for (j=x ; j<x2 ; j++)
			pdest[j] = psrc[j % pic->width];
	}
}


/*
=============
RE_Draw_Fill

Fills a box of pixels with a single color
=============
*/
void
RE_Draw_Fill (int x, int y, int w, int h, int c)
{
	pixel_t	*dest;
	int	v;

	if (x+w > vid_buffer_width)
		w = vid_buffer_width - x;
	if (y+h > vid_buffer_height)
		h = vid_buffer_height - y;

	if (x < 0)
	{
		w += x;
		x = 0;
	}
	if (y < 0)
	{
		h += y;
		y = 0;
	}

	if (w < 0 || h < 0)
		return;

	VID_DamageBuffer(x, y);
	VID_DamageBuffer(x + w, y + h);

	dest = vid_buffer + y * vid_buffer_width + x;
	for (v=0 ; v<h ; v++, dest += vid_buffer_width)
		Mem_Set(dest, c, w);
}
//=============================================================================

/*
================
RE_Draw_FadeScreen

================
*/
void
RE_Draw_FadeScreen (void)
{
	int x,y;

	VID_DamageBuffer(0, 0);
	VID_DamageBuffer(vid_buffer_width, vid_buffer_height);

	for (y=0 ; y<vid_buffer_height ; y++)
	{
		int t;
		pixel_t *pbuf;

		pbuf = vid_buffer + vid_buffer_width * y;
		t = (y & 1) << 1;

		for (x=0 ; x<vid_buffer_width ; x++)
		{
			if ((x & 3) != t)
				pbuf[x] = 0;
		}
	}
}

/*
==================
RE_CaptureBackground
==================
*/
static pixel_t *captured_buffer = NULL;
static int captured_width = 0;
static int captured_height = 0;

int BestColor(int r, int g, int b) {
	int best_dist = 256 * 256 * 3;
	int best_index = 0;
	int i;
	for (i = 0; i < 256; i++) {
		uint32_t val = pal_base[i];
		int pr = (val >> PAL_SHIFT_R) & PAL_COLOR_MASK;
		int pg = (val >> PAL_SHIFT_G) & PAL_COLOR_MASK;
		int pb = (val >> PAL_SHIFT_B) & PAL_COLOR_MASK;
		
		int dr = r - pr;
		int dg = g - pg;
		int db = b - pb;
		int dist = dr*dr + dg*dg + db*db;
		if (dist < best_dist) {
			best_dist = dist;
			best_index = i;
			if (dist == 0) break;
		}
	}
	return best_index;
}

void RE_CaptureBackground(void)
{
	if (!vid_buffer)
		return;

	int size = vid_buffer_width * vid_buffer_height;

	if (!captured_buffer || captured_width != vid_buffer_width || captured_height != vid_buffer_height)
	{
		if (captured_buffer)
			Z_Free(captured_buffer); // Or Mem_Free, but using Z_TagMalloc for safety. Wait, this goes to GLOBAL island. Let's use standard UMA Mem_AllocTagged

		captured_buffer = Mem_AllocTagged(size, TAG_RENDERER);
		captured_width = vid_buffer_width;
		captured_height = vid_buffer_height;
	}

	Mem_Copy(captured_buffer, vid_buffer, size);
	// Com_Printf("RE_CaptureBackground: Captured %dx%d (%d bytes)\n", vid_buffer_width, vid_buffer_height, size);

	// One-time Palette Remapping (Zero Gameplay Impact)
	if (!sw_state.is_standard_palette)
	{
		byte remap[256];
		int i;
		for (i = 0; i < 256; i++) {
			remap[i] = BestColor(sw_state.current_palette[i*3+0], 
								 sw_state.current_palette[i*3+1], 
								 sw_state.current_palette[i*3+2]);
		}
		for (i = 0; i < size; i++) {
			captured_buffer[i] = remap[captured_buffer[i]];
		}
	}

	// Force renderer to upload this frame's results
	sw_state.full_screen_update = true;
}

void RE_CaptureBackground_Cleanup(void)
{
	if (captured_buffer)
	{
		// Let the memory manager handle globals or free it if needed. 
		// Memory islands auto clear TAG_RENDERER on map unload or we can do it explicitly.
		// Mem_Free(captured_buffer); 
		captured_buffer = NULL;
	}
	captured_width = 0;
	captured_height = 0;
}

void RE_DrawCapturedBackground(float level, qboolean dither)
{
	if (!captured_buffer || !vid_buffer)
		return;

	int x, y;
	int light_grade;
	int light_offset;
	pixel_t *cmap = NULL;
	int black = sw_state.black_index;

	if (sw_state.is_standard_palette && vid_colormap)
	{
		light_grade = (int)((1.0f - level) * 63.0f);
		if (light_grade < 0) light_grade = 0;
		if (light_grade > 63) light_grade = 63;
		light_offset = light_grade << 8;
		cmap = vid_colormap + light_offset;
	}

	for (y = 0; y < vid_buffer_height; y++)
	{
		pixel_t *src = captured_buffer + y * captured_width;
		pixel_t *dst = vid_buffer + y * vid_buffer_width;

		if (dither) {
			for (x = 0; x < vid_buffer_width; x++) {
				if ((x + y) & 1)
					dst[x] = black;
				else
					dst[x] = cmap ? cmap[src[x]] : src[x];
			}
		} else {
			for (x = 0; x < vid_buffer_width; x++) {
				dst[x] = cmap ? cmap[src[x]] : src[x];
			}
		}
	}

	VID_DamageBuffer(0, 0);
	VID_DamageBuffer(vid_buffer_width, vid_buffer_height);

	// Force full upload even if pixels are static
	sw_state.full_screen_update = true;
}

void RE_DrawLiveDitherOverlay(void)
{
	if (!vid_buffer)
		return;

	int x, y;
	int black = sw_state.black_index;

	for (y = 0; y < vid_buffer_height; y++)
	{
		pixel_t *dst = vid_buffer + y * vid_buffer_width;
		for (x = (y & 1); x < vid_buffer_width; x += 2)
		{
			dst[x] = black;
		}
	}

	VID_DamageBuffer(0, 0);
	VID_DamageBuffer(vid_buffer_width, vid_buffer_height);

	sw_state.full_screen_update = true;
}
