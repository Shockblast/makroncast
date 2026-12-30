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
 * The PVS Decompress
 *
 * =======================================================================
 */

/*
 * Makroncast - pvs.c
 *
 *
 * PVS decompression buffer allocated from StaticPool instead of BSS.
 */

#include "../refresh/r_shared.h"

static byte *decompressed;
static mem_buffer_t decompressed_buf = NULL;

/* Called from Mem_InvalidateHunkBuffers() on every hunk clear. This PVS
   scratch is map-scoped (TAG_MAP) in hunk_island and created lazily in
   Mod_DecompressVis, so the stale handle must be nulled to force a
   re-creation after the island is wiped. */
void Mod_ResetPVSBuffer(void)
{
	decompressed_buf = NULL;
}

const byte *
Mod_DecompressVis(const byte *in, int row)
{
	int c;
	byte *out;
	byte *end;

	if (!decompressed_buf) {
		decompressed_buf = Mem_BufferCreate(hunk_island, "pvs_decompressed", MAX_MAP_LEAFS / 8, TAG_MAP);
		decompressed = Mem_BufferData(decompressed_buf);
	}
	if (!decompressed)
		return NULL;
	if (row < 0)
		row = 0;
	if (row > MAX_MAP_LEAFS / 8)
		row = MAX_MAP_LEAFS / 8;

	out = decompressed;
	end = decompressed + MAX_MAP_LEAFS / 8;

	if (!in)
	{
		while (row > 0 && out < end)
		{
			*out++ = 0xff;
			row--;
		}

		return decompressed;
	}

	do
	{
		if (*in)
		{
			if (out < end)
				*out++ = *in;
			in++;
			continue;
		}

		c = in[1];
		in += 2;

		while (c > 0 && out < end)
		{
			*out++ = 0;
			c--;
		}
	}
	while (out - decompressed < row && out < end);

	return decompressed;
}

float
Mod_RadiusFromBounds(const vec3_t mins, const vec3_t maxs)
{
	int i;
	vec3_t corner;

	for (i = 0; i < 3; i++)
	{
		corner[i] = fabs(mins[i]) > fabs(maxs[i]) ? fabs(mins[i]) : fabs(maxs[i]);
	}

	return VectorLength(corner);
}
