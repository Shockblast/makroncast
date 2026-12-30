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
 * Misc refresher functions
 *
 * =======================================================================
 */

/*
 * Makroncast - r_misc.c
 * 
 * Unified miscellaneous renderer functions (Screenshots, etc.)
 */

#include "r_shared.h"

/**
 * R_ScreenShot: Unified console command for taking screenshots.
 * 
 * Allocates a temporary buffer and asks the active renderer to fill it 
 * with RGB data, then passes it to the engine core for saving.
 */
void R_ScreenShot(void)
{
	int w = viddef.width;
	int h = viddef.height;
	byte *buffer;

	/* Software renderer uses its own internal buffer size which might 
	 * differ from viddef if there's scaling involved, but for now 
	 * we use the defined drawable area. */
	
	buffer = (byte *)Mem_AllocTagged(w * h * 3, TAG_RENDER_TEMP);
	if (!buffer)
	{
		Com_Printf("R_ScreenShot: Failed to allocate %d bytes\n", w * h * 3);
		return;
	}

	/* Bridge to active renderer implementation */
	R_GetScreenPixels(buffer, w, h);

	/* Pass to engine core to write the file (scrnshot/shotNNNN.tga) */
	VID_WriteScreenshot(w, h, 3, buffer);

	Mem_Free(buffer);
}
