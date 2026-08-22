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
 * Allocate all the little status bar objects into a single texture
 * to crutch up inefficient hardware / drivers.
 *
 * =======================================================================
 */

#include "header/local.h"
#include "../../../backends/hal_ram.h"

static int *scrap_allocated;
static mem_buffer_t scrap_allocated_buf = NULL;
byte *scrap_texels;
static mem_buffer_t scrap_texels_buf = NULL;
qboolean scrap_dirty;

qboolean R_Upload8(byte *data,
		int width,
		int height,
		qboolean mipmap,
		qboolean is_sky,
		imagetype_t type,
		const unsigned *palette);

/* returns a texture number and the position inside it */
int
Scrap_AllocBlock(int w, int h, int *x, int *y)
{
	int i, j;
	int best, best2;
	int texnum;
	w += 2;	// add an empty border to all sides
	h += 2;

	for (texnum = 0; texnum < MAX_SCRAPS; texnum++)
	{
		int *alloc = &scrap_allocated[texnum * SCRAP_WIDTH];
		best = SCRAP_HEIGHT;

		for (i = 0; i < SCRAP_WIDTH - w; i++)
		{
			best2 = 0;

			for (j = 0; j < w; j++)
			{
				if (alloc[i + j] >= best)
				{
					break;
				}

				if (alloc[i + j] > best2)
				{
					best2 = alloc[i + j];
				}
			}

			if (j == w)
			{   /* this is a valid spot */
				*x = i;
				*y = best = best2;
			}
		}

		if (best + h > SCRAP_HEIGHT)
		{
			continue;
		}

		for (i = 0; i < w; i++)
		{
			alloc[*x + i] = best + h;
		}
		(*x)++;	// jump the border
		(*y)++;

		return texnum;
	}

	return -1;
}

void
Scrap_Upload(void)
{
	R_Bind(TEXNUM_SCRAPS);
	R_Upload8(scrap_texels, SCRAP_WIDTH, SCRAP_HEIGHT, false, false, it_pic, NULL);
	scrap_dirty = false;
}

void
Scrap_Init(void)
{
	if (!scrap_texels_buf) {
		scrap_texels_buf = Mem_BufferCreateDynamic("gl_scrap_texels",
			(size_t)MAX_SCRAPS * SCRAP_WIDTH * SCRAP_HEIGHT,
			(size_t)MAX_SCRAPS * SCRAP_WIDTH * SCRAP_HEIGHT, TAG_RENDERER);
		scrap_texels = Mem_BufferData(scrap_texels_buf);
	}
	if (!scrap_allocated_buf) {
		scrap_allocated_buf = Mem_BufferCreateDynamic("gl_scrap_alloc",
			(size_t)MAX_SCRAPS * SCRAP_WIDTH * sizeof(int),
			(size_t)MAX_SCRAPS * SCRAP_WIDTH * sizeof(int), TAG_RENDERER);
		scrap_allocated = Mem_BufferData(scrap_allocated_buf);
	}
	Mem_Set(scrap_texels, 255, (size_t)MAX_SCRAPS * SCRAP_WIDTH * SCRAP_HEIGHT);
	Mem_Zero(scrap_allocated, (size_t)MAX_SCRAPS * SCRAP_WIDTH * sizeof(int));
	scrap_dirty = true;
}

