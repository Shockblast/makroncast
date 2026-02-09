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

static const byte *last_in = NULL;
static const byte *last_base = NULL;

/*
===================
Mod_DecompressVis
===================
*/
const byte *
Mod_DecompressVis(const byte *in, int row)
{
	int c;
	byte *out, *base;
	const byte *in_orig = in;

	/* 
	 * "Compare with OLD" optimization: 
	 * If we are asking for the same visibility data as before, 
	 * return the previous buffer immediately.
	 */
	if (in && in == last_in && last_base) {
		return last_base;
	}

	base = decompressed_buffers[pvs_buffer_index];
	pvs_buffer_index = (pvs_buffer_index + 1) % NUM_PVS_BUFFERS;
	out = base;

	if (!in)
	{
		/* no vis info, so make all visible */
		Mem_Set(out, 0xff, row);
		return base;
	}

	do
	{
		if (*in)
		{
			if (out - base < (65536 / 8))
			{
				*out++ = *in++;
			}
			else
			{
				in++;
				Com_DPrintf("warning: Mod_DecompressVis overrun (*in)\n");
			}
			continue;
		}

		c = in[1];
		in += 2;

		if ((out - base) + c > (65536 / 8))
		{
			c = (65536 / 8) - (out - base);
			Com_DPrintf("warning: Mod_DecompressVis overrun (zero)\n");
		}

		if (c > 0)
		{
			Mem_Zero(out, c);
			out += c;
		}
	}
	while (out - base < row && out - base < (65536 / 8));

	last_in = in_orig;
	last_base = base;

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
