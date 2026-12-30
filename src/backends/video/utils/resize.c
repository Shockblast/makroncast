/*
 * Makroncast - resize.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include <string.h>
#include "../refresh/r_shared.h"
#include "../../../common/header/memory.h"

qboolean
R_GenericResize(const byte *in, int inw, int inh,
                byte *out, int outw, int outh, int bpp)
{
	if (!in || !out || !inw || !inh || !outw || !outh || !bpp)
		return false;

	int xstep = (inw << 16) / outw;
	int ystep = (inh << 16) / outh;
	int yfrac = ystep >> 1;

	for (int y = 0; y < outh; y++, yfrac += ystep)
	{
		int srcy = yfrac >> 16;
		const byte *inrow = in + srcy * inw * bpp;
		byte *outrow = out + y * outw * bpp;
		int xfrac = xstep >> 1;

		for (int x = 0; x < outw; x++, xfrac += xstep)
		{
			int srcx = xfrac >> 16;
			memcpy(outrow + x * bpp, inrow + srcx * bpp, bpp);
		}
	}

	return true;
}
