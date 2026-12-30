/*
 * Makroncast - fs_sd.c
 *
 * SD storage for diagnostics. On DC, SD initialization lives here
 * (SCI/SCIF probe, mount/adoption, FAT cache geometry probe) plus report
 * writing to /sd/quake2/<name>NN.txt. On PC it is a stub that returns
 * "unavailable" so diagnostic TUs still compile.
 *
 * The FAT cache is deliberately left at libkosfat's stock 8-entry size:
 * trimming it to 4 entries forced directory re-reads on 5+ component
 * paths and cost ~244 ms per texture load. FS_DC_ProbeFATCache only
 * records its geometry for sdinfo.
 *
 * No Com_Printf inside this module: errors are returned through
 * fs_sd_file_t/fs_sd_result_t (status + errno) and each caller decides
 * how to report them.
 */

#include "../../common/header/common.h"
#include "../hal_fs.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

const char *
FS_SD_StatusName(int status)
{
	switch (status)
	{
		case FS_SD_OK:
			return "OK";
		case FS_SD_ERR_UNAVAILABLE:
			return "unavailable";
		case FS_SD_ERR_NO_SLOT:
			return "no free slot";
		case FS_SD_ERR_OPEN:
			return "open failed";
		case FS_SD_ERR_WRITE:
			return "write failed";
		case FS_SD_ERR_CLOSE:
			return "close failed";
		case FS_SD_ERR_SYNC:
			return "sync failed";
		case FS_SD_ERR_INVALID:
			return "invalid argument";
		default:
			return "unknown error";
	}
}

const char *
FS_SD_ErrName(int err)
{
	switch (err)
	{
		case 0: return "OK";
		case ENOENT: return "ENOENT";
		case EROFS: return "EROFS";
		case EACCES: return "EACCES";
		case ENOSPC: return "ENOSPC";
		case EIO: return "EIO";
		case ENOMEM: return "ENOMEM";
		case ENFILE: return "ENFILE";
		case EBADF: return "EBADF";
		case EISDIR: return "EISDIR";
		case ENOTDIR: return "ENOTDIR";
		case EINVAL: return "EINVAL";
		default: return "errno";
	}
}

#ifdef PLATFORM_DC
#include <sys/stat.h>
#include <unistd.h>

int
FS_SD_Ensure(void)
{
	static qboolean sd_ok;
	struct stat sd_stat;
	char work[MAX_OSPATH];
	qboolean live_sd;

	if (sd_ok)
		return 1;

	Sys_GetWorkDir(work, sizeof(work));
	live_sd = (strncmp(work, "/sd", 3) == 0 &&
		(work[3] == '\0' || work[3] == '/'));

	/* Never bring up a second FAT driver over the card the game
	 * itself is running from (two libkosfat mounts corrupted the
	 * directory in the field). FS_DC_MountSD already mounted /sd at
	 * boot for loose-SD play, so adopt that mount: stat() does not
	 * allocate (fs_open consumes the managed heap and can fail when
	 * ZONE is near-full, exactly when reports are needed). */
	if (stat("/sd", &sd_stat) == 0 && S_ISDIR(sd_stat.st_mode))
	{
		sd_ok = true;
		FS_DC_ProbeFATCache();
		return 1;
	}

	if (live_sd)
	{
		/* The game runs from a workdir under /sd, so FS_DC_MountSD
		 * mounted it at boot. If stat() failed for any reason, do
		 * NOT remount the live card: let the actual open decide (a
		 * failure there is reported by the caller). */
		sd_ok = true;
		return 1;
	}

	/* Non-live card (CDI/dcload): mount lazily. Not latched on failure
	 * so a later report can succeed after the card/driver settles.
	 * Reuse FS_DC_MountSD so the SCI probe guards emulator boots too. */
	if (FS_DC_MountSD())
	{
		sd_ok = true;
		return 1;
	}
	return 0;
}

int
FS_SD_ProbePath(const char *path, int *err)
{
	struct stat st;
	int rc;

	errno = 0;
	rc = path ? stat(path, &st) : -1;
	if (rc != 0 && !errno)
		errno = EINVAL;
	if (err)
		*err = (rc == 0) ? 0 : errno;
	return rc;
}

static int
FS_SD_EnsureDir(void)
{
	static qboolean dir_ready;
	char work[MAX_OSPATH];

	if (dir_ready)
		return 1;

	Sys_GetWorkDir(work, sizeof(work));
	if (!(strncmp(work, "/sd/quake2", 10) == 0 &&
	      (work[10] == '\0' || work[10] == '/')))
	{
		if (mkdir(FS_SD_DIAG_DIR, 0777) != 0 && errno != EEXIST)
		{
			dir_ready = false;
			return 0;
		}
	}
	dir_ready = true;
	return 1;
}

int
FS_SD_OpenSlot(const char *name, fs_sd_file_t *f)
{
	struct stat st;
	int slot;

	if (!f)
		return 0;
	memset(f, 0, sizeof(*f));
	f->status = FS_SD_ERR_UNAVAILABLE;
	if (!name || !name[0])
	{
		f->status = FS_SD_ERR_INVALID;
		return 0;
	}
	if (!FS_SD_Ensure())
		return 0;
	if (!FS_SD_EnsureDir())
	{
		f->status = FS_SD_ERR_OPEN;
		f->err = errno;
		return 0;
	}

	/* Slot probe via stat(): no fs_open per candidate, and an open
	   failure under memory pressure can never be mistaken for a free
	   slot (which would truncate an existing report). */
	if (strlen(name) + sizeof(FS_SD_DIAG_DIR "/%02d.txt") >
		sizeof(f->path))
	{
		f->status = FS_SD_ERR_INVALID;
		return 0;
	}
	for (slot = 0; slot <= 99; slot++)
	{
		snprintf(f->path, sizeof(f->path),
			FS_SD_DIAG_DIR "/%s%02d.txt", name, slot);
		if (stat(f->path, &st) != 0)
		{
			if (errno != ENOENT)
			{
				f->status = FS_SD_ERR_OPEN;
				f->err = errno;
				return 0;
			}
			break;
		}
	}
	if (slot > 99)
	{
		f->status = FS_SD_ERR_NO_SLOT;
		return 0;
	}

	errno = 0;
	f->fp = IO_FOpen(f->path, "wb");
	if (!f->fp)
	{
		f->status = FS_SD_ERR_OPEN;
		f->err = errno;
		return 0;
	}
	f->status = FS_SD_OK;
	return 1;
}

int
FS_SD_OpenFixed(const char *path, fs_sd_file_t *f)
{
	if (!f)
		return 0;
	memset(f, 0, sizeof(*f));
	f->status = FS_SD_ERR_UNAVAILABLE;
	if (!path || !path[0])
	{
		f->status = FS_SD_ERR_INVALID;
		return 0;
	}
	snprintf(f->path, sizeof(f->path), "%s", path);
	if (!FS_SD_Ensure())
		return 0;
	if (strncmp(path, FS_SD_DIAG_DIR "/", sizeof(FS_SD_DIAG_DIR)) == 0 &&
	    !FS_SD_EnsureDir())
	{
		f->status = FS_SD_ERR_OPEN;
		f->err = errno;
		return 0;
	}

	errno = 0;
	f->fp = IO_FOpen(f->path, "wb");
	if (!f->fp)
	{
		f->status = FS_SD_ERR_OPEN;
		f->err = errno;
		return 0;
	}
	f->status = FS_SD_OK;
	return 1;
}

int
FS_SD_Write(fs_sd_file_t *f, const char *data, size_t len)
{
	size_t wrote;

	if (!f || !f->fp)
	{
		if (f)
			f->status = FS_SD_ERR_INVALID;
		return 0;
	}
	if (f->status != FS_SD_OK)
		return 0;
	if (len == 0)
		return 1;
	errno = 0;
	wrote = IO_FWrite(data, 1, len, f->fp);
	if (wrote != len)
	{
		f->status = FS_SD_ERR_WRITE;
		f->err = errno;
		return 0;
	}
	f->written += len;
	return 1;
}

int
FS_SD_Close(fs_sd_file_t *f)
{
	int close_rc;

	if (!f)
		return FS_SD_ERR_INVALID;
	if (f->fp)
	{
		errno = 0;
		close_rc = IO_FClose(f->fp);
		f->fp = NULL;
		if (close_rc != 0 && f->status == FS_SD_OK)
		{
			f->status = FS_SD_ERR_CLOSE;
			f->err = errno;
		}
	}
	if (f->status == FS_SD_OK)
	{
		errno = 0;
		if (IO_FSync() != 0)
		{
			f->status = FS_SD_ERR_SYNC;
			f->err = errno;
		}
	}
	return f->status;
}

#else /* !PLATFORM_DC */

int
FS_SD_Ensure(void)
{
	return 0;
}

int
FS_SD_ProbePath(const char *path, int *err)
{
	(void)path;
	if (err)
		*err = ENOSYS;
	return -1;
}

int
FS_SD_OpenSlot(const char *name, fs_sd_file_t *f)
{
	(void)name;
	if (f)
	{
		memset(f, 0, sizeof(*f));
		f->status = FS_SD_ERR_UNAVAILABLE;
	}
	return 0;
}

int
FS_SD_OpenFixed(const char *path, fs_sd_file_t *f)
{
	(void)path;
	if (f)
	{
		memset(f, 0, sizeof(*f));
		f->status = FS_SD_ERR_UNAVAILABLE;
	}
	return 0;
}

int
FS_SD_Write(fs_sd_file_t *f, const char *data, size_t len)
{
	(void)data;
	(void)len;
	if (f)
		f->status = FS_SD_ERR_UNAVAILABLE;
	return 0;
}

int
FS_SD_Close(fs_sd_file_t *f)
{
	if (f)
		f->status = FS_SD_ERR_UNAVAILABLE;
	return FS_SD_ERR_UNAVAILABLE;
}

#endif /* PLATFORM_DC */

static void
FS_SD_FillResult(const fs_sd_file_t *f, fs_sd_result_t *res)
{
	if (!res)
		return;
	memset(res, 0, sizeof(*res));
	res->ok = (f->status == FS_SD_OK);
	res->status = f->status;
	res->err = f->err;
	res->written = f->written;
	Q_strlcpy(res->path, f->path, sizeof(res->path));
}

int
FS_SD_SaveSlotText(const char *name, const char *text, size_t len,
		fs_sd_result_t *res)
{
	fs_sd_file_t f;
	int status;

	if (res)
		memset(res, 0, sizeof(*res));
	memset(&f, 0, sizeof(f));
	f.status = FS_SD_ERR_INVALID;
	if (!text && len > 0)
	{
		f.status = FS_SD_ERR_INVALID;
		FS_SD_FillResult(&f, res);
		return 0;
	}
	if (!FS_SD_OpenSlot(name, &f))
	{
		FS_SD_FillResult(&f, res);
		return 0;
	}
	if (len > 0 && !FS_SD_Write(&f, text, len))
	{
		FS_SD_Close(&f);
		FS_SD_FillResult(&f, res);
		return 0;
	}
	status = FS_SD_Close(&f);
	FS_SD_FillResult(&f, res);
	return status == FS_SD_OK ? 1 : 0;
}

int
FS_SD_SaveFixedText(const char *path, const char *text, size_t len,
		fs_sd_result_t *res)
{
	fs_sd_file_t f;
	int status;

	if (res)
		memset(res, 0, sizeof(*res));
	memset(&f, 0, sizeof(f));
	f.status = FS_SD_ERR_INVALID;
	if (!text && len > 0)
	{
		f.status = FS_SD_ERR_INVALID;
		FS_SD_FillResult(&f, res);
		return 0;
	}
	if (!FS_SD_OpenFixed(path, &f))
	{
		FS_SD_FillResult(&f, res);
		return 0;
	}
	if (len > 0 && !FS_SD_Write(&f, text, len))
	{
		FS_SD_Close(&f);
		FS_SD_FillResult(&f, res);
		return 0;
	}
	status = FS_SD_Close(&f);
	FS_SD_FillResult(&f, res);
	return status == FS_SD_OK ? 1 : 0;
}
