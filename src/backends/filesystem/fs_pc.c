#include "../bridge_fs.h"
#include <stdio.h>

/*
 * Bridge_FS_FOpen (Standard POSIX)
 */
FILE *Bridge_FS_FOpen(const char *path, const char *mode)
{
	return fopen(path, mode);
}

/*
 * Bridge_FS_FRead
 */
size_t Bridge_FS_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	return fread(ptr, size, nmemb, stream);
}

/*
 * Bridge_FS_FSeek
 */
int Bridge_FS_FSeek(FILE *stream, long offset, int whence)
{
	return fseek(stream, offset, whence);
}

/*
 * Bridge_FS_FTell
 */
long Bridge_FS_FTell(FILE *stream)
{
	return ftell(stream);
}

/*
 * Bridge_FS_FClose
 */
int Bridge_FS_FClose(FILE *stream)
{
	return fclose(stream);
}

/*
 * Q_fopen (Standard wrapper needed by engine)
 */
FILE *Q_fopen(const char *file, const char *mode)
{
	return Bridge_FS_FOpen(file, mode);
}
