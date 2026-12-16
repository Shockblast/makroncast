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
 * Header file for the console
 *
 * =======================================================================
 */

#ifndef CL_HEADER_CONSOLE_H
#define CL_HEADER_CONSOLE_H

/* =========== Defines =========== */

#define CON_INPUT_INDICATOR ']'
#define CON_INPUT_CURSOR 11

#define	NUM_CON_TIMES 4
#ifdef PLATFORM_DC
#define	CON_TEXTSIZE	8192	/* DC: the serial log is the scrollback that matters; was 32 KiB of BSS */
#else
#define	CON_TEXTSIZE	32768
#endif

/* =========== Typedefs =========== */

typedef struct {
	qboolean	initialized;
	char	text[CON_TEXTSIZE];
	int		current;
	int		x;
	int		display;
	int		ormask;
	int 	linewidth;
	int		totallines;
	float	cursorspeed;
	int		vislines;
	float	times[NUM_CON_TIMES];
} console_t;

/* =========== Extern variables =========== */

extern	console_t	con;

/* =========== Function prototypes =========== */

void Con_Init(void);
void Con_CheckResize(void);
void Con_DrawConsole(float frac);
void Con_DrawCharacter(int cx, int line, int num);
void Con_Print(char *txt);
void Con_CenteredPrint(char *text);
void Con_DrawNotify(void);
void Con_ClearNotify(void);
void Con_Clear_f(void);
void Con_Scroll(int delta);
void Con_ToggleConsole_f(void);

#endif
