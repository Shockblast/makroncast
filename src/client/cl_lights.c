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
} clightstyle_t;

/* 
 * Dreamcast: Located in globals_island to prevent heap fragmentation 
 * and support persistent state.
 */
clightstyle_t *cl_lightstyle = NULL;
static mem_buffer_t cl_lightstyle_buf = NULL;
int lastofs;

cdlight_t cl_dlights[MAX_DLIGHTS];

/*
=====================================================================

LIGHT STYLES

=====================================================================
*/

void
CL_ClearLightStyles(void)
{
	if (!cl_lightstyle_buf)
	{
		Com_DPrintf("CL_ClearLightStyles: Allocating %d lightstyles (%db) from managed heap\n",
				MAX_LIGHTSTYLES, (int)(MAX_LIGHTSTYLES * sizeof(clightstyle_t)));
		cl_lightstyle_buf = Mem_BufferCreateDynamic(
								"cl_lightstyle",
								MAX_LIGHTSTYLES * sizeof(clightstyle_t),
								MAX_LIGHTSTYLES * sizeof(clightstyle_t),
								TAG_CLIENT
							);

		if (!cl_lightstyle_buf)
			Com_Error(ERR_FATAL, "CL_ClearLightStyles: Failed to allocate lightstyles from managed heap (managed used=%u/%u, total used=%u)\n",
					(unsigned)MEM_GetManagedUsed(), (unsigned)MEM_GetManagedCapacity(),
					(unsigned)MEM_GetTotalUsed());

		cl_lightstyle = Mem_BufferData(cl_lightstyle_buf);
	}

	Mem_Zero(cl_lightstyle, sizeof(clightstyle_t) * MAX_LIGHTSTYLES);
	lastofs = -1;
}

void
CL_RunLightStyles(void)
{
	int ofs;
	int i;
	clightstyle_t *ls;

	if (!cl_lightstyle)
		return;

	ofs = cl.time / 100;

	if (ofs == lastofs)
	{
		return;
	}

	lastofs = ofs;

	for (i = 0, ls = cl_lightstyle; i < MAX_LIGHTSTYLES; i++, ls++)
	{
		if (!ls->length)
		{
			ls->value[0] = ls->value[1] = ls->value[2] = 1.0;
			continue;
		}

		{
			const char *s = cl.configstrings[CS_LIGHTS + i];
			int len = (int)strlen(s);
			char c;
			float v;

			if (!len)
			{
				ls->length = 0;
				ls->value[0] = ls->value[1] = ls->value[2] = 1.0;
				continue;
			}
			ls->length = len;
			c = s[(len == 1) ? 0 : (ofs % len)];
			v = (float)(c - 'a') / (float)('m' - 'a');
			ls->value[0] = ls->value[1] = ls->value[2] = v;
		}
	}
}

void
CL_SetLightstyle(int i)
{
	char *s;
	int j;

	if (!cl_lightstyle || i < 0 || i >= MAX_LIGHTSTYLES)
		return;

	s = cl.configstrings[i + CS_LIGHTS];

	j = (int)strlen(s);
	cl_lightstyle[i].length = j;
}

void
CL_AddLightStyles(void)
{
	int i;
	clightstyle_t *ls;

	if (!cl_lightstyle)
		return;

	for (i = 0, ls = cl_lightstyle; i < MAX_LIGHTSTYLES; i++, ls++)
	{
		V_AddLightStyle(i, ls->value[0], ls->value[1], ls->value[2]);
	}
}

/*
=====================================================================

DYNAMIC LIGHTS

=====================================================================
*/

void
CL_ClearDlights(void)
{
	Mem_Zero(cl_dlights, sizeof(cl_dlights));
}

/*
** CL_AllocDlight
** Optimized for Dreamcast: Uses Round Robin fallback to prevent 
** accidental overwriting of slot 0 (Player light) when full.
*/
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
			Mem_Zero(dl, sizeof(*dl));
			dl->key = key;
			dl->additive = 1;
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
	Mem_Zero(dl, sizeof(*dl));
	dl->key = key;
	dl->additive = 1;

	return dl;
}

void
CL_NewDlight(int key, float x, float y, float z, float radius, float time)
{
	cdlight_t *dl;

	dl = CL_AllocDlight(key);
	dl->origin[0] = x;
	dl->origin[1] = y;
	dl->origin[2] = z;
	dl->radius = radius;
	dl->die = (int)cl.time + (int)time;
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

void
CL_AddDLights(void)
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

		if (dl->additive)
		{
			V_AddAdditiveLight(dl->origin, dl->radius, dl->color[0], dl->color[1], dl->color[2]);
		}
		else
		{
			V_AddLight(dl->origin, dl->radius, dl->color[0], dl->color[1], dl->color[2]);
		}
	}
}
