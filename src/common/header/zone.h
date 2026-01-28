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
 * Header file to the zone malloc
 *
 * =======================================================================
 */

#ifndef CO_ZONE_H
#define CO_ZONE_H

typedef struct zhead_s
{
	struct zhead_s	*prev, *next;
	short	magic;
	short	tag; /* for group free */
	int		size;
} zhead_t;

#define TAG_GAME		0
#define TAG_UI			1
#define TAG_MODEL		2
#define TAG_MAP			3
#define TAG_TEXTURE		4
#define TAG_FILESYSTEM		5
#define TAG_RENDERER		6
#define TAG_SOUND		7
#define TAG_CMD			8
#define TAG_CVAR		9
#define TAG_LIBS		10

void *Z_TagMalloc(int size, int tag);
void *Z_TagCalloc(int size, int tag);
void *Z_TagRealloc(void *ptr, int size, int tag);
void *Z_Malloc(int size);
void *Z_Calloc(int size);
void *Z_Realloc(void *ptr, int size);
void Z_Free(void *ptr);
void Z_FreeTags(int tag);

void Z_Stats_f (void);

#endif
