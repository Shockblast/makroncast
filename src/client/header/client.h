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
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307,
 * USA.
 *
 * =======================================================================
 *
 * Main header for the client
 *
 * =======================================================================
 */

extern	cvar_t	*cl_blendalpha;
extern	cvar_t	*cl_stats_mem;
extern	cvar_t	*cl_stats_metrics;

extern cvar_t *cl_stats_metrics;
extern cvar_t *cl_stats_mem;
extern cvar_t *cl_showfps;

void SCR_DrawMemoryOverlay(void);
void SCR_DrawMetricsOverlay(void);

void R_ShutdownImages (void);
void R_FreeAllImages (void);
void Mod_FreeAll (void);

