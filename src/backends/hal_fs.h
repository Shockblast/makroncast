/*
 * Makroncast - hal_fs.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

#ifndef BRIDGE_FS_H
#define BRIDGE_FS_H

#include <stdio.h>

/*
 * Filesystem Backend Interface (Bridge)
 * Implemented by platform backends (fs_dc.c, fs_pc.c)
 */

FILE*  IO_FOpen(const char *path, const char *mode);
size_t IO_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream);
size_t IO_FWrite(const void *ptr, size_t size, size_t nmemb, FILE *stream);
int    IO_FSeek(FILE *stream, long offset, int whence);
long   IO_FTell(FILE *stream);
int    IO_FClose(FILE *stream);
int    IO_FFlush(FILE *stream);
/* Resolve an engine-writable file name to the platform's expected path. */
void   FS_GetWritePath(const char *name, char *buf, size_t bufsize);
/* Engine console log sink (qconsole.log), implemented per platform. */
void   FS_LogConfig(const char *primary, const char *fallback, const char *mode);
int    FS_LogWrite(const char *data, size_t len);
int    FS_LogFlush(int do_sync);
int    FS_LogClose(void);
int FS_LogIsOpen(void);
#ifdef PLATFORM_DC
int    IO_FSync(void);
#endif

#endif /* BRIDGE_FS_H */
