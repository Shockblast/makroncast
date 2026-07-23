/*
 * Makroncast - pvs.c
 *
 * [Tier 4 Override: Full Module Replacement]
 *
 * PVS decompression buffer allocated from StaticPool instead of BSS.
 */

#include "../ref_shared.h"

static byte *decompressed;

const byte *
Mod_DecompressVis(const byte *in, int row)
{
	int c;
	byte *out;

	if (!decompressed) {
		decompressed = Mem_IslandAlloc(globals_island, MAX_MAP_LEAFS / 8);
	}

	out = decompressed;

	if (!in)
	{
		while (row)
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
	while (out - decompressed < row);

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
