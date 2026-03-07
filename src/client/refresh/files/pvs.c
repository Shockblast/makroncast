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

#include "../ref_shared.h"
#include "../../../common/header/memory.h"

#define MAX_MAP_LEAFS 65536
#define NUM_PVS_BUFFERS 4
static YQ2_ALIGNAS_TYPE(int) byte decompressed_buffers[NUM_PVS_BUFFERS][MAX_MAP_LEAFS / 8];
static int pvs_buffer_index = 0;

static const byte *buffer_inputs[NUM_PVS_BUFFERS] = {NULL};

/*
===================
Mod_DecompressVis
===================
*/
const byte *
Mod_DecompressVis(const byte *in, int numclusters)
{
	int i, c;
	byte *out, *base;
	int row_bytes;

	/* 
	 * optimization: 
	 * Check if any of our buffers already has this PVS decompressed.
	 */
	if (in) {
		for (i = 0; i < NUM_PVS_BUFFERS; i++) {
			if (in == buffer_inputs[i]) {
				return decompressed_buffers[i];
			}
		}
	}

	base = decompressed_buffers[pvs_buffer_index];
	buffer_inputs[pvs_buffer_index] = in;
	pvs_buffer_index = (pvs_buffer_index + 1) % NUM_PVS_BUFFERS;
	out = base;

	row_bytes = (numclusters + 7) >> 3;

	if (!in)
	{
		/* no vis info, so make all visible */
		Mem_Set(out, 0xff, row_bytes);
		return base;
	}

	do
	{
		if (*in)
		{
			*out++ = *in++;
			continue;
		}

		c = in[1];
		in += 2;

		while (c)
		{
			*out++ = 0;
			c--;
		}
	}
	while (out - base < row_bytes);

	return base;
}

float
Mod_RadiusFromBounds(const vec3_t mins, const vec3_t maxs)
{
	int i;
	vec3_t corner;

	for (i = 0; i < 3; i++)
	{
		corner[i] = fabsf(mins[i]) > fabsf(maxs[i]) ? fabsf(mins[i]) : fabsf(maxs[i]);
	}

	return VectorLength(corner);
}
