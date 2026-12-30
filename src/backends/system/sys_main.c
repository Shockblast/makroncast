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
 * This file implements all system dependent generic functions.
 *
 * =======================================================================
 */

/*
 * Makroncast - sys_main.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../../common/header/common.h"
#include "../hal_system.h"
#include "../filesystem/header/filesystem.h"
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>

#ifdef PLATFORM_DC
#include "../hal_fs.h"
#if ENABLE_METRICS
/* cl_diag.c, debug-only. */
extern void Frz_CrashReport(const char *kind, const char *text) __attribute__((weak));
#endif
#endif

/*
 * Sys_Init
 */
void Sys_Init(void)
{
	OS_Init();
}

/*
 * Sys_Milliseconds
 */
int Sys_Milliseconds(void)
{
	return OS_Milliseconds();
}

/*
 * Sys_DebugPrintf
 */
void Sys_DebugPrintf(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	OS_DebugPrintf(fmt, args);
	va_end(args);
}

/*
 * Sys_Error
 */
void Sys_Error(const char *error, ...)
{
	va_list argptr;
	static char string[1024];

	va_start(argptr, error);
	vsnprintf(string, 1024, error, argptr);
	va_end(argptr);

#ifdef PLATFORM_DC
	/* Flush fatal text first so CRASH can record the qconsole status,
	 * then let the crash report append to the console log and flush/close
	 * before OS_Error. Com_Error(ERR_FATAL) already closed it. */
	if (!Com_LogIsClosed())
	{
		Com_Printf("FATAL ERROR: %s\n", string);
		(void)Com_LogFlush(1);
#if ENABLE_METRICS
		if (Frz_CrashReport)
			Frz_CrashReport("sys_error", string);
#endif
		(void)Com_LogFlush(1);
		Com_LogFlushClose();
	}
#else
	Com_LogFlushClose();
#endif

	/* Give queued async VMU writes a chance to finish before dying. */
	FS_VMU_WaitWrites();
	OS_Error(string);
	abort();
}

/*
 * Sys_Quit
 */
void Sys_Quit(void)
{
#ifdef DEBUG_BUILD
	extern void MEM_PrintPeaks(void);
	MEM_PrintPeaks();
#endif
	FS_VMU_WaitWrites();
	OS_Quit();
	exit(0);
}

/*
 * Sys_Reboot
 */
void Sys_Reboot(void)
{
	OS_Reboot();
}

/*
 * STUBS and Passthrough for now
 */
void Sys_ConsoleOutput(char *string) {
	OS_ConsoleOutput(string);
}

/* Add other Sys_ functions as needed, calling Bridge_HW versions */
