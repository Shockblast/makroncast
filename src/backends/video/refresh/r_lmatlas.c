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

/*
 * Makroncast - r_lmatlas.c
 *
 * Shared skyline lightmap-atlas allocator (renderer-agnostic).
 *
 * One fixed-size 2D block (e.g. 128x128 luxels) is packed with variable-size
 * rectangles using the classic Quake II skyline algorithm: `allocated[i]`
 * tracks the high-water mark of column i, and each placement picks the
 * lowest viable position. This is the exact algorithm historically
 * duplicated in gl/gl_lightmap.c (LM_AllocBlock) and pvr/pvr_lightmap.c
 * (PVR_LM_AllocBlock + the dynamic-atlas inline loop); both renderers now
 * delegate here so packing decisions stay identical.
 *
 * Pure CPU code: no GL, PVR, KOS or platform calls. Safe to link into every
 * renderer build (GL/GLdc/PVR, PC/DC).
 */

#include <stdlib.h>

#include "r_shared.h"

void
R_LMAtlasReset(int *allocated, int bw)
{
	int i;

	for (i = 0; i < bw; i++)
	{
		allocated[i] = 0;
	}
}

qboolean
R_LMAtlasAlloc(int *allocated, int bw, int bh, int w, int h, int *x, int *y)
{
	int i, j;
	int best, best2;

	best = bh;

	for (i = 0; i <= bw - w; i++)
	{
		best2 = 0;

		for (j = 0; j < w; j++)
		{
			if (allocated[i + j] >= best)
			{
				break;
			}

			if (allocated[i + j] > best2)
			{
				best2 = allocated[i + j];
			}
		}

		if (j == w)
		{
			/* this is a valid spot */
			*x = i;
			*y = best = best2;
		}
	}

	if (best + h > bh)
	{
		return false;
	}

	for (i = 0; i < w; i++)
	{
		allocated[*x + i] = best + h;
	}

	return true;
}

static int
R_LMSortCompare(const void *a, const void *b)
{
	const struct msurface_s *sa = *(struct msurface_s *const *)a;
	const struct msurface_s *sb = *(struct msurface_s *const *)b;
	int area_a = (int)sa->extents[0] * (int)sa->extents[1];
	int area_b = (int)sb->extents[0] * (int)sb->extents[1];

	if (area_a > area_b)
		return -1;
	if (area_a < area_b)
		return 1;
	return 0;
}

/* Collects the lightmapped surfaces of a model sorted by luxel area,
 * largest first (better skyline packing: fewer atlases, less VRAM).
 * Fills out[] (capacity maxout) and returns the count. Allocation order
 * does not affect correctness, only packing efficiency. */
int
R_LMSortLitSurfaces(struct model_s *mod, struct msurface_s **out, int maxout)
{
	int i, n;

	if (!mod || !out || maxout <= 0 || !mod->surfaces || mod->numsurfaces <= 0)
		return 0;

	/* Sort the caller's pointer array in place: no scratch alloc.
	 * The old tmp alloc (numsurfaces * 16B, TAG_TEMP) failed under
	 * precache zone pressure on big maps and silently dropped the
	 * whole bake (0 surfaces sorted -> 1 empty atlas sealed). */
	n = 0;
	for (i = 0; i < mod->numsurfaces && n < maxout; i++)
	{
		struct msurface_s *surf = mod->surfaces + i;

		if (surf->texinfo->flags & (SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
			continue;

		out[n++] = surf;
	}

	qsort(out, (size_t)n, sizeof(*out), R_LMSortCompare);

	return n;
}
