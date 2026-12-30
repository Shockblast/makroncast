/*
 * Makroncast - fs_pc.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#include "../../common/header/common.h"
#include "../hal_fs.h"
#include <stdio.h>
#include <sys/stat.h>
#include <errno.h>

/*
 * IO_FOpen (Standard POSIX)
 */
FILE *IO_FOpen(const char *path, const char *mode)
{
	return fopen(path, mode);
}

/*
 * IO_FRead
 */
size_t IO_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	return fread(ptr, size, nmemb, stream);
}

/*
 * IO_FWrite
 */
size_t IO_FWrite(const void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	return fwrite(ptr, size, nmemb, stream);
}

/*
 * IO_FSeek
 */
int IO_FSeek(FILE *stream, long offset, int whence)
{
	return fseek(stream, offset, whence);
}

/*
 * IO_FTell
 */
long IO_FTell(FILE *stream)
{
	return ftell(stream);
}

/*
 * IO_FClose
 */
int IO_FClose(FILE *stream)
{
	return fclose(stream);
}

int IO_FFlush(FILE *stream)
{
	return fflush(stream);
}

/* PC keeps engine-writable files relative to the process cwd, as before. */
void FS_GetWritePath(const char *name, char *buf, size_t bufsize)
{
	Q_strlcpy(buf, name ? name : "", bufsize);
}

/* Engine console log sink (stdio-backed on PC). */
static FILE *fs_log_file;
static char fs_log_primary[MAX_OSPATH];
static char fs_log_fallback[MAX_OSPATH];
static char fs_log_mode[8];

void FS_LogConfig(const char *primary, const char *fallback, const char *mode)
{
	Q_strlcpy(fs_log_primary, primary ? primary : "", sizeof(fs_log_primary));
	Q_strlcpy(fs_log_fallback, fallback ? fallback : "", sizeof(fs_log_fallback));
	Q_strlcpy(fs_log_mode, mode ? mode : "w", sizeof(fs_log_mode));
}

static int FS_LogEnsureOpen(void)
{
	if (fs_log_file)
	{
		return 0;
	}
	if (!fs_log_primary[0] && !fs_log_fallback[0])
	{
		errno = EINVAL;
		return -1;
	}
	fs_log_file = IO_FOpen(fs_log_primary, fs_log_mode);
	if (!fs_log_file && fs_log_fallback[0])
	{
		fs_log_file = IO_FOpen(fs_log_fallback, fs_log_mode);
	}
	return fs_log_file ? 0 : -1;
}

int FS_LogWrite(const char *data, size_t len)
{
	if (!data || len == 0)
	{
		return 0;
	}
	if (FS_LogEnsureOpen() != 0)
	{
		return -1;
	}
	if (IO_FWrite(data, 1, len, fs_log_file) != len)
	{
		return -1;
	}
	return 0;
}

int FS_LogFlush(int do_sync)
{
	(void)do_sync;
	if (!fs_log_file)
	{
		return 0;
	}
	return (IO_FFlush(fs_log_file) == 0) ? 0 : -1;
}

int FS_LogClose(void)
{
	int rv = 0;

	if (fs_log_file)
	{
		errno = 0;
		if (IO_FClose(fs_log_file) != 0)
		{
			rv = -1;
		}
		fs_log_file = NULL;
	}
	return rv;
}

int FS_LogIsOpen(void)
{
	return fs_log_file != NULL;
}
