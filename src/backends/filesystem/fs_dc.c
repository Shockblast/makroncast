#include "../bridge_fs.h"
#include <kos.h>
#include <stdio.h>
#include <stdint.h>

/*
 * Bridge_FS_FOpen (Dreamcast Native VFS)
 */
FILE *Bridge_FS_FOpen(const char *path, const char *mode)
{
	static char safe_path[1024];
	
	if (!path)
	{
		return NULL;
	}

	// Copy the path to a static buffer in low safe RAM (0x8c1xxxxx)
	// to prevent dcload/newlib stack reading exceptions above 16MB.
	snprintf(safe_path, sizeof(safe_path), "%s", path);

	int kos_mode = O_RDONLY;
	int has_plus = (strchr(mode, '+') != NULL);

	if (strchr(mode, 'w'))
	{
		kos_mode = (has_plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
	}
	else if (strchr(mode, 'a'))
	{
		kos_mode = (has_plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
	}
	else if (strchr(mode, 'r'))
	{
		kos_mode = has_plus ? O_RDWR : O_RDONLY;
	}

	file_t fd = fs_open(safe_path, kos_mode);
	if (fd == FILEHND_INVALID)
	{
		return NULL;
	}

	// Shift file descriptor by +1 to prevent fd == 0 (valid descriptor)
	// from being cast and returned as NULL (0), which would indicate failure.
	return (FILE *)(intptr_t)(fd + 1);
}

/*
 * Bridge_FS_FRead (Dreamcast Native VFS)
 */
size_t Bridge_FS_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	if (!stream || size == 0 || nmemb == 0)
	{
		return 0;
	}

	// Shift back the offset file descriptor
	file_t fd = (file_t)(intptr_t)stream - 1;

	ssize_t bytes_read = fs_read(fd, ptr, size * nmemb);
	if (bytes_read < 0)
	{
		return 0;
	}

	return (size_t)bytes_read / size;
}

/*
 * Bridge_FS_FSeek (Dreamcast Native VFS)
 */
int Bridge_FS_FSeek(FILE *stream, long offset, int whence)
{
	if (!stream)
	{
		return -1;
	}

	file_t fd = (file_t)(intptr_t)stream - 1;

	int kos_whence = SEEK_SET;
	if (whence == SEEK_CUR)
	{
		kos_whence = SEEK_CUR;
	}
	else if (whence == SEEK_END)
	{
		kos_whence = SEEK_END;
	}

	off_t res = fs_seek(fd, (off_t)offset, kos_whence);
	return (res >= 0) ? 0 : -1;
}

/*
 * Bridge_FS_FTell (Dreamcast Native VFS)
 */
long Bridge_FS_FTell(FILE *stream)
{
	if (!stream)
	{
		return -1;
	}

	file_t fd = (file_t)(intptr_t)stream - 1;

	return (long)fs_tell(fd);
}

/*
 * Bridge_FS_FClose (Dreamcast Native VFS)
 */
int Bridge_FS_FClose(FILE *stream)
{
	if (!stream)
	{
		return -1;
	}

	file_t fd = (file_t)(intptr_t)stream - 1;

	return fs_close(fd);
}

/*
 * Bridge_Q_fopen (Standard wrapper needed by engine)
 */
FILE *Q_fopen(const char *file, const char *mode)
{
	return Bridge_FS_FOpen(file, mode);
}
