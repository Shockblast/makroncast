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

	for (i = 0; i < bw - w; i++)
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
