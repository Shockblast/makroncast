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
 * Makroncast - sys_dc.c
 */

#include "../hal_system.h"
#include <kos.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <arch/arch.h>
#include <arch/timer.h>
#include "../hal_fs.h"
#include "../hal_ram.h"
#include "../../common/header/common.h"
#include "../../common/header/glob.h"
#include "../../common/header/memory.h"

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

// Global frame time
int sys_frame_time;

const char *Sys_GetEnv(const char *name)
{
	(void)name;
	return NULL;
}

int Sys_SetEnv(const char *name, const char *value)
{
	(void)name;
	(void)value;
	return -1;
}

time_t Sys_Time(time_t *t)
{
	return time(t);
}

struct tm *Sys_LocalTime(const time_t *t)
{
	return t ? localtime(t) : NULL;
}

void OS_ConsoleOutput(const char *string)
{
#if defined(DC_DEBUG) && defined(WITH_SERIAL)
	if (string)
	{
		write(1, string, strlen(string));
	}
#else
	(void)string;
#endif
}

void OS_DebugPrintf(const char *fmt, va_list args) {
#if defined(DC_DEBUG) && defined(WITH_SERIAL)
	/* Format to static buffer and write to fd 1 directly.
	   Avoids printf/vprintf (which triggers __sinit → malloc → crash
	   when dlmalloc state was zeroed by BSS clearing after arch_exec).
	   Requires WITH_SERIAL=yes in config.mk: on DreamShell / SD-adapter
	   boots SCIF traffic can disturb the SD card in SPI mode. */
	static char buffer[2048];
	vsnprintf(buffer, sizeof(buffer), fmt, args);
	OS_ConsoleOutput(buffer);
#else
	(void)fmt;
	(void)args;
#endif
}

void OS_Reboot(void)
{
	FS_VMU_WaitWrites();
	CL_Shutdown();
	Com_LogFlushClose();
	Qcommon_Shutdown();
	Sys_DebugPrintf("Rebooting...\n");
	arch_reboot();
}

void OS_Error(const char *error_msg)
{
	/* Use write(1,...) - safe at any init stage, no malloc. */
	write(1, "\n\n*** FATAL ENGINE ERROR ***\n", 29);
	write(1, "Error: ", 7);
	if (error_msg) {
		write(1, error_msg, strlen(error_msg));
	}
	write(1, "\n", 1);
	
	/* Draw fatal error visually on screen so it is visible without a serial cable */
	vid_set_mode(DM_640x480, PM_RGB565);
	vid_clear(120, 0, 0);
	bfont_set_encoding(BFONT_CODE_ISO8859_1);
	bfont_draw_str_vram_fmt(20, 40, 1, "*** MAKRONCAST FATAL ERROR ***");
	bfont_draw_str_vram_fmt(20, 70, 1, "The engine halted with the following error:");
	if (error_msg) {
		bfont_draw_str_vram_fmt(20, 110, 1, "%s", error_msg);
	}
	bfont_draw_str_vram_fmt(20, 200, 1, "Console frozen. Reset Dreamcast to continue.");

	// Infinite loop to freeze screen and read error
	while(1) {
		thd_sleep(1000);
	}
}

void OS_Quit(void)
{
	CL_Shutdown();
	Com_LogFlushClose();
	Qcommon_Shutdown();
	Sys_DebugPrintf("------------------------------------\n");
	
	Sys_DebugPrintf("Exiting to BIOS...\n");
	arch_set_exit_path(ARCH_EXIT_MENU);
	arch_exit(); /* BIOS system menu (was: loader return) */
}

/*
 * Console buffer for ramcast reports: the emit wrappers format lines and
 * append them here (no Com_Printf inside the ramcast lock), then the buffer
 * is re-emitted through Com_Printf in 1 KB chunks so it reaches the Quake
 * console, serial output, qconsole.log and the RAM log ring.
 */
#define SYS_CAP_SIZE 4096
static char sys_cap_buf[SYS_CAP_SIZE];
static int sys_cap_len;
static qboolean sys_cap_truncated;
static int sys_cap_tag;
static size_t sys_cap_min_size;

static void Sys_CapLine(const char *line)
{
	int len, avail, n;

	if (!line)
		return;
	len = (int)strlen(line);
	avail = SYS_CAP_SIZE - 1 - sys_cap_len;
	n = (len < avail) ? len : avail;
	if (n < len)
		sys_cap_truncated = true;
	if (n > 0)
	{
		memcpy(sys_cap_buf + sys_cap_len, line, (size_t)n);
		sys_cap_len += n;
	}
}

static void Sys_CapFlush(void)
{
	char tmp[1001];
	int len;
	int chunk;
	size_t off;

	len = sys_cap_len;
	sys_cap_buf[len] = '\0';
	off = 0;
	while (off < (size_t)len)
	{
		chunk = len - (int)off;
		if (chunk > 1000)
		{
			chunk = 1000;
		}
		memcpy(tmp, sys_cap_buf + off, (size_t)chunk);
		tmp[chunk] = '\0';
		Com_Printf("%s", tmp);
		off += (size_t)chunk;
	}
	if (sys_cap_truncated || len >= SYS_CAP_SIZE - 1)
	{
		Com_Printf("\n(capture truncated at %d bytes)\n", SYS_CAP_SIZE - 1);
	}
	sys_cap_len = 0;
	sys_cap_truncated = false;
	sys_cap_buf[0] = '\0';
}

static void Sys_CapReset(void)
{
	sys_cap_len = 0;
	sys_cap_truncated = false;
}

static void Mem_DumpTag_f(void)
{
	/* mem_dumptag <tag> [min_bytes]: list live managed blocks of a tag.
	 * Tags (memory.h, base 1025): VAR 1042, TEMP 1041, GAME 1043,
	 * LEVEL 1044, RENDER_TEMP 1033, LIBS 1039. */
	sys_cap_tag = (Cmd_Argc() > 1) ? atoi(Cmd_Argv(1)) : 0;
	sys_cap_min_size = (Cmd_Argc() > 2) ?
		(size_t)strtoul(Cmd_Argv(2), NULL, 0) : 0;
	Sys_CapReset();
	MEM_DumpTagEmit(sys_cap_tag, sys_cap_min_size, Sys_CapLine);
	Sys_CapFlush();
}

static void Mem_DumpMap_f(void)
{
	Sys_CapReset();
	MEM_DumpMapEmit(Sys_CapLine);
	Sys_CapFlush();
}

static void Mem_Stats_f(void)
{
	Sys_CapReset();
	MEM_StatsEmit(Sys_CapLine);
	Sys_CapFlush();
}

/* Scheduler tick override (dev experiment): thd_set_hz(1) effectively
   disables periodic preemption — scheduling then happens only at
   block/wake points (genwait/sem/pvr waits), which is the closest
   supported thing to running without the KOS scheduler. Lets us A/B
   whether the 100 Hz tick is implicated in low-fps judder on HW.
   Runtime-only; does not persist across reboot. */
static void Sys_ThdHz_f(void)
{
	int hz;
	int rc;

	if (Cmd_Argc() < 2) {
		Com_Printf("thd_hz: current %u Hz (usage: thd_hz <1-1000>)\n", thd_get_hz());
		return;
	}
	hz = atoi(Cmd_Argv(1));
	rc = thd_set_hz((unsigned int)hz);
	if (rc == 0)
		Com_Printf("thd_hz: scheduler tick now %u Hz\n", thd_get_hz());
	else
		Com_Printf("thd_hz: rejected %d (valid 1-1000)\n", hz);
}

#if ENABLE_METRICS
static void Sys_SDInfo_f(void);
#endif

void OS_Init(void)
{
	Sys_DebugPrintf("DEBUG: Sys_Init called. Initializing system...\n");

	// Configure SH-4 FPU for Quake 2
	CPU_SetupFPU();
	
	Cmd_AddCommand("mem_map", Mem_DumpMap_f);
	Cmd_AddCommand("mem_dumptag", Mem_DumpTag_f);
	Cmd_AddCommand("mem_stats", Mem_Stats_f);
#if ENABLE_METRICS
	Cmd_AddCommand("logflush", Com_FlushLog_f);
	Cmd_AddCommand("sdinfo", Sys_SDInfo_f);
#endif
#ifndef DEBUG_BUILD
	/* mem_analyze/buffers/find also live in cvars_stub (debug builds):
	   registering both adds duplicate console entries. Release keeps
	   them here so the commands exist without metrics. */
	Cmd_AddCommand("mem_analyze", Mem_Analyze_f);
	Cmd_AddCommand("mem_check", Mem_Check_f);
	Cmd_AddCommand("mem_buffers", Mem_Buffers_f);
	Cmd_AddCommand("mem_buffer_find", Mem_BufferFind_f);
#endif

	Cmd_AddCommand("reboot", OS_Reboot);
	Cmd_AddCommand("thd_hz", Sys_ThdHz_f);

	// Maple devices initialization
	// IN_Init(); // Removed: Handled by client/input/maple.c 
	
	char work[MAX_OSPATH];
	Sys_GetWorkDir(work, sizeof(work));
	Sys_DebugPrintf("Sys_Init: Using root directory: %s\n", work);

	/* Force basedir to /pc/ (dcload chroot) or /cd/ (ISO9660).
	   FS_InitFilesystem already created the "basedir" cvar with "."
	   as default; we override it here before any game-data access. */
	Cvar_Set("basedir", work);

	// No terminal/console colors in Dreamcast
	color_active = false;
	Sys_ConsoleOutput("Terminal has no colors support.\n");
}


char *Sys_ConsoleInput(void)
{
	// No stdin in Dreamcast
	return NULL;
}

long long Sys_Microseconds(void)
{
	// Use KOS timer with microsecond precision
	return (long long)timer_us_gettime64();
}

int OS_Milliseconds(void)
{
	return (int)timer_ms_gettime64();
}

void Sys_Nanosleep(int nanosec)
{
	// KOS doesn't have a direct nanosleep, but thd_sleep yields
	// the timeslice instead of busy-spinning.
	if (nanosec > 0)
	{
		thd_sleep(nanosec / 1000);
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
	if (value != value) {
		Q_strlcpy(buf, "nan", sizeof(buffers[0]));
		return buf;
	}
	if (value > 1.0e9f || value < -1.0e9f) {
		Q_strlcpy(buf, value < 0 ? "-inf" : "inf", sizeof(buffers[0]));
		return buf;
	}
	if (value < 0) {
		*p++ = '-';
		value = -value;
	}

	unsigned int i_part = (unsigned int)value;
	p += snprintf(p, sizeof(buffers[0]) - (size_t)(p - buf), "%u", i_part);

	if (precision > 0) {
		*p++ = '.';
		float f_part = value - (float)i_part;
		unsigned int multiplier = 1;
		for (int i = 0; i < precision; i++) multiplier *= 10;
		unsigned int frac = (unsigned int)(f_part * multiplier + 0.5f);
		if (frac >= multiplier) frac = multiplier - 1; 
		snprintf(p, sizeof(buffers[0]) - (size_t)(p - buf),
			"%0*u", precision, frac);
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

/*
 * Sys_ThreadYield (Dreamcast cooperative yield, busywait 2)
 *
 * Yields the remainder of the timeslice (thd_pass) instead of sleeping
 * or spinning: the KOS streaming thread (snd_stream music/cinematics)
 * and the ALdc pump run promptly, while the frame clock keeps spin
 * precision (no sleep quantum is added, unlike Sys_Nanosleep which
 * wakes on the ~10 ms scheduler tick and caps the framerate).
 */
void Sys_ThreadYield(void)
{
	thd_pass();
}


// File/dir search implementation for KOS
static DIR *f_dir = NULL;
static char f_dirpath[MAX_OSPATH];
static char f_pattern[MAX_OSPATH];
static char f_findpath[MAX_OSPATH];

char *Sys_FindFirst(const char *path, unsigned musthave, unsigned canthave)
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

	/* PC parity: a bare *.* means everything. */
	if (strcmp(f_pattern, "*.*") == 0)
	{
		Q_strlcpy(f_pattern, "*", sizeof(f_pattern));
	}

	return Sys_FindNext(musthave, canthave);
}

char *Sys_FindNext(unsigned musthave, unsigned canthave)
{
	struct dirent *d;

	if (!f_dir)
		return NULL;

	while ((d = readdir(f_dir)) != NULL)
	{
		if ((strcmp(d->d_name, ".") == 0) || (strcmp(d->d_name, "..") == 0))
		{
			continue;
		}

		/* Real glob matching like the PC backend (*, ?, [...]). */
		if (!glob_match(f_pattern, d->d_name))
		{
			continue;
		}

		/* Check attributes (directory vs file): SFF_SUBDIR only filters
		 * when requested, like the PC backend. FS_ListFiles(..., 0, 0)
		 * must return directories too (player/model and mod scans). */
		if ((musthave & SFF_SUBDIR) && d->d_type != DT_DIR)
			continue;
		if ((canthave & SFF_SUBDIR) && d->d_type == DT_DIR)
			continue;

		/* Match the PC backend contract: return the full path, not the
		 * bare dirent name. FS_ListFiles2 (map/mod lists), SV_WipeSavegame
		 * and FS_ListMods all slice or reuse the returned path assuming
		 * the directory prefix is present. */
		Com_sprintf(f_findpath, sizeof(f_findpath), "%s/%s",
			f_dirpath, d->d_name);
		return f_findpath;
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
	// No dynamic library support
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

/* SD game layouts, in preference order: consolidated /sd/quake2 first,
 * then legacy /sd root. Returns the basedir string or NULL. */
static const char *
Sys_DCProbeSDBase(void)
{
	DIR *d;

	d = opendir("/sd/quake2/baseq2");
	if (d)
	{
		closedir(d);
		return "/sd/quake2";
	}
	d = opendir("/sd/baseq2");
	if (d)
	{
		closedir(d);
		return "/sd";
	}
	return NULL;
}

#if ENABLE_METRICS
static void
Sys_SDInfo_f(void)
{
	char work[MAX_OSPATH];
	unsigned cluster_kb;
	int old_cache;
	int new_cache;
	unsigned saved_kb;

	FS_DC_GetSDInfo(&cluster_kb, &old_cache, &new_cache);
	saved_kb = (unsigned)((old_cache > new_cache ?
		(old_cache - new_cache) : 0) * cluster_kb);

	Sys_GetWorkDir(work, sizeof(work));
	Com_Printf("SD: workdir=%s gamedir=%s\n", work, FS_Gamedir());
	Com_Printf("SD: cluster=%u KB, FAT cluster cache=%d->%d (saved %u KB)\n",
		cluster_kb, old_cache, new_cache, saved_kb);
}
#endif


void Sys_GetWorkDir(char *buffer, size_t len)
{
	static qboolean detected = false;
	if (!detected) {
		DIR *d = opendir("/pc");
		const char *sd_base = NULL;

		if (d) {
			closedir(d);
			Q_strlcpy(basedir, "/pc", sizeof(basedir));
		} else {
			sd_base = Sys_DCProbeSDBase();
			if (!sd_base && FS_DC_MountSD())
				sd_base = Sys_DCProbeSDBase();
			if (sd_base) {
				Q_strlcpy(basedir, sd_base, sizeof(basedir));
			} else if ((d = opendir("/sd")) != NULL) {
				closedir(d);
				Q_strlcpy(basedir, "/sd", sizeof(basedir));
			} else {
				Q_strlcpy(basedir, "/cd", sizeof(basedir));
			}
			if (strncmp(basedir, "/sd", 3) == 0 &&
			    (basedir[3] == '\0' || basedir[3] == '/'))
			{
				/* Record /sd cache geometry for sdinfo (the loader
				 * left the mount in place; FS_DC_MountSD already probed). */
				FS_DC_ProbeFATCache();
			}
		}
		detected = true;
	}
	Q_strlcpy(buffer, basedir, len);
}

qboolean Sys_SetWorkDir(char *path)
{
	// Not supported
	return false;
}

