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
