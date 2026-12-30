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

/*
 * Q_fopen (Standard wrapper needed by engine)
 */
FILE *Q_fopen(const char *file, const char *mode)
{
	return IO_FOpen(file, mode);
}
