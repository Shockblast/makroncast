/*
 * Makroncast - fs_sd.c
 *
 * SD storage for diagnostics. On DC, SD initialization lives here
 * (SCI/SCIF probe, mount/adoption, FAT cache trim) plus report writing
 * to /sd/quake2/<name>NN.txt. On PC it is a stub that returns
 * "unavailable" so diagnostic TUs still compile.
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
#include <kos.h>
#include <kos/nmmgr.h>
#include <dc/sd.h>
#include <dc/sci.h>
#include <dc/wdt.h>
#include <fat/fs_fat.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stddef.h>

static void
FS_SDWdtTimeout(void *user_data)
{
	*(volatile int *)user_data = 1;
}

/* SH4 watchdog-timer emulator detection (Falco Girgis / KOS pattern):
 * no current emulator models the WDT interval timer, while real hardware
 * fires its IRQ within microseconds. Always disable the WDT afterwards so
 * it does not keep interrupting the game. Cached. */
static qboolean
FS_SDIsEmulator(void)
{
	static int cached = -1;
	volatile int fired;
	qboolean emu;

	if (cached >= 0)
	{
		return cached ? true : false;
	}

	fired = 0;
	wdt_enable_timer(0, 1000, 15, FS_SDWdtTimeout, (void *)&fired);
	thd_sleep(2);
	wdt_disable();
	emu = (fired == 0);
	cached = emu ? 1 : 0;
	Sys_DebugPrintf("SD: WDT emulator detection: %s\n",
		emu ? "emulator" : "real hardware");
	return emu;
}

/* KOS's SCI SPI driver (sci_spi_rw_byte) waits for RDRF with no timeout;
 * on emulators (Flycast) that model the SCI registers as plain storage the
 * bit never rises and boot hangs forever inside sd_init_ex(SD_IF_SCI).
 * Keep a bounded probe as a fallback for any emulator that does implement
 * the WDT but not SCI, and to fail safe on real hardware without a card. */
static qboolean
FS_SDSCIProbe(void)
{
	volatile uint8_t *scscr1 = (volatile uint8_t *)0xFFE00008;
	volatile uint8_t *sctdr1 = (volatile uint8_t *)0xFFE0000C;
	volatile uint8_t *scssr1 = (volatile uint8_t *)0xFFE00010;
	volatile uint8_t *scrdr1 = (volatile uint8_t *)0xFFE00014;
	uint32_t timeout;
	uint8_t status;

	if (sci_init(SCI_SPI_BAUD_INIT, SCI_MODE_SPI, SCI_CLK_INT, 0) != SCI_OK)
	{
		return false;
	}

	*scscr1 = (uint8_t)(*scscr1 | 0x30); /* TE | RE */

	timeout = 0;
	while (!(*scssr1 & 0x80)) /* TDRE */
	{
		if (++timeout > 100000)
		{
			sci_shutdown();
			return false;
		}
	}

	*sctdr1 = 0xFF;
	*scssr1 &= (uint8_t)~0x80; /* clear TDRE */

	timeout = 0;
	for (;;)
	{
		status = *scssr1;
		if (status & 0x20) /* ORER */
		{
			*scssr1 &= (uint8_t)~0x20;
			sci_shutdown();
			return false;
		}
		if (status & 0x40) /* RDRF: transfer completed */
		{
			(void)*scrdr1;
			*scssr1 &= (uint8_t)~0x40;
			break;
		}
		if (++timeout > 100000)
		{
			sci_shutdown();
			return false;
		}
	}

	sci_shutdown();
	return true;
}

/*
 * libkosfat mounts with an 8-cluster write-back cache (FAT_CACHE_BLOCKS),
 * allocated through memalign(32, cluster_size). On DC those allocations are
 * wrapped into ramcast's ManagedHeap. A previous trim kept only 4 entries
 * to save 4 * cluster_size (64-256 KiB), but any path with 5+ directory
 * components (e.g. /quake2/baseq2/textures/e1u1/file has five directory
 * clusters plus the file's data cluster) no longer fits: every open then
 * re-reads directory clusters from SD over the slow SCIF SPI link. Hardware
 * loadreport showed every TEX/SND load at a fixed ~244 ms regardless of
 * file size and base1 at 133 s. Keep the stock 8-entry cache; the cache is
 * only inspected here to report its geometry through sdinfo.
 * Layout offsets: fat_fs_t.bcache=0x3c cache_size=0x40 fcache=0x44 size=0x54,
 * fs_fat_fs_t.fs=0xc size=0x14 (verified against the KOS source snapshot).
 */
typedef struct
{
	uint32_t flags;
	uint32_t block;
	uint8_t *data;
} mk_fat_cache_t;

typedef struct
{
	uint32_t num_sectors;
	uint32_t fat_size;
	uint32_t root_dir;
	uint32_t num_clusters;
	uint32_t first_data_block;
	uint32_t free_clusters;
	uint32_t last_alloc_cluster;
	uint16_t fsinfo_sector;
	uint16_t backup_bpb;
	uint8_t volume_id[4];
	uint8_t volume_label[11];
	uint8_t fs_type;
	uint16_t bytes_per_sector;
	uint16_t reserved_sectors;
	uint8_t sectors_per_cluster;
	uint8_t num_fats;
} mk_fat_superblock_t;

typedef struct mk_fat_fs
{
	kos_blockdev_t *dev;
	mk_fat_superblock_t sb;
	mk_fat_cache_t **bcache;
	int cache_size;
	mk_fat_cache_t **fcache;
	int fcache_size;
	uint32_t flags;
	uint32_t mnt_flags;
} mk_fat_fs_t;

typedef struct mk_fs_fat_fs
{
	struct mk_fs_fat_fs *le_next;
	struct mk_fs_fat_fs **le_prev;
	vfs_handler_t *vfsh;
	mk_fat_fs_t *fs;
	uint32_t mount_flags;
} mk_fs_fat_fs_t;

typedef char mk_check_fat_fs_layout[
	(offsetof(mk_fat_fs_t, cache_size) == 0x40 &&
	 offsetof(mk_fat_fs_t, fcache) == 0x44 &&
	 sizeof(mk_fat_fs_t) == 0x54) ? 1 : -1];
typedef char mk_check_fs_fat_layout[
	(offsetof(mk_fs_fat_fs_t, fs) == 0xc &&
	 sizeof(mk_fs_fat_fs_t) == 0x14) ? 1 : -1];

static uint32_t fs_sd_cluster_bytes;
static int fs_sd_cache_old;
static int fs_sd_cache_new;

/* Kept as a mount-time inspection hook (same call sites as before):
 * record the card's cluster/cache geometry for sdinfo without trimming. */
void
FS_SD_TrimFATCache(void)
{
	static qboolean done;
	nmmgr_handler_t *h;
	vfs_handler_t *v;
	mk_fs_fat_fs_t *mnt;
	mk_fat_fs_t *fs;
	uint8_t spc;
	int old_size;

	if (done)
	{
		return;
	}

	h = nmmgr_lookup("/sd");
	if (!h || h->type != NMMGR_TYPE_VFS)
	{
		return;
	}
	v = (vfs_handler_t *)h;
	if (strcmp(v->nmmgr.pathname, "/sd") != 0 || !v->privdata)
	{
		return;
	}
	mnt = (mk_fs_fat_fs_t *)v->privdata;
	if (mnt->vfsh != v || !mnt->fs)
	{
		return;
	}
	fs = mnt->fs;

	spc = fs->sb.sectors_per_cluster;
	if (fs->sb.bytes_per_sector != 512 || spc == 0 ||
	    (spc & (spc - 1)) != 0)
	{
		return;
	}
	old_size = fs->cache_size;
	fs_sd_cluster_bytes = 512u * (uint32_t)spc;
	fs_sd_cache_old = old_size;
	fs_sd_cache_new = old_size;
	done = true;
}

void
FS_SD_GetInfo(unsigned *cluster_kb, int *old_entries, int *new_entries)
{
	if (cluster_kb)
		*cluster_kb = fs_sd_cluster_bytes / 1024u;
	if (old_entries)
		*old_entries = fs_sd_cache_old;
	if (new_entries)
		*new_entries = fs_sd_cache_new;
}

int
FS_SD_Init(void)
{
	/* Static on purpose: libkosfat stores the blockdev pointer in
	 * the mounted fs (fat_fs_init_ex: rv->dev = bd, no copy), so a
	 * stack bd would leave the live mount pointing at this dead
	 * frame -- the next calls at this stack depth overwrite it and
	 * every later SD read dereferences garbage (boot hang). The
	 * bd must outlive the mount; dev_data is freed by the fat
	 * shutdown paths on failed attempts and recreated next loop. */
	static kos_blockdev_t bd;
	static const sd_init_params_t sd_params[2] = {
		{ SD_IF_SCI, true },
		{ SD_IF_SCIF, true },
	};
	int attempt;
	uint8_t ptype;

	/* Emulators have no SD adapter attached; skip the whole SD init so
	 * no emulated peripheral can stall the boot (Flycast's SCI hangs in
	 * KOS's unbounded RDRF wait; SCIF would also reconfigure the serial
	 * console). */
	if (FS_SDIsEmulator())
	{
		return 0;
	}

	for (attempt = 0; attempt < 2; attempt++)
	{
		if (sd_params[attempt].interface == SD_IF_SCI &&
		    !FS_SDSCIProbe())
		{
			Sys_DebugPrintf("SD: SCI probe failed, skipping SCI\n");
			continue;
		}
		/* Partition-0 blockdev (start_block = partition LBA): the
		 * whole-device variant reads the MBR as the FAT boot
		 * sector on partitioned cards, so libkosfat rejects it
		 * (bps=0) and every mount fails. Fall back to the raw
		 * device only for unpartitioned ("superfloppy") cards. */
		if (sd_init_ex(&sd_params[attempt]) != 0)
		{
			Sys_DebugPrintf("SD: sd_init_ex(%s) failed\n",
				attempt ? "SCIF" : "SCI");
			continue;
		}
		if (sd_blockdev_for_partition(0, &bd, &ptype) != 0 &&
		    sd_blockdev_for_device(&bd) != 0)
		{
			Sys_DebugPrintf("SD: blockdev(%s) failed\n",
				attempt ? "SCIF" : "SCI");
			continue;
		}
		if (fs_fat_init() == 0 &&
		    fs_fat_mount("/sd", &bd, FS_FAT_MOUNT_READWRITE) == 0)
		{
			Sys_DebugPrintf("SD: mounted via %s\n",
				attempt ? "SCIF" : "SCI");
			FS_SD_TrimFATCache();
			return 1;
		}
		Sys_DebugPrintf("SD: fat mount(%s) failed\n",
			attempt ? "SCIF" : "SCI");
	}
	return 0;
}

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
	 * directory in the field). FS_SD_Init already mounted /sd at
	 * boot for loose-SD play, so adopt that mount: stat() does not
	 * allocate (fs_open consumes the managed heap and can fail when
	 * ZONE is near-full, exactly when reports are needed). */
	if (stat("/sd", &sd_stat) == 0 && S_ISDIR(sd_stat.st_mode))
	{
		sd_ok = true;
		FS_SD_TrimFATCache();
		return 1;
	}

	if (live_sd)
	{
		/* The game runs from a workdir under /sd, so FS_SD_Init
		 * mounted it at boot. If stat() failed for any reason, do
		 * NOT remount the live card: let the actual open decide (a
		 * failure there is reported by the caller). */
		sd_ok = true;
		return 1;
	}

	/* Non-live card (CDI/dcload): mount lazily. Not latched on failure
	 * so a later report can succeed after the card/driver settles.
	 * Reuse FS_SD_Init so the SCI probe guards emulator boots too. */
	if (FS_SD_Init())
	{
		sd_ok = true;
		return 1;
	}
	return 0;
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
	for (slot = 0; slot <= 99; slot++)
	{
		snprintf(f->path, sizeof(f->path),
			FS_SD_DIAG_DIR "/%s%02d.txt", name, slot);
		if (stat(f->path, &st) != 0)
			break;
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
FS_SD_Init(void)
{
	return 0;
}

int
FS_SD_Ensure(void)
{
	return 0;
}

void
FS_SD_TrimFATCache(void)
{
}

void
FS_SD_GetInfo(unsigned *cluster_kb, int *old_entries, int *new_entries)
{
	if (cluster_kb)
		*cluster_kb = 0;
	if (old_entries)
		*old_entries = 0;
	if (new_entries)
		*new_entries = 0;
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
