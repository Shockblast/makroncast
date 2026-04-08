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
 * This file implements all client side lighting
 *
 * =======================================================================
 */

#include "header/client.h"
#include "../common/header/memory.h"

typedef struct
{
	int length;
	float value[3];
	float map[MAX_QPATH];
} clightstyle_t;

clightstyle_t *cl_lightstyle = NULL;
int lastofs;

void
CL_ClearLightStyles(void)
{
	if (!cl_lightstyle)
	{
		DC_Debug("CL_ClearLightStyles: Allocating %d lightstyles (%db) from globals_island\n", 
				 MAX_LIGHTSTYLES, (int)(MAX_LIGHTSTYLES * sizeof(clightstyle_t)));
		cl_lightstyle = Mem_IslandAlloc(globals_island, MAX_LIGHTSTYLES * sizeof(clightstyle_t));
		if (!cl_lightstyle)
			Sys_Error("CL_ClearLightStyles: Failed to allocate lightstyles from globals_island");
	}

	memset(cl_lightstyle, 0, sizeof(clightstyle_t) * MAX_LIGHTSTYLES);
	lastofs = -1;
}


// TODO revisar esto con IA (doble for vs yquake2)
cdlight_t *
CL_AllocDlight(int key)
{
	int i;
	cdlight_t *dl;

	/* first look for an exact key match */
	if (key)
	{
		dl = cl_dlights;

		for (i = 0; i < MAX_DLIGHTS; i++, dl++)
		{
			if (dl->key == key)
			{
				return dl;
			}
		}
	}

	/* then look for anything else */
	dl = cl_dlights;

	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		if (dl->die < cl.time)
		{
			memset(dl, 0, sizeof(*dl));
			dl->key = key;
			return dl;
		}
	}

	/* Buffer is full: use Round Robin to avoid killing slot 0 (Player) */
	static int last_alloc = 1;

	if (last_alloc >= MAX_DLIGHTS)
	{
		last_alloc = 1;
	}

	dl = &cl_dlights[last_alloc];
	last_alloc++;

	/* Clean the structure to avoid inheriting stale color/decay values */
	memset(dl, 0, sizeof(*dl));
	dl->key = key;

	return dl;
}

void
CL_RunDLights(void)
{
	int i;
	cdlight_t *dl;

	dl = cl_dlights;

	for (i = 0; i < MAX_DLIGHTS; i++, dl++)
	{
		if (!dl->radius)
		{
			continue;
		}

		/* Vanilla Quake II behavior: expire as soon as die time is reached.
		   On Dreamcast, we cannot afford to keep lights alive longer than 
		   necessary due to fillrate and CPU overhead. */
		if (dl->die < cl.time)
		{
			dl->radius = 0;
			continue;
		}

		dl->radius -= cls.rframetime * dl->decay;

		if (dl->radius < 0)
		{
			dl->radius = 0;
		}
	}
}

