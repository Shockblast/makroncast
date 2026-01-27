/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Copyright (C) 2023-2024 Falco Girgis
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
 * This file implements the low level part of the Hunk_* memory system
 * for the Sega Dreamcast using KallistiOS.
 *
 * =======================================================================
 */

#include <malloc.h>
#include <errno.h>
#include <dc/sq.h>
#include "../../../common/header/common.h"

byte *membase;
size_t maxhunksize;
size_t curhunksize;

// Align header to 32 bytes so the payload (what Hunk_Alloc returns)
// is also aligned to 32 bytes. This allows using Store Queues and improves cache.
#define HUNK_HEADER_SIZE 32

void *
Hunk_Begin(int maxsize)
{
	// If an active hunk already exists, it's from a previous load (e.g. world map)
	// and we are starting a nested one (e.g. a model). We must not free the previous
	// hunk, because it is still in use. We simply 'disconnect' it from the global
	// state. The pointer to that memory block is kept by the requester
	// and will be freed later. This prevents a 'double-free' or 'use-after-free'
	// that corrupted memory.
	if (membase)
	{
		membase = NULL;
	}

	// Add a safety buffer for alignment padding (32-byte alignment in Hunk_Alloc).
	// This fixes overflow errors when loading models where the calculated size is too tight.
	maxsize += 4096;

	maxhunksize = maxsize + HUNK_HEADER_SIZE;
	curhunksize = 0;

	membase = (byte *)memalign(32, maxhunksize);

	if (membase == NULL)
	{
		Com_Printf("Hunk_Begin: memalign failed for %d bytes.\n", maxsize);
		return NULL;
	}

	*((size_t *)membase) = maxhunksize;

	return membase + HUNK_HEADER_SIZE;
}

void *
Hunk_Alloc(int size)
{
	byte *buf;

	if (!membase)
	{
		Sys_Error("Hunk_Alloc: Hunk has not been initialized (membase is NULL)");
	}

	size = (size + 31) & ~31;

	if (curhunksize + size > maxhunksize - HUNK_HEADER_SIZE)
	{
		Sys_Error("%s: overflow %d > %d",
			__func__, curhunksize + size, maxhunksize - HUNK_HEADER_SIZE);
	}

	buf = membase + HUNK_HEADER_SIZE + curhunksize;
	curhunksize += size;

	// Dreamcast Optimization:
	// 1. Invalidate cache for this range (because we are writing directly to RAM).
	// 2. Use Store Queues (sq_clr) to zero memory very quickly.
	// This mimics standard Q2 behavior (memset 0) but accelerated.
	dcache_inval_range((uintptr_t)buf, size);
	sq_clr(buf, size);

	return buf;
}

int
Hunk_End(void)
{
	return curhunksize;
}

void
Hunk_Free(void *base)
{
	if (base)
	{
		byte *m = ((byte *)base) - HUNK_HEADER_SIZE;

		// If we are freeing the active hunk, reset global variables
		// to avoid accessing freed memory (use-after-free).
		if (m == membase)
		{
			membase = NULL;
			curhunksize = 0;
			maxhunksize = 0;
		}
		free(m);
	}
}

size_t
Hunk_GetUsedMem(void)
{
	return curhunksize;
}