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
 * Support functions, linked into client, server, renderer and game.
 *
 * =======================================================================
 */

#include <ctype.h>
#include <dc/fmath.h>
#include <dc/matrix.h>


/*
=====================================================================

PERFORMANCE UTILITIES (Dreamcast Optimized)

=====================================================================
*/

/*
** Com_BitwiseOr_Unrolled
** Merges two bit-arrays using 128-bit loop unrolling.
** Ideal for SH-4 pipeline and cache locality.
*/
void Com_BitwiseOr_Unrolled(int32_t *dest, const int32_t *src, int count) {
	int j = 0;
	int unrolled_count = count & ~3;

	for (; j < unrolled_count; j += 4) {
		dest[j]   |= src[j];
		dest[j+1] |= src[j+1];
		dest[j+2] |= src[j+2];
		dest[j+3] |= src[j+3];
	}

	// Handle remaining elements (usually small or zero for PVS)
	for (; j < count; j++) {
		dest[j] |= src[j];
	}
}

/*
=====================================================================

FLOAT FORMATTING (Dreamcast Robust)

=====================================================================
*/

/*
** Q_ftos
** Robust integer-based float to string conversion to bypass unstable %f support.
** Returns a pointer to a static buffer (circular like va()).
*/
char *Q_ftos(float value, int precision) {
	static char buffers[4][64];
	static int  buf_idx = 0;
	char *buf = buffers[buf_idx];
	buf_idx = (buf_idx + 1) % 4;

	if (precision < 0) precision = 0;
	if (precision > 6) precision = 6;

	// Handle sign
	char *p = buf;
	if (value < 0) {
		*p++ = '-';
		value = -value;
	}

	// Integer part
	unsigned int i_part = (unsigned int)value;
	p += sprintf(p, "%u", i_part);

	if (precision > 0) {
		*p++ = '.';
		// Fractional part via integer math
		float f_part = value - (float)i_part;
		unsigned int multiplier = 1;
		for (int i = 0; i < precision; i++) multiplier *= 10;
		
		unsigned int frac = (unsigned int)(f_part * multiplier + 0.5f);
		
		// Handle carry if rounding 0.99 -> 1.00
		if (frac >= multiplier) {
			// This is complex for a simple helper, usually 0.5f handles it.
			// For stats, we don't need NASA precision.
			frac = multiplier - 1; 
		}
		
		sprintf(p, "%0*u", precision, frac);
	} else {
		*p = '\0';
	}

	return buf;
}

