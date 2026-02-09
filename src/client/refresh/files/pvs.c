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

static YQ2_ALIGNAS_TYPE(int) byte *decompressed = NULL;


/*
===================
Mod_DecompressVis
===================
*/
const byte *
Mod_DecompressVis(const byte *in, int row)
{
	int c;
	byte *out;

	if (!decompressed)
	{
		DC_Debug("%s: Allocating decompressed buffer (%d KB) from globals_island\n", __func__, (int)(MAX_MAP_LEAFS/8 / 1024));
		decompressed = Mem_IslandAlloc(globals_island, MAX_MAP_LEAFS/8);
		if (!decompressed)
			Sys_Error("Mod_DecompressVis: Failed to allocate decompressed buffer");
	}

	out = decompressed;

	if (!in)
	{
		/* no vis info, so make all visible */
		Mem_Set(out, 0xff, row);
		return decompressed;
	}

	do
	{
		if (*in)
		{
			if (out - decompressed < (MAX_MAP_LEAFS / 8))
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

		if ((out - decompressed) + c > (MAX_MAP_LEAFS / 8))
		{
			c = (MAX_MAP_LEAFS / 8) - (out - decompressed);
			Com_DPrintf("warning: Mod_DecompressVis overrun (zero)\n");
		}

		if (c > 0)
		{
			Mem_Zero(out, c);
			out += c;
		}
	}
	while (out - decompressed < row && out - decompressed < (MAX_MAP_LEAFS / 8));

	return decompressed;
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
