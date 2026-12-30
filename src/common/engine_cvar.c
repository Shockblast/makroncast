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
 * Platform independent initialization, main loop and frame handling.
 *
 * =======================================================================
 */

/*
 * Makroncast - engine_cvar.c
 *
 * Central registration for all engine-level cvars.
 */

#include "header/common.h"

/* From frame.c */
cvar_t *developer;
cvar_t *modder;
cvar_t *timescale;
cvar_t *fixedtime;
cvar_t *dedicated;
cvar_t *busywait;
cvar_t *vid_maxfps;
cvar_t *host_speeds;
cvar_t *log_stats;
cvar_t *showtrace;

/* From clientserver.c (declared there, registered here) */
extern cvar_t *color_terminal;
extern cvar_t *logfile_active;
extern cvar_t *log_sync;
extern cvar_t *log_serial;

/* From cl_cvar.c (moved here - cl_ prefixed but engine-owned) */
cvar_t *cl_maxfps;
cvar_t *cl_async;
cvar_t *cl_timedemo;

/* From netchan.c */
cvar_t *showpackets;
cvar_t *showdrop;
cvar_t *qport;

/* From collision.c */
cvar_t *map_noareas;

void
Engine_Cvar_Init(void)
{
	developer = Cvar_Get("developer", "0", 0);
	fixedtime = Cvar_Get("fixedtime", "0", 0);
	modder = Cvar_Get("modder", "0", 0);
	timescale = Cvar_Get("timescale", "1", 0);

	color_terminal = Cvar_Get("colorterminal", "1", CVAR_ARCHIVE);
	logfile_active = Cvar_Get("logfile", "1", CVAR_ARCHIVE);
	log_sync = Cvar_Get("log_sync", "0", CVAR_ARCHIVE);
	log_serial = Cvar_Get("log_serial", "1", CVAR_ARCHIVE);

	cl_maxfps = Cvar_Get("cl_maxfps", "-1", CVAR_ARCHIVE);
	cl_async = Cvar_Get("cl_async", "1", CVAR_ARCHIVE);
	cl_timedemo = Cvar_Get("timedemo", "0", 0);

	Cvar_Get("version", va("%s %s %s %s", YQ2VERSION, YQ2ARCH, BUILD_DATE, YQ2OSTYPE),
		CVAR_SERVERINFO | CVAR_NOSET);

#ifndef DEDICATED_ONLY
	busywait = Cvar_Get("busywait", "1", CVAR_ARCHIVE);
	dedicated = Cvar_Get("dedicated", "0", CVAR_NOSET);
	vid_maxfps = Cvar_Get("vid_maxfps", "300", CVAR_ARCHIVE);
	host_speeds = Cvar_Get("host_speeds", "0", 0);
	log_stats = Cvar_Get("log_stats", "0", 0);
	showtrace = Cvar_Get("showtrace", "0", 0);
#else
	dedicated = Cvar_Get("dedicated", "1", CVAR_NOSET);
#endif

	/* from netchan.c */
	showpackets = Cvar_Get("showpackets", "0", 0);
	showdrop = Cvar_Get("showdrop", "0", 0);
	qport = Cvar_Get("qport", va("%i", (int)(Sys_Time(NULL) & 0xffff)), CVAR_NOSET);

	/* from collision.c */
	map_noareas = Cvar_Get("map_noareas", "0", 0);
}
