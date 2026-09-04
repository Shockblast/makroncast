#include "../../common/header/common.h"
#include "../hal_fs.h"
#include <kos.h>
#include <stdio.h>
#include <stdint.h>

/*
 * IO_FOpen (Dreamcast Native VFS)
 */
FILE *IO_FOpen(const char *path, const char *mode)
{
	char safe_path[1024];
	
	if (!path || !mode)
	{
		return NULL;
	}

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
 * IO_FRead (Dreamcast Native VFS)
 */
size_t IO_FRead(void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	if (!stream || size == 0 || nmemb == 0)
	{
		return 0;
	}

	// Shift back the offset file descriptor
	file_t fd = (file_t)(intptr_t)stream - 1;

	/* The Dreamcast CD-ROM can transiently fail a read while a previous DMA
	 * request is still in progress ("Previous DMA request is in progress.").
	 * Treat those as transient: retry with a short yield before giving up,
	 * so FS_Read doesn't Com_Error(ERR_FATAL) on a CD hiccup. */
	ssize_t bytes_read = -1;
	int attempt;

	for (attempt = 0; attempt < 8; attempt++)
	{
		bytes_read = fs_read(fd, ptr, size * nmemb);
		if (bytes_read >= 0)
		{
			break;
		}
		thd_sleep(16);	/* let the pending CD DMA finish */
	}

	if (bytes_read < 0)
	{
		return 0;
	}

	return (size_t)bytes_read / size;
}

/*
 * IO_FSeek (Dreamcast Native VFS)
 */
int IO_FSeek(FILE *stream, long offset, int whence)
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
 * IO_FTell (Dreamcast Native VFS)
 */
long IO_FTell(FILE *stream)
{
	if (!stream)
	{
		return -1;
	}

	file_t fd = (file_t)(intptr_t)stream - 1;

	return (long)fs_tell(fd);
}

/*
 * IO_FClose (Dreamcast Native VFS)
 */
int IO_FClose(FILE *stream)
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
	return IO_FOpen(file, mode);
}
