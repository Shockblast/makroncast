/*
 * Makroncast - fs_dc.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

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
#include <errno.h>
#include <stdint.h>

/* libkosfat has fat_mutex, but the SD SPI driver / DreamShell mounts may
 * not be thread-safe. All engine raw I/O goes through IO_*; the music I/O
 * thread and the main thread's lazy loads share this lock so they can
 * never call fs_* concurrently on the same device. Held per call only. */
static mutex_t io_mutex = MUTEX_INITIALIZER;

/* Loose-SD directory index (defined below; wraps libkosfat's path lookup). */
static int fsdc_bypass;
static void fsdc_invalidate_all(void);

/*
 * IO_FOpen (Dreamcast Native VFS)
 */
FILE *IO_FOpen(const char *path, const char *mode)
{
	if (!path || !mode || strlen(path) >= 1024)
	{
		return NULL;
	}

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
	int write_mode = (strchr(mode, 'w') != NULL || strchr(mode, 'a') != NULL ||
		strchr(mode, '+') != NULL);

	/* Append emulation (see 'a' branch above): start at EOF. */
	mutex_lock(&io_mutex);
	if (write_mode)
	{
		/* Cached dirs are read-only asset trees, but stay safe: drop
		 * the index and bypass it for the mutating open, which needs
		 * real dentry locations in fs_fat_open(). */
		fsdc_invalidate_all();
		fsdc_bypass++;
	}
	fd = fs_open(path, kos_mode);
	if (write_mode)
	{
		fsdc_bypass--;
	}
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

/* DC IO_FWrite goes straight to fs_write(); there is no stdio buffer. */
int IO_FFlush(FILE *stream)
{
	(void)stream;
	return 0;
}

/* DC writable engine files live in the active gamedir. */
void FS_GetWritePath(const char *name, char *buf, size_t bufsize)
{
	Com_sprintf(buf, bufsize, "%s/%s", FS_Gamedir(), name ? name : "");
}

/* Engine console log sink (buffered 4 KiB, no background thread).
 *
 * DC: buffered in RAM and written from the game thread only. No periodic
 * FAT sync: the SCIF SPI SD driver bit-bangs block transfers without
 * preemption protection, so another SD thread can wedge the card; syncs
 * also hold io_mutex ~1.5 s and stall music and lazy loads. The buffer is
 * flushed to disk on fill, explicit commands, fatal errors and exit;
 * IO_FSync is only used on explicit/fatal/exit paths. */
#define FS_LOG_PENDING_SIZE (4 * 1024)
static FILE *fs_log_file;
static char fs_log_primary[MAX_OSPATH];
static char fs_log_fallback[MAX_OSPATH];
static char fs_log_mode[8];
static char fs_log_pending[FS_LOG_PENDING_SIZE];
static int fs_log_pending_len;

void FS_LogConfig(const char *primary, const char *fallback, const char *mode)
{
	Q_strlcpy(fs_log_primary, primary ? primary : "", sizeof(fs_log_primary));
	Q_strlcpy(fs_log_fallback, fallback ? fallback : "", sizeof(fs_log_fallback));
	Q_strlcpy(fs_log_mode, mode ? mode : "w", sizeof(fs_log_mode));
}

static int FS_LogEnsureOpen(void)
{
	if (fs_log_file)
	{
		return 0;
	}
	if (!fs_log_primary[0] && !fs_log_fallback[0])
	{
		errno = EINVAL;
		return -1;
	}
	fs_log_file = IO_FOpen(fs_log_primary, fs_log_mode);
	if (!fs_log_file && fs_log_fallback[0])
	{
		fs_log_file = IO_FOpen(fs_log_fallback, fs_log_mode);
	}
	return fs_log_file ? 0 : -1;
}

static int FS_LogWritePending(void)
{
	int off = 0;

	if (fs_log_pending_len <= 0)
	{
		return 0;
	}
	if (FS_LogEnsureOpen() != 0)
	{
		return -1;
	}
	while (off < fs_log_pending_len)
	{
		size_t wrote;

		errno = 0;
		wrote = IO_FWrite(fs_log_pending + off, 1,
			(size_t)(fs_log_pending_len - off), fs_log_file);
		if (wrote == 0)
		{
			if (errno == 0)
			{
				errno = EIO;
			}
			if (off > 0)
			{
				memmove(fs_log_pending, fs_log_pending + off,
					(size_t)(fs_log_pending_len - off));
				fs_log_pending_len -= off;
			}
			return -1;
		}
		off += (int)wrote;
	}
	fs_log_pending_len = 0;
	return 0;
}

int FS_LogWrite(const char *data, size_t len)
{
	int drop;

	if (!data || len == 0)
	{
		return 0;
	}
	if (len > FS_LOG_PENDING_SIZE)
	{
		data += len - FS_LOG_PENDING_SIZE;
		len = FS_LOG_PENDING_SIZE;
	}
	if (fs_log_pending_len + (int)len > FS_LOG_PENDING_SIZE)
	{
		(void)FS_LogFlush(0);
	}
	if (fs_log_pending_len + (int)len > FS_LOG_PENDING_SIZE)
	{
		/* Flush failed: keep the most recent text so a crash line
		 * still lands in a later retry. */
		drop = fs_log_pending_len + (int)len - FS_LOG_PENDING_SIZE;
		if (drop > fs_log_pending_len)
		{
			drop = fs_log_pending_len;
		}
		if (drop > 0)
		{
			memmove(fs_log_pending, fs_log_pending + drop,
				(size_t)(fs_log_pending_len - drop));
			fs_log_pending_len -= drop;
		}
	}
	memcpy(fs_log_pending + fs_log_pending_len, data, len);
	fs_log_pending_len += (int)len;
	return 0;
}

int FS_LogFlush(int do_sync)
{
	int rv = 0;

	errno = 0;
	if (!fs_log_file && fs_log_pending_len > 0)
	{
		if (FS_LogWritePending() != 0)
		{
			rv = -1;
		}
	}
	else if (fs_log_pending_len > 0 && FS_LogWritePending() != 0)
	{
		rv = -1;
	}
	if (rv == 0 && do_sync && fs_log_file)
	{
		errno = 0;
		if (IO_FSync() != 0)
		{
			rv = -1;
		}
	}
	return rv;
}

int FS_LogClose(void)
{
	int rv;

	rv = FS_LogFlush(1);
	if (fs_log_file)
	{
		errno = 0;
		if (IO_FClose(fs_log_file) != 0 && rv == 0)
		{
			rv = -1;
		}
		fs_log_file = NULL;
		if (rv == 0)
		{
			errno = 0;
			if (IO_FSync() != 0)
			{
				rv = -1;
			}
		}
	}
	return rv;
}

int FS_LogIsOpen(void)
{
	return fs_log_file != NULL;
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

/*
 * Loose-SD directory index.
 *
 * On SD, libkosfat's fs_open() rescans the whole target directory for every
 * loose file (fat_find_dentry); the huge texture dirs cost tens of KiB of
 * directory clusters per open. Intercept fat_find_dentry (linker --wrap)
 * and cache the directory listing in a fixed 32 KiB StaticPool buffer.
 * Only asset directories (textures/models/sound/maps/players/env/sprites/
 * pics) are indexed, so writable trees (config, saves, demos, logs) never
 * hit the cache. FAT32 only; anything else falls back to the real lookup.
 *
 * Entry = hash32(name) + 8-bit length + first/last char + size + cluster +
 * attr = 16 B. A fingerprint mismatch (or a miss) falls back to the real
 * lookup, so odd short aliases/missing names keep libkosfat semantics.
 * The same lookup on a hit avoids the directory scan entirely; dentry
 * timestamps/name and on-disk locations are not needed on the read path
 * (zeroed; writes/unlinks bypass the cache and never touch these dirs).
 */
#define FSDC_POOL_BYTES   (32 * 1024)
#define FSDC_ENTRY_SIZE   16
#define FSDC_MAX_ENTRIES  (FSDC_POOL_BYTES / FSDC_ENTRY_SIZE)
#define FSDC_SLOTS        16
#define FSDC_MIN_FAT32    2

typedef struct __attribute__((packed))
{
	uint8_t name[11];
	uint8_t attr;
	uint8_t reserved;
	uint8_t ctenth;
	uint16_t ctime;
	uint16_t cdate;
	uint16_t adate;
	uint16_t cluster_high;
	uint16_t mtime;
	uint16_t mdate;
	uint16_t cluster_low;
	uint32_t size;
} mk_fat_dentry_t;

typedef struct __attribute__((packed))
{
	uint32_t hash;
	uint32_t size;
	uint32_t cluster;
	uint8_t attr;
	uint8_t len;
	uint8_t c0;
	uint8_t c1;
} fsdc_entry_t;

typedef struct
{
	uint32_t h1;
	uint32_t h2;
	uint32_t cluster;
	uint32_t lru;
	uint16_t count;
	uint16_t offset;
	uint8_t valid;
} fsdc_slot_t;

typedef char mk_check_fat_dentry_size[(sizeof(mk_fat_dentry_t) == 32) ? 1 : -1];
typedef char mk_check_fsdc_entry_size[(sizeof(fsdc_entry_t) == FSDC_ENTRY_SIZE) ? 1 : -1];

/* libkosfat lower-level helpers (fatfs.c, linked in libkosfat.a). */
extern uint8_t *fat_cluster_read(void *fs, uint32_t cl, int *err);
extern uint32_t fat_read_fat(void *fs, uint32_t cl, int *err);
extern int __real_fat_find_dentry(void *fs, const char *fn,
	mk_fat_dentry_t *rv, uint32_t *rcl, uint32_t *roff,
	uint32_t *rlcl, uint32_t *rloff);

static fsdc_slot_t fsdc_slots[FSDC_SLOTS];
static uint8_t *fsdc_pool;
static mem_buffer_t fsdc_pool_buf;
static uint16_t fsdc_used;
static uint32_t fsdc_tick;
static int fsdc_disabled;

static uint32_t
fsdc_rd16(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t
fsdc_rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char
fsdc_lower(int c)
{
	if (c >= 'A' && c <= 'Z')
		return (char)(c + ('a' - 'A'));
	return (char)c;
}

static void
fsdc_hash_n(const char *s, int len, uint32_t *h1, uint32_t *h2)
{
	uint32_t a = 2166136261u;
	uint32_t b = 0x9E3779B9u;
	int i;

	for (i = 0; i < len; i++)
	{
		uint32_t c = (uint8_t)fsdc_lower((uint8_t)s[i]);
		a ^= c;
		a *= 16777619u;
		b ^= c;
		b *= 2246822519u;
	}

	*h1 = a;
	*h2 = b;
}

static qboolean
fsdc_name_key(const char *s, int len, uint32_t *hash, uint8_t *olen,
	uint8_t *c0, uint8_t *c1)
{
	int i;
	uint32_t h1, h2;

	if (len <= 0 || len > 255)
		return false;

	for (i = 0; i < len; i++)
	{
		if ((uint8_t)s[i] < 0x20 || (uint8_t)s[i] >= 0x80)
			return false;
	}

	fsdc_hash_n(s, len, &h1, &h2);
	*hash = h1;
	*olen = (uint8_t)len;
	*c0 = (uint8_t)fsdc_lower((uint8_t)s[0]);
	*c1 = (uint8_t)fsdc_lower((uint8_t)s[len - 1]);
	return true;
}

static qboolean
fsdc_is_asset_dir(const char *path, int len)
{
	static const char *const dirs[] = {
		"textures", "models", "sound", "maps",
		"players", "env", "sprites", "pics", NULL
	};
	int i = 0;

	while (i < len)
	{
		int start, clen, d;

		while (i < len && path[i] == '/')
			i++;
		start = i;
		while (i < len && path[i] != '/')
			i++;
		clen = i - start;
		if (clen <= 0)
			continue;

		for (d = 0; dirs[d]; d++)
		{
			const char *m = dirs[d];
			int k;

			if ((int)strlen(m) != clen)
				continue;
			for (k = 0; k < clen; k++)
			{
				if (fsdc_lower((uint8_t)path[start + k]) != m[k])
					break;
			}
			if (k == clen)
				return true;
		}
	}

	return false;
}

/* FAT32 directory entries by short/exact name -> long name in `name`.
 * Returns 1 on success (nlen set), 0 if unsupported/corrupt.
 * LFN entries are kept in the order libkosfat expects: order N|0x40 .. 1
 * followed by the short entry; any orphan/garbled sequence aborts the cache
 * build (the caller falls back to the real lookup). */
static int
fsdc_scan_dir(mk_fat_fs_t *fs, uint32_t cluster, fsdc_entry_t *out,
	uint16_t max_out, uint16_t *out_count)
{
	uint32_t cluster_size = (uint32_t)fs->sb.bytes_per_sector *
		(uint32_t)fs->sb.sectors_per_cluster;
	uint32_t per_cluster;
	uint32_t cl = cluster;
	uint32_t guard = 0;
	uint16_t count = 0;
	char lfn_buf[261];
	uint8_t lfn_expected = 0;
	uint8_t lfn_got = 0;
	uint8_t lfn_next = 0;
	uint8_t lfn_active = 0;
	uint8_t lfn_bad = 0;
	uint32_t h;
	uint8_t llen, c0, c1;
	static const uint8_t loff[13] = {
		1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30
	};

	if (cluster_size == 0 || (cluster_size % 32) != 0)
		return 0;
	per_cluster = cluster_size / 32;
	if (per_cluster == 0 || per_cluster > 4096 || cl < 2)
		return 0;

	for (;;)
	{
		int err = 0;
		uint8_t *buf;
		uint32_t i;
		qboolean eod = false;
		uint32_t next;

		if (++guard > 4096)
			return 0;

		buf = fat_cluster_read(fs, cl, &err);
		if (!buf)
			return 0;

		for (i = 0; i < per_cluster; i++)
		{
			const uint8_t *raw = buf + i * 32;
			uint8_t attr;
			char name[260];
			int nlen;

			if (raw[0] == 0x00)
			{
				eod = true;
				break;
			}
			if (raw[0] == 0xE5)
			{
				lfn_active = 0;
				lfn_expected = lfn_got = lfn_next = lfn_bad = 0;
				continue;
			}

			attr = raw[11];
			if ((attr & 0x3F) == 0x0F)
			{
				uint8_t ord = raw[0] & 0x3F;
				int pos, k;
				qboolean term = false;

				if (ord == 0 || ord > 20)
				{
					lfn_active = 0;
					lfn_expected = lfn_got = lfn_next = lfn_bad = 0;
					continue;
				}

				if (raw[0] & 0x40)
				{
					lfn_active = 1;
					lfn_expected = ord;
					lfn_got = 1;
					lfn_next = (uint8_t)(ord - 1);
					lfn_bad = 0;
				}
				else if (lfn_active && ord == lfn_next)
				{
					if (lfn_got < 21)
						lfn_got++;
					lfn_next = (uint8_t)(lfn_next - 1);
				}
				else
				{
					lfn_active = 0;
					lfn_expected = lfn_got = lfn_next = lfn_bad = 0;
					continue;
				}

				pos = (int)(ord - 1) * 13;
				for (k = 0; k < 13; k++)
				{
					uint16_t v = (uint16_t)fsdc_rd16(raw + loff[k]);
					int p = pos + k;

					if (p >= 260)
					{
						lfn_bad = 1;
						break;
					}
					if (!term)
					{
						if (v == 0x0000 || v == 0xFFFF)
						{
							term = true;
							lfn_buf[p] = '\0';
						}
						else if (v >= 0x80)
						{
							lfn_bad = 1;
							lfn_buf[p] = '\0';
						}
						else
						{
							lfn_buf[p] = fsdc_lower((int)v);
						}
					}
					else
					{
						lfn_buf[p] = '\0';
					}
				}
				lfn_buf[260] = '\0';
				continue;
			}

			if (attr & 0x08)	/* volume label */
			{
				lfn_active = 0;
				lfn_expected = lfn_got = lfn_next = lfn_bad = 0;
				continue;
			}

			if (lfn_active)
			{
				if (lfn_bad || lfn_got != lfn_expected || lfn_next != 0)
					return 0;
				nlen = 0;
				while (nlen < 260 && lfn_buf[nlen] != '\0')
					nlen++;
				if (nlen == 0 || nlen > 255)
					return 0;
				memcpy(name, lfn_buf, (size_t)nlen);
				name[nlen] = '\0';
			}
			else
			{
				int b, e;

				if (raw[0] == 0x05 || raw[0] >= 0x80)
					return 0;
				nlen = 0;
				b = 8;
				while (b > 0 && raw[b - 1] == ' ')
					b--;
				for (e = 0; e < b; e++)
				{
					if (raw[e] < 0x20 || raw[e] >= 0x80)
						return 0;
					name[nlen++] = fsdc_lower(raw[e]);
				}
				b = 11;
				while (b > 8 && raw[b - 1] == ' ')
					b--;
				if (b > 8)
				{
					name[nlen++] = '.';
					for (e = 8; e < b; e++)
					{
						if (raw[e] < 0x20 || raw[e] >= 0x80)
							return 0;
						name[nlen++] = fsdc_lower(raw[e]);
					}
				}
				name[nlen] = '\0';
			}
			lfn_active = 0;
			lfn_expected = lfn_got = lfn_next = lfn_bad = 0;

			if (nlen == 0 ||
				(nlen == 1 && name[0] == '.') ||
				(nlen == 2 && name[0] == '.' && name[1] == '.'))
			{
				continue;
			}

			if (!fsdc_name_key(name, nlen, &h, &llen, &c0, &c1))
				return 0;
			if (count >= (out ? max_out : FSDC_MAX_ENTRIES))
				return 0;
			if (out)
			{
				fsdc_entry_t *e = &out[count];
				e->hash = h;
				e->cluster = fsdc_rd16(raw + 26) |
					(fsdc_rd16(raw + 20) << 16);
				e->size = fsdc_rd32(raw + 28);
				e->attr = attr;
				e->len = llen;
				e->c0 = c0;
				e->c1 = c1;
			}
			count++;
		}

		if (eod)
			break;

		next = fat_read_fat(fs, cl, &err);
		if (next == 0xFFFFFFFFu)
			return 0;
		if ((next & 0x0FFFFFFFu) >= 0x0FFFFFF8u)
			break;
		if (next < 2)
			return 0;
		cl = next;
	}

	*out_count = count;
	return 1;
}

static void
fsdc_compact(void)
{
	uint16_t write = 0;
	uint16_t old, cnt;
	uint32_t last_off = 0;
	qboolean have_last = false;

	for (;;)
	{
		int i, best = -1;

		for (i = 0; i < FSDC_SLOTS; i++)
		{
			if (!fsdc_slots[i].valid)
				continue;
			if (have_last && fsdc_slots[i].offset <= last_off)
				continue;
			if (best < 0 || fsdc_slots[i].offset < fsdc_slots[best].offset)
				best = i;
		}
		if (best < 0)
			break;

		old = fsdc_slots[best].offset;
		cnt = fsdc_slots[best].count;

		if (old != write)
		{
			memmove(fsdc_pool + (size_t)write * FSDC_ENTRY_SIZE,
				fsdc_pool + (size_t)old * FSDC_ENTRY_SIZE,
				(size_t)cnt * FSDC_ENTRY_SIZE);
		}
		fsdc_slots[best].offset = write;
		write = (uint16_t)(write + cnt);
		last_off = old;
		have_last = true;
	}

	fsdc_used = write;
}

static qboolean
fsdc_ensure(uint16_t need)
{
	if (need == 0 || need > FSDC_MAX_ENTRIES)
		return false;

	for (;;)
	{
		int i, ninv = 0, best = -1;
		uint32_t sum = 0;
		uint32_t oldest = 0;

		for (i = 0; i < FSDC_SLOTS; i++)
		{
			if (!fsdc_slots[i].valid)
				continue;
			ninv++;
			sum += fsdc_slots[i].count;
			if (best < 0 || fsdc_slots[i].lru < oldest)
			{
				best = i;
				oldest = fsdc_slots[i].lru;
			}
		}

		if (ninv < FSDC_SLOTS && sum + need <= FSDC_MAX_ENTRIES)
			break;
		if (best < 0)
			return false;
		fsdc_slots[best].valid = 0;
	}

	fsdc_compact();
	return true;
}

static fsdc_slot_t *
fsdc_find_slot(uint32_t h1, uint32_t h2)
{
	int i;

	for (i = 0; i < FSDC_SLOTS; i++)
	{
		if (fsdc_slots[i].valid && fsdc_slots[i].h1 == h1 &&
			fsdc_slots[i].h2 == h2)
		{
			fsdc_slots[i].lru = ++fsdc_tick;
			return &fsdc_slots[i];
		}
	}
	return NULL;
}

static void
fsdc_invalidate_all(void)
{
	Mem_Zero(fsdc_slots, sizeof(fsdc_slots));
	fsdc_used = 0;
}

int
__wrap_fat_find_dentry(void *fsv, const char *fn, mk_fat_dentry_t *rv,
	uint32_t *rcl, uint32_t *roff, uint32_t *rlcl, uint32_t *rloff)
{
	mk_fat_fs_t *fs = (mk_fat_fs_t *)fsv;
	const char *slash, *leaf;
	char dirpath[MAX_OSPATH];
	int dir_len, leaf_len, i;
	uint32_t dh1, dh2, lh;
	uint8_t llen, lc0, lc1;
	fsdc_slot_t *slot;
	fsdc_entry_t *ents;

	if (fsdc_bypass || fsdc_disabled || !fs || !fn || !rv ||
		fs->sb.fs_type != FSDC_MIN_FAT32)
	{
		return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
	}

	slash = strrchr(fn, '/');
	if (!slash || slash[1] == '\0' || !fsdc_is_asset_dir(fn, (int)(slash - fn)))
	{
		return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
	}

	leaf = slash + 1;
	leaf_len = (int)strlen(leaf);
	dir_len = (int)(slash - fn);
	if (dir_len <= 0)
	{
		dirpath[0] = '/';
		dirpath[1] = '\0';
		dir_len = 1;
	}
	else
	{
		if (dir_len >= (int)sizeof(dirpath))
		{
			return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
		}
		memcpy(dirpath, fn, (size_t)dir_len);
		dirpath[dir_len] = '\0';
	}

	if (!fsdc_name_key(leaf, leaf_len, &lh, &llen, &lc0, &lc1))
	{
		return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
	}
	fsdc_hash_n(dirpath, dir_len, &dh1, &dh2);

	slot = fsdc_find_slot(dh1, dh2);
	if (!slot)
	{
		mk_fat_dentry_t pdent;
		uint32_t prcl = 0, proff = 0, prlcl = 0, prloff = 0;
		uint32_t dcl;
		uint16_t cnt = 0, filled = 0;
		uint16_t free_entries;
		int si = -1;
		int direct = 0;
		uint16_t off;

		if (!fsdc_pool)
		{
			fsdc_pool_buf = Mem_BufferCreate(globals_island,
				"fs_dircache", FSDC_POOL_BYTES, TAG_FILESYSTEM);
			if (fsdc_pool_buf)
				fsdc_pool = (uint8_t *)Mem_BufferData(fsdc_pool_buf);
			if (!fsdc_pool)
			{
				fsdc_disabled = 1;
				return __real_fat_find_dentry(fsv, fn, rv, rcl,
					roff, rlcl, rloff);
			}
			Mem_Zero(fsdc_slots, sizeof(fsdc_slots));
			fsdc_used = 0;
			fsdc_tick = 0;
		}

		if (__real_fat_find_dentry(fsv, dirpath, &pdent, &prcl, &proff,
				&prlcl, &prloff) != 0 ||
			!(pdent.attr & 0x10))
		{
			return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
		}

		dcl = (uint32_t)pdent.cluster_low |
			((uint32_t)pdent.cluster_high << 16);
		if (dcl < 2)
		{
			return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
		}

		/* Single-pass fast path: if there is a free slot, scan the
		 * directory once straight into the pool's free tail. Only when
		 * the tail cannot fit the directory (or the scan fails) do we
		 * pay the old count + ensure + rescan path. */
		for (i = 0; i < FSDC_SLOTS; i++)
		{
			if (!fsdc_slots[i].valid)
			{
				si = i;
				break;
			}
		}
		if (si < 0)
		{
			int best = -1;
			uint32_t oldest = 0;
			for (i = 0; i < FSDC_SLOTS; i++)
			{
				if (best < 0 || fsdc_slots[i].lru < oldest)
				{
					best = i;
					oldest = fsdc_slots[i].lru;
				}
			}
			if (best >= 0)
			{
				fsdc_slots[best].valid = 0;
				si = best;
			}
			fsdc_compact();
		}
		off = fsdc_used;
		free_entries = (uint16_t)(FSDC_MAX_ENTRIES - off);
		if (si >= 0 && free_entries > 0 &&
			fsdc_scan_dir(fs, dcl,
				(fsdc_entry_t *)(fsdc_pool +
					(size_t)off * FSDC_ENTRY_SIZE),
				free_entries, &cnt) && cnt > 0)
		{
			fsdc_used = (uint16_t)(off + cnt);
			direct = 1;
		}

		if (!direct)
		{
			if (!fsdc_scan_dir(fs, dcl, NULL, FSDC_MAX_ENTRIES, &cnt) ||
				cnt == 0 || !fsdc_ensure(cnt))
			{
				return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
			}

			si = -1;
			for (i = 0; i < FSDC_SLOTS; i++)
			{
				if (!fsdc_slots[i].valid)
				{
					si = i;
					break;
				}
			}
			if (si < 0)
			{
				return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
			}

			off = fsdc_used;
			fsdc_used = (uint16_t)(off + cnt);
			if (!fsdc_scan_dir(fs, dcl,
					(fsdc_entry_t *)(fsdc_pool + (size_t)off * FSDC_ENTRY_SIZE),
					cnt, &filled) || filled != cnt)
			{
				fsdc_used = off;
				return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
			}
		}

		Mem_Zero(&fsdc_slots[si], sizeof(fsdc_slots[si]));
		fsdc_slots[si].h1 = dh1;
		fsdc_slots[si].h2 = dh2;
		fsdc_slots[si].cluster = dcl;
		fsdc_slots[si].offset = off;
		fsdc_slots[si].count = cnt;
		fsdc_slots[si].lru = ++fsdc_tick;
		fsdc_slots[si].valid = 1;
		slot = &fsdc_slots[si];
	}

	ents = (fsdc_entry_t *)(fsdc_pool +
		(size_t)slot->offset * FSDC_ENTRY_SIZE);

	for (i = 0; i < slot->count; i++)
	{
		fsdc_entry_t *e = &ents[i];

		if (e->hash == lh && e->len == llen &&
			e->c0 == lc0 && e->c1 == lc1)
		{
			Mem_Zero(rv, sizeof(*rv));
			rv->attr = e->attr;
			rv->cluster_low = (uint16_t)(e->cluster & 0xFFFFu);
			rv->cluster_high = (uint16_t)(e->cluster >> 16);
			rv->size = e->size;
			if (rcl) *rcl = 0;
			if (roff) *roff = 0;
			if (rlcl) *rlcl = 0;
			if (rloff) *rloff = 0;
			slot->lru = ++fsdc_tick;
			return 0;
		}
	}

	return __real_fat_find_dentry(fsv, fn, rv, rcl, roff, rlcl, rloff);
}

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
