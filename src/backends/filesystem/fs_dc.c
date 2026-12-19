#include "../../common/header/common.h"
#include "../hal_fs.h"
#include <kos.h>
#include <kos/mutex.h>
#include <kos/nmmgr.h>
#include <dc/sd.h>
#include <dc/sci.h>
#include <dc/wdt.h>
#include <fat/fs_fat.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stddef.h>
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

/*
 * SD mount/adoption support for the Dreamcast filesystem. This is not
 * diagnostic-specific: Sys_GetWorkDir uses it to discover /sd game layouts
 * in both debug and release. Diagnostic report writes (fs_sd.c) are
 * debug-only and call into these helpers.
 */
static void
FS_DCWdtTimeout(void *user_data)
{
	*(volatile int *)user_data = 1;
}

/* SH4 watchdog-timer emulator detection (Falco Girgis / KOS pattern):
 * no current emulator models the WDT interval timer, while real hardware
 * fires its IRQ within microseconds. Always disable the WDT afterwards so
 * it does not keep interrupting the game. Cached. */
qboolean
FS_DC_IsEmulator(void)
{
	static int cached = -1;
	volatile int fired;
	qboolean emu;

	if (cached >= 0)
	{
		return cached ? true : false;
	}

	fired = 0;
	wdt_enable_timer(0, 1000, 15, FS_DCWdtTimeout, (void *)&fired);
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
FS_DCSCIProbe(void)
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

static uint32_t fs_dc_cluster_bytes;
static int fs_dc_cache_old;
static int fs_dc_cache_new;

/* Mount-time inspection hook: record the card's cluster/cache geometry
 * for sdinfo without modifying the stock libkosfat cache. */
void
FS_DC_ProbeFATCache(void)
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
	fs_dc_cluster_bytes = 512u * (uint32_t)spc;
	fs_dc_cache_old = old_size;
	fs_dc_cache_new = old_size;
	done = true;
}

void
FS_DC_GetSDInfo(unsigned *cluster_kb, int *old_entries, int *new_entries)
{
	if (cluster_kb)
		*cluster_kb = fs_dc_cluster_bytes / 1024u;
	if (old_entries)
		*old_entries = fs_dc_cache_old;
	if (new_entries)
		*new_entries = fs_dc_cache_new;
}

/* Active SD transport, remembered for the lazy network init: probing a
 * W5500 on SCIF while the SD card is mounted on SCIF can clobber the card
 * pins (both share the SCIF port). 0 = none/unknown, 1 = SCI, 2 = SCIF. */
static int fs_dc_sd_interface;

int
FS_DC_GetSDMountInterface(void)
{
	return fs_dc_sd_interface;
}

qboolean
FS_DC_IsSDOnSCIF(void)
{
	return fs_dc_sd_interface == 2;
}

int
FS_DC_MountSD(void)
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
	if (FS_DC_IsEmulator())
	{
		return 0;
	}

	for (attempt = 0; attempt < 2; attempt++)
	{
		if (sd_params[attempt].interface == SD_IF_SCI &&
		    !FS_DCSCIProbe())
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
			fs_dc_sd_interface = attempt ? 2 : 1;
			Sys_DebugPrintf("SD: mounted via %s\n",
				attempt ? "SCIF" : "SCI");
			FS_DC_ProbeFATCache();
			return 1;
		}
		Sys_DebugPrintf("SD: fat mount(%s) failed\n",
			attempt ? "SCIF" : "SCI");
	}
	return 0;
}
