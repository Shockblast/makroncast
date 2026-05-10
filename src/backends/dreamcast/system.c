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

#include <kos.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <arch/arch.h>
#include <arch/timer.h>
#include <ramcast.h>
#include "../../common/header/common.h"
#include "../../common/header/glob.h"
#include "../../common/header/memory.h"
#include "../../game/header/game.h"

// Manual declarations for heartbeat log to avoid header hell
typedef enum {
	ca_uninitialized,
	ca_disconnected,
	ca_connecting,
	ca_connected,
	ca_active
} connstate_t;

typedef struct {
	connstate_t state;
	// ... other fields ignored
} client_static_minimal_t;

extern client_static_minimal_t cls;

// No stdin/terminal in Dreamcast
qboolean stdin_active = false;
static qboolean color_active = false;
char cfgdir[MAX_OSPATH] = "/";
static char basedir[MAX_OSPATH] = "/cd";
extern FILE *logfile;

void Sys_DebugPrintf(const char *fmt, ...) {
#ifdef DC_DEBUG
	va_list args;
	static char buffer[2048]; // Static to avoid consuming stack and prevent crash in debug

	va_start(args, fmt);
	vsnprintf(buffer, sizeof(buffer), fmt, args);
	va_end(args);

	dbgio_printf("%s", buffer);
#endif
}

void Sys_Reboot(void)
{
	CL_Shutdown();
	Qcommon_Shutdown();
	Sys_DebugPrintf("Rebooting...\n");
	arch_reboot();
}

void Sys_Error(const char *error, ...)
{
	va_list argptr;
	static char string[1024];

	// Brutal emergency output
	dbgio_printf("\n\n*** FATAL ENGINE ERROR ***\n");

	va_start(argptr, error);
	vsnprintf(string, 1024, error, argptr);
	va_end(argptr);

	dbgio_printf("Error: %s\n", string);
	dbgio_flush();
	
	// Infinite loop to freeze screen and read error
	while(1) {
		timer_spin_sleep(1000);
	}
}

void Sys_Quit(void)
{
	CL_Shutdown();

	if (logfile)
	{
		fclose(logfile);
		logfile = NULL;
	}
	Qcommon_Shutdown();
	Sys_DebugPrintf("------------------------------------\n");
	
	Sys_DebugPrintf("Exiting to BIOS...\n");
	arch_exit(); /* Return to loader/BIOS */
}

static void Mem_DumpMap_f(void)
{
	Mem_DumpMap();
}

static void Mem_Stats_f(void)
{
	Mem_Stats();
}

void Sys_Init(void)
{
	Sys_DebugPrintf("DEBUG: Sys_Init called. Initializing system...\n");

	// Configure SH-4 FPU for Quake 2
	Sys_SetupFPU();
	
	// Redirect ramcast logs to Com_Printf and add command
	Mem_SetPrintFunc((void (*)(const char *, ...))Com_Printf);
	Cmd_AddCommand("mem_map", Mem_DumpMap_f);
	Cmd_AddCommand("mem_stats", Mem_Stats_f);
	Cmd_AddCommand("mem_analyze", Mem_Analyze_f);

	Cmd_AddCommand("reboot", Sys_Reboot);

	// Maple devices initialization
	// IN_Init(); // Removed: Handled by client/input/maple.c 
	
	// Check for PC Filesystem (dcload-ip / lxdream)
	DIR *d = opendir("/pc");
	if (d) {
		closedir(d);
		Q_strlcpy(basedir, "/pc", sizeof(basedir));
		Sys_DebugPrintf("Sys_Init: Host Filesystem (/pc) detected. Using it as root.\n");
	}
	else
	{
		Q_strlcpy(basedir, "/cd", sizeof(basedir));
		Sys_DebugPrintf("Sys_Init: using CD Filesystem (/cd).\n");
	}

	// No terminal/console colors in Dreamcast
	color_active = false;
	Sys_ConsoleOutput("Terminal has no colors support.\n");
}


char *Sys_ConsoleInput(void)
{
	// No stdin in Dreamcast
	return NULL;
}

void Sys_Memset(void* dest, int value, size_t count)
{
    memset(dest, value, count);
}

void Sys_Memset32(void* dest, uint32_t value, size_t count)
{
	uint32_t *dest32 = (uint32_t *)dest;
	uint32_t *sq;
	
	// Si el tamaño es pequeño o no está alineado a 32 bytes, usamos un bucle simple
	if (count < 32 || ((uintptr_t)dest & 31))
	{
		size_t words = count >> 2;
		for (size_t i = 0; i < words; i++)
			dest32[i] = value;
		return;
	}

	// Usar Store Queues para bloques de 32 bytes
	sq = (uint32_t *)(0xe0000000 | (((uintptr_t)dest) & 0x03ffffe0));
	
	while (count >= 32)
	{
		// Llenar la cola de 32 bytes
		sq[0] = value; sq[1] = value; sq[2] = value; sq[3] = value;
		sq[4] = value; sq[5] = value; sq[6] = value; sq[7] = value;
		
		// Disparar
		__asm__("pref @%0" : : "r"(sq));
		
		sq += 8; // Avanzar 32 bytes en el espacio de la SQ
		count -= 32;
	}

	// Resto
	if (count > 0)
	{
		dest32 = (uint32_t *)(((uintptr_t)dest & ~31) + (sq - (uint32_t *)0xe0000000));
		size_t words = count >> 2;
		for (size_t i = 0; i < words; i++)
			dest32[i] = value;
	}
}

void Sys_ConsoleOutput(char *string)
{
	// Output to serial/debug
	Sys_DebugPrintf("%s", string);
}

long long Sys_Microseconds(void)
{
	// Use KOS timer with microsecond precision
	return (long long)timer_us_gettime64();
}

int Sys_Milliseconds(void)
{
	return (int)timer_ms_gettime64();
}

void Sys_Nanosleep(int nanosec)
{
	// KOS doesn't have a direct nanosleep, but we can use timer_spin_sleep
	if (nanosec > 0)
	{
		timer_spin_sleep(nanosec / 1000);
	}
}

/*
** Sys_BitwiseOr (Dreamcast Optimized)
** Merges two bit-arrays using 128-bit loop unrolling.
** Ideal for SH-4 pipeline and cache locality.
*/
void Sys_BitwiseOr(int32_t *dest, const int32_t *src, int count) {
	int j = 0;
	int unrolled_count = count & ~3;

	for (; j < unrolled_count; j += 4) {
		dest[j]   |= src[j];
		dest[j+1] |= src[j+1];
		dest[j+2] |= src[j+2];
		dest[j+3] |= src[j+3];
	}

	for (; j < count; j++) {
		dest[j] |= src[j];
	}
}

/*
** Sys_FloatToString (Dreamcast Robust)
** Robust integer-based float to string conversion to bypass unstable %f support.
*/
char *Sys_FloatToString(float value, int precision) {
	static char buffers[4][64];
	static int  buf_idx = 0;
	char *buf = buffers[buf_idx];
	buf_idx = (buf_idx + 1) % 4;

	if (precision < 0) precision = 0;
	if (precision > 6) precision = 6;

	char *p = buf;
	if (value < 0) {
		*p++ = '-';
		value = -value;
	}

	unsigned int i_part = (unsigned int)value;
	p += sprintf(p, "%u", i_part);

	if (precision > 0) {
		*p++ = '.';
		float f_part = value - (float)i_part;
		unsigned int multiplier = 1;
		for (int i = 0; i < precision; i++) multiplier *= 10;
		unsigned int frac = (unsigned int)(f_part * multiplier + 0.5f);
		if (frac >= multiplier) frac = multiplier - 1; 
		sprintf(p, "%0*u", precision, frac);
	} else {
		*p = '\0';
	}

	return buf;
}

void Sys_CpuPause(void)
{
	// Use KOS hardware timer for precise microsecond delay
	// This is more efficient than a manual busy-wait loop
	// Uses TMU1 (Timer Unit 1) of the SH-4
	timer_spin_delay_us(5);
}


// File/dir search implementation for KOS
static DIR *f_dir = NULL;
static char f_dirpath[MAX_OSPATH];
static char f_pattern[MAX_OSPATH];

char *Sys_FindFirst(const char *path, unsigned musthave, unsigned canhave)
{
	char *p;

	if (f_dir)
	{
		closedir(f_dir);
		f_dir = NULL;
	}

	// Separate path and pattern
	Q_strlcpy(f_dirpath, path, sizeof(f_dirpath));
	p = strrchr(f_dirpath, '/');
	if (p)
	{
		*p = 0;
		Q_strlcpy(f_pattern, p + 1, sizeof(f_pattern));
	}
	else
	{
		Q_strlcpy(f_pattern, f_dirpath, sizeof(f_pattern));
		Q_strlcpy(f_dirpath, ".", sizeof(f_dirpath));
	}

	f_dir = opendir(f_dirpath);
	if (!f_dir)
		return NULL;

	return Sys_FindNext(musthave, canhave);
}

char *Sys_FindNext(unsigned musthave, unsigned canhave)
{
	struct dirent *d;

	if (!f_dir)
		return NULL;

	while ((d = readdir(f_dir)) != NULL)
	{
		// Simple pattern matching (suffix check for *.ext)
		if (f_pattern[0] == '*')
		{
			char *ext = strrchr(d->d_name, '.');
			char *pat_ext = strrchr(f_pattern, '.');
			if (pat_ext && (!ext || Q_stricmp(ext, pat_ext) != 0))
				continue;
		}
		else if (Q_stricmp(d->d_name, f_pattern) != 0)
		{
			continue;
		}

		// Check attributes (directory vs file)
		if (musthave & SFF_SUBDIR && !(d->d_type & DT_DIR))
			continue;
		if ((canhave & SFF_SUBDIR) == 0 && (d->d_type & DT_DIR))
			continue;

		return d->d_name;
	}

	return NULL;
}
void Sys_FindClose(void)
{
	if (f_dir)
	{
		closedir(f_dir);
		f_dir = NULL;
	}
}

void Sys_UnloadGame(void)
{
}

extern void *GetGameAPI(void *import);
extern void *GetRefAPI(void *import);

void *Sys_GetGameAPI(void *parms)
{
	// No dynamic library support
	return GetGameAPI(parms);
}

void Sys_Mkdir(const char *path)
{
	fs_mkdir(path);
}

qboolean Sys_IsDir(const char *path)
{
	DIR *d = opendir(path);
	if (d)
	{
		closedir(d);
		return true;
	}
	return false;
}

qboolean Sys_IsFile(const char *path)
{
	FILE *f = fopen(path, "r");
	if (f)
	{
		fclose(f);
		return true;
	}
	return false;
}

char *Sys_GetHomeDir(void)
{
	// Use RAM disk for temporary config/saves.
	// TODO: Implement VMU support (e.g. /vmu/a1)
	static char gdir[MAX_OSPATH] = "/ram";
	return gdir;
}

void Sys_Remove(const char *path)
{
	fs_unlink(path);
}

int Sys_Rename(const char *from, const char *to)
{
	return fs_rename(from, to);
}

void Sys_RemoveDir(const char *path)
{
	// Not implemented
}

qboolean Sys_Realpath(const char *in, char *out, size_t size)
{
	// Not supported
	Q_strlcpy(out, in, size);
	return true;
}

void *Sys_GetProcAddress(void *handle, const char *sym)
{
	if (strcmp(sym, "GetRefAPI") == 0)
		return (void *)GetRefAPI;
	if (strcmp(sym, "GetGameAPI") == 0)
		return (void *)GetGameAPI;

	return NULL;
}

void Sys_FreeLibrary(void *handle)
{
}

void *Sys_LoadLibrary(const char *path, const char *sym, void **handle)
{
	// Static linking support: return a dummy handle if requesting renderer or game
	if (strstr(path, "ref_") || strstr(path, "game"))
	{
		return (void *)1;
	}

	return NULL;
}

void Sys_GetWorkDir(char *buffer, size_t len)
{
	Q_strlcpy(buffer, basedir, len);
}

qboolean Sys_SetWorkDir(char *path)
{
	// Not supported
	return false;
}
