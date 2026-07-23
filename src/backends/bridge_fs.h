#ifndef BRIDGE_FS_H
#define BRIDGE_FS_H

#include <stdio.h>

/*
 * Filesystem Backend Interface (Bridge)
 * Implemented by platform backends (fs_dc.c, fs_pc.c)
 */

FILE*  Bridge_FS_FOpen(const char *path, const char *mode);
size_t Bridge_FS_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream);
int    Bridge_FS_FSeek(FILE *stream, long offset, int whence);
long   Bridge_FS_FTell(FILE *stream);
int    Bridge_FS_FClose(FILE *stream);

#endif /* BRIDGE_FS_H */
