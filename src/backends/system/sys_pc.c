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

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/select.h> /* for fd_set */
#include <sched.h> /* for sched_yield */
#ifndef FNDELAY
#define FNDELAY O_NDELAY
#endif


#include "../hal_system.h"
#include "../../common/header/common.h"
#include "../../common/header/glob.h"

// Evil hack to determine if stdin is available
qboolean stdin_active = true;

// Terminal supports colors
static qboolean color_active = false;

// Config dir name
char cfgdir[MAX_OSPATH] = CFGDIRNAME;
static qboolean user_cfgdir = false;

// Global frame time
int sys_frame_time;

/* ================================================================ */

void Sys_CpuPause(void) {
#if defined(__i386__) || defined(__x86_64__)
	__asm__ __volatile__("pause" ::: "memory");
#endif
}

/*
 * Sys_ThreadYield (PC cooperative yield, busywait 2)
 *
 * sched_yield(): runs the OS scheduler immediately without adding any
 * sleep quantum, so the frame clock keeps full precision while audio
 * and streaming threads are never starved by the spin.
 */
void Sys_ThreadYield(void) {
	sched_yield();
}


void setCustomCfgDir(const char* dir)
{
	Q_strlcpy(cfgdir, dir, MAX_OSPATH);
	user_cfgdir = true;
}

void OS_Error(const char *string)
{
	/* change stdin to blocking */
	if (fcntl(fileno(stdin), F_SETFL, fcntl(0, F_GETFL, 0) & ~FNDELAY))
	{
		Com_Printf("%s: change stdin to blocking %s\n",
			__func__, strerror(errno));
	}


#ifndef DEDICATED_ONLY
	CL_Shutdown();
#endif
	Qcommon_MarkCrashed();
	Qcommon_Shutdown();

	fprintf(stderr, "Error: %s\n", string);

	exit(1);
}

void OS_Quit(void)
{
#ifndef DEDICATED_ONLY
	CL_Shutdown();
#endif

	Com_LogFlushClose();

	Qcommon_Shutdown();
	if (fcntl(fileno(stdin), F_SETFL, fcntl(0, F_GETFL, 0) & ~FNDELAY))
	{
		Com_Printf("%s: change stdin to blocking %s\n",
			__func__, strerror(errno));
	}

	printf("------------------------------------\n");

	exit(0);
}

void OS_Init(void)
{
	char *envvar;

	envvar = getenv("TERM");
	if (envvar && strstr(envvar, "color"))
	{
		char buf[256];

		color_active = true;

		snprintf(buf, sizeof(buf),
			"\2Terminal supports colors: TERM='%s'\n", envvar);

		OS_ConsoleOutput(buf);
		return;
	}

	envvar = getenv("COLORTERM");
	if (envvar && strlen(envvar))
	{
		char buf[256];
		color_active = true;
		snprintf(buf, sizeof(buf),
			"\2Terminal supports colors: COLORTERM='%s'\n", envvar);
		OS_ConsoleOutput(buf);
	}
}

void OS_DebugPrintf(const char *fmt, va_list argptr) {
	vfprintf(stdout, fmt, argptr);
	fflush(stdout);
}

void OS_Reboot(void) {
	exit(0);
}

const char *Sys_GetBinaryDir(void) {
	static char binary_dir[MAX_OSPATH];
	if (!getcwd(binary_dir, sizeof(binary_dir))) return ".";
	return binary_dir;
}

void Sys_BitwiseOr(int32_t *dest, const int32_t *src, int count) {
	for (int i = 0; i < count; i++) {
		dest[i] |= src[i];
	}
}

/*
** Sys_FloatToString (Standard)
*/
char *Sys_FloatToString(float value, int precision) {
	static char buffers[4][64];
	static int  buf_idx = 0;
	char *buf = buffers[buf_idx];
	buf_idx = (buf_idx + 1) % 4;

	snprintf(buf, sizeof(buffers[0]), "%.*f", precision, value);
	return buf;
}

char *
Sys_ConsoleInput(void)
{
	static char text[256];
	int len;
	fd_set fdset;
	struct timeval timeout;

	if (!dedicated || !dedicated->value)
	{
		return NULL;
	}

	if (!stdin_active)
	{
		return NULL;
	}

	FD_ZERO(&fdset);
	FD_SET(0, &fdset); /* stdin */
	timeout.tv_sec = 0;
	timeout.tv_usec = 0;

	if ((select(1, &fdset, NULL, NULL, &timeout) == -1) || !FD_ISSET(0, &fdset))
	{
		return NULL;
	}

	len = read(0, text, sizeof(text));

	if (len == 0)   /* eof! */
	{
		stdin_active = false;
		return NULL;
	}

	if (len < 1)
	{
		return NULL;
	}

	text[len - 1] = 0; /* rip off the /n and terminate */

	return text;
}

const char *Sys_GetEnv(const char *name)
{
	return name ? getenv(name) : NULL;
}

int Sys_SetEnv(const char *name, const char *value)
{
	if (!name || !value)
	{
		return -1;
	}
	return setenv(name, value, 1);
}

time_t Sys_Time(time_t *t)
{
	return time(t);
}

struct tm *Sys_LocalTime(const time_t *t)
{
	return t ? localtime(t) : NULL;
}

void
OS_ConsoleOutput(const char *string)
{
	if ((string[0] == 0x01) || (string[0] == 0x02))
	{
		if (color_active)
		{
			if (string[0] == 0x01)
			{
				/* red */
				fputs("\033[31;1m", stdout);
			}
			else
			{
				/* green */
				fputs("\033[32;1m", stdout);
			}

			fputs(string + 1, stdout);

			/* reset to default terminal settings */
			fputs("\033[0m", stdout);
			return;
		}
	}

	fputs(string, stdout);
}

/* ================================================================ */

long long
Sys_Microseconds(void)
{
	struct timespec now;
	static struct timespec first;
#ifdef _POSIX_MONOTONIC_CLOCK
	clock_gettime(CLOCK_MONOTONIC, &now);
#else
	clock_gettime(CLOCK_REALTIME, &now);
#endif

	if(first.tv_sec == 0)
	{
		long long nsec = now.tv_nsec;
		long long sec = now.tv_sec;
		// set back first by 1ms so neither this function nor Sys_Milliseconds()
		// (which calls this) will ever return 0
		nsec -= 1000000;
		if(nsec < 0)
		{
			nsec += 1000000000ll; // 1s in ns => definitely positive now
			--sec;
		}

		first.tv_sec = sec;
		first.tv_nsec = nsec;
	}

	long long sec = now.tv_sec - first.tv_sec;
	long long nsec = now.tv_nsec - first.tv_nsec;

	if(nsec < 0)
	{
		nsec += 1000000000ll; // 1s in ns
		--sec;
	}

	return sec*1000000ll + nsec/1000ll;
}

int OS_Milliseconds(void)
{
	return (int)(Sys_Microseconds()/1000ll);
}

void
Sys_Nanosleep(int nanosec)
{
	struct timespec t = {0, nanosec};
	nanosleep(&t, NULL);
}

/* ================================================================ */

/* The musthave and canhave arguments are unused in YQ2. We
   can't remove them since Sys_FindFirst() and Sys_FindNext()
   are defined in shared.h and may be used in custom game DLLs. */

static char findbase[MAX_OSPATH];
static char findpath[MAX_OSPATH];
static char findpattern[MAX_OSPATH];
static DIR *fdir;

char *
Sys_FindFirst(const char *path, unsigned musthave, unsigned canhave)
{
	struct dirent *d;
	char *p;

	if (fdir)
	{
		Sys_Error("Sys_BeginFind without close");
	}

	Q_strlcpy(findbase, path, sizeof(findbase));

	if ((p = strrchr(findbase, '/')) != NULL)
	{
		*p = 0;
		Q_strlcpy(findpattern, p + 1, sizeof(findpattern));
	}
	else
	{
		Q_strlcpy(findpattern, "*", sizeof(findpattern));
	}

	if (strcmp(findpattern, "*.*") == 0)
	{
		Q_strlcpy(findpattern, "*", sizeof(findpattern));
	}

	if ((fdir = opendir(findbase)) == NULL)
	{
		return NULL;
	}

	while ((d = readdir(fdir)) != NULL)
	{
		if (!*findpattern || glob_match(findpattern, d->d_name))
		{
			if ((strcmp(d->d_name, ".") != 0) && (strcmp(d->d_name, "..") != 0))
			{
				Com_sprintf(findpath, sizeof(findpath), "%s/%s", findbase,
					d->d_name);
				return findpath;
			}
		}
	}

	return NULL;
}

char *
Sys_FindNext(unsigned musthave, unsigned canhave)
{
	struct dirent *d;

	if (fdir == NULL)
	{
		return NULL;
	}

	while ((d = readdir(fdir)) != NULL)
	{
		if (!*findpattern || glob_match(findpattern, d->d_name))
		{
			if ((strcmp(d->d_name, ".") != 0) && (strcmp(d->d_name, "..") != 0))
			{
				Com_sprintf(findpath, sizeof(findpath), "%s/%s", findbase, d->d_name);
				return findpath;
			}
		}
	}

	return NULL;
}

void
Sys_FindClose(void)
{
	if (fdir != NULL)
	{
		closedir(fdir);
	}

	fdir = NULL;
}

/* ================================================================ */

void
Sys_Mkdir(const char *path)
{
	if (!Sys_IsDir(path))
	{
		if (mkdir(path, 0755) != 0)
		{
			Com_Error(ERR_FATAL, "Couldn't create dir %s\n", path);
		}
	}
}

qboolean
Sys_IsDir(const char *path)
{
	struct stat sb;

	if (stat(path, &sb) != -1)
	{
		if (S_ISDIR(sb.st_mode))
		{
			return true;
		}
	}

	return false;
}

qboolean
Sys_IsFile(const char *path)
{
	struct stat sb;

	if (stat(path, &sb) != -1)
	{
		if (S_ISREG(sb.st_mode))
		{
			return true;
		}
	}

	return false;
}

char *
Sys_GetHomeDir(void)
{
	static char dir[MAX_OSPATH];

	if (!dir[0])
	{
		const char* home = getenv("HOME");

		if (!home) {
			// uh-oh
			return NULL;
		}

		if (user_cfgdir) {
			// custom cfgdir was set by the user: ~/{cfgdir}
			Com_sprintf(dir, MAX_OSPATH, "%s/%s/", home, cfgdir);
			Sys_Mkdir(dir);
			return dir;
		}

		// hidden dir: ~/.{CFGDIRNAME_SHORT}
		Com_sprintf(dir, MAX_OSPATH, "%s/.%s/", home, CFGDIRNAME_SHORT);

#ifdef USE_XDG
		if (Sys_IsDir(dir)) {
			Com_Printf("%s: Found old home dir, ignoring $XDG_DATA_HOME/%s\n", __func__, cfgdir);
			return dir;
		}

		// XDG dir: XDG_DATA_HOME/{cfgdir}
		const char* datahome = getenv("XDG_DATA_HOME");
		if (datahome) {
			Com_sprintf(dir, MAX_OSPATH, "%s/%s/", datahome, cfgdir);
		} else {
			Com_sprintf(dir, MAX_OSPATH, "%s/.local/share/%s/", home, cfgdir);
		}
#endif

	}

	Sys_Mkdir(dir);
	return dir;
}

void
Sys_Remove(const char *path)
{
	if (remove(path) == -1 && errno != ENOENT)
	{
		Com_Printf("%s: remove %s: %s\n",
			__func__, path, strerror(errno));
	}
}

int
Sys_Rename(const char *from, const char *to)
{
	return rename(from, to);
}

void
Sys_RemoveDir(const char *path)
{
	char filepath[MAX_OSPATH];
	struct dirent *file;
	DIR *directory;

	if (Sys_IsDir(path))
	{
		directory = opendir(path);
		if (directory)
		{
			while ((file = readdir(directory)) != NULL)
			{
				Com_sprintf(filepath, MAX_OSPATH, "%s/%s", path, file->d_name);
				Sys_Remove(filepath);
			}

			closedir(directory);
			Sys_Remove(path);
		}
	}
}

qboolean
Sys_Realpath(const char *in, char *out, size_t size)
{
	char *converted = realpath(in, NULL);

	if (converted == NULL)
	{
		Com_Printf("Couldn't get realpath for %s\n", in);
		return false;
	}

	Q_strlcpy(out, converted, size);
	free(converted);

	return true;
}


/* ================================================================ */

void *
Sys_GetProcAddress(void *handle, const char *sym)
{
	if (handle == NULL)
	{
#ifdef RTLD_DEFAULT
		return dlsym(RTLD_DEFAULT, sym);
#else
		/* POSIX suggests that this is a portable equivalent */
		static void *global_namespace = NULL;

		if (global_namespace == NULL)
			global_namespace = dlopen(NULL, RTLD_GLOBAL|RTLD_LAZY);

		return dlsym(global_namespace, sym);
#endif
	}
	return dlsym(handle, sym);
}

void
Sys_FreeLibrary(void *handle)
{
	if (handle && dlclose(handle))
	{
		Com_Error(ERR_FATAL, "dlclose failed on %p: %s", handle, dlerror());
	}
}

void *
Sys_LoadLibrary(const char *path, const char *sym, void **handle)
{
	void *module, *entry;

	*handle = NULL;

#ifdef USE_SANITIZER
	module = dlopen(path, RTLD_LAZY | RTLD_NODELETE);
#else
	module = dlopen(path, RTLD_LAZY);
#endif

	if (!module)
	{
		Com_Printf("%s failed: %s\n", __func__, dlerror());
		return NULL;
	}

	if (sym)
	{
		entry = dlsym(module, sym);

		if (!entry)
		{
			Com_Printf("%s failed: %s\n", __func__, dlerror());
			dlclose(module);
			return NULL;
		}
	}
	else
	{
		entry = NULL;
	}

	Com_DPrintf("%s succeeded: %s\n", __func__, path);

	*handle = module;

	return entry;
}

/* ================================================================ */

void
Sys_GetWorkDir(char *buffer, size_t len)
{
	if (getcwd(buffer, len) != 0)
	{
		return;
	}

	buffer[0] = '\0';
}

qboolean
Sys_SetWorkDir(char *path)
{
	if (chdir(path) == 0)
	{
		return true;
	}

	return false;
}
