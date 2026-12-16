#include "../../common/header/common.h"
#include "../hal_fs.h"
#include <kos.h>
#include <kos/mutex.h>
#include <fat/fs_fat.h>
#include <stdio.h>
#include <stdint.h>

/* libkosfat has fat_mutex, but the SD SPI driver / DreamShell mounts may
 * not be thread-safe. All engine raw I/O goes through IO_*; the music I/O
 * thread and the main thread's lazy loads share this lock so they can
 * never call fs_* concurrently on the same device. Held per call only. */
static mutex_t io_mutex = MUTEX_INITIALIZER;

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
		/* Never pass O_APPEND to the VFS: libkosfat's write-side
		 * mode check (mode & O_MODE_MASK == 0x0f, append bit 0x08
		 * inside the mask) rejects every write on append fds
		 * with EBADF -- writes silently vanish. Emulate append
		 * here instead: O_RDWR|O_CREAT, then seek to end once
		 * the fd is open (COMPLETED below). */
		kos_mode = O_RDWR | O_CREAT;
	}
	else if (strchr(mode, 'r'))
	{
		kos_mode = has_plus ? O_RDWR : O_RDONLY;
	}

	file_t fd;
	/* Append emulation (see 'a' branch above): start at EOF. */
	mutex_lock(&io_mutex);
	fd = fs_open(safe_path, kos_mode);
	if (fd == FILEHND_INVALID)
	{
		mutex_unlock(&io_mutex);
		return NULL;
	}
	if (strchr(mode, 'a'))
		fs_seek(fd, 0, SEEK_END);
	mutex_unlock(&io_mutex);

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
		mutex_lock(&io_mutex);
		bytes_read = fs_read(fd, ptr, size * nmemb);
		mutex_unlock(&io_mutex);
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
 * IO_FWrite (Dreamcast Native VFS)
 */
size_t IO_FWrite(const void *ptr, size_t size, size_t nmemb, FILE *stream)
{
	ssize_t bytes_written;

	if (!stream || !ptr || size == 0 || nmemb == 0)
	{
		return 0;
	}

	/* The stream is a shifted file descriptor, not a stdio FILE. */
	file_t fd = (file_t)(intptr_t)stream - 1;

	mutex_lock(&io_mutex);
	bytes_written = fs_write(fd, ptr, size * nmemb);
	mutex_unlock(&io_mutex);
	if (bytes_written < 0)
	{
		return 0;
	}

	return (size_t)bytes_written / size;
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

	off_t res;

	mutex_lock(&io_mutex);
	res = fs_seek(fd, (off_t)offset, kos_whence);
	mutex_unlock(&io_mutex);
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
	long pos;

	mutex_lock(&io_mutex);
	pos = (long)fs_tell(fd);
	mutex_unlock(&io_mutex);
	return pos;
}

/*
 * IO_FClose (Dreamcast Native VFS)
 */
int IO_FClose(FILE *stream)
{
	int rv;

	if (!stream)
	{
		return -1;
	}

	file_t fd = (file_t)(intptr_t)stream - 1;

	mutex_lock(&io_mutex);
	rv = fs_close(fd);
	mutex_unlock(&io_mutex);
	return rv;
}

/*
 * IO_FSync (Dreamcast SD flush)
 * Durability barrier for qconsole.log: fs_fat_sync flushes libkosfat's
 * dirty clusters/directory entries so logs survive a reset or crash.
 * Takes io_mutex so it cannot race the music I/O thread's fs_* calls.
 */
int IO_FSync(void)
{
	int rv;

	mutex_lock(&io_mutex);
	rv = fs_fat_sync("/sd");
	mutex_unlock(&io_mutex);
	return rv;
}
