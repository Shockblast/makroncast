/*
 * sdlab - minimal KOS + ramcast SD probe (Makroncast memory layout replica)
 *
 * Purpose: isolate "does a KOS app with Makroncast's reduced heap carve-out
 * still mount/read/write the SD" from the game itself. The mount sequence
 * runs TWICE in one boot: once before the ramcast carve (full KOS
 * headroom) and once after (Makroncast's ~80 KiB), with a raw boot-sector
 * read probe (signature + FAT geometry straight from the partition
 * blockdev) before each mount attempt set. That splits the failure space:
 *   pre OK / post FAIL  -> carve-out headroom (fatfs cache allocs)
 *   boot read fails     -> card/driver state right after sd_init
 *   boot fine, mount -1 -> BPB parse or mount-point state
 * v7: blockdev comes from sd_blockdev_for_partition() (v1-v6 used the
 * whole-device variant, start_block=0, which reads the MBR as the FAT
 * boot sector on partitioned cards -> bps=0 -> mount always -1).
 * Results on screen (640x480 minifont) and flushed to the VMU
 * (SDLBnn slots) after the mount phases and at exit; compare printed
 * FNV hashes with the host values in README.md. No game code, no
 * Makroncast headers beyond ramcast.
 */

#include <kos.h>
#include <kos/dbgio.h>
#include <dc/video.h>
#include <dc/minifont.h>
#include <dc/maple.h>
#include <dc/sd.h>
#include <dc/vmufs.h>
#include <fat/fs_fat.h>
#include <ramcast/ramcast.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern uint32_t _arch_mem_top;
extern size_t ramcast_pool_total;

#ifndef SDLAD_POOL_MB
#define SDLAD_POOL_MB 16
#endif

/* Bytes shaved off the replica pool (postfit variant): leaves the KOS
 * heap enough room for libkosfat's 128 KiB mount cache after the
 * carve. The faithful replica (80 KiB headroom, no malloc wrap in
 * the lab) cannot mount post-carve: the cache memalign fails midway
 * and fat_fs_init's failure path frees uninitialized cache pointers,
 * corrupting the heap. In the game the wrap routes those memaligns
 * to the ramcast zone, so this trim only simulates the wrap's
 * effect on allocatable space. */
#ifndef SDLAD_CARVE_TRIM_KB
#define SDLAD_CARVE_TRIM_KB 0
#endif

static int line_y = 24;

/* Every screen line is also accumulated here and flushed to the VMU
 * (SDLBnn slots, Frz packing) so results survive without a serial
 * terminal or a readable CRT photo. Static buffers: the flush path
 * must not depend on heap state after the carve-out. */
static char vmulog[16384];
static size_t vmulog_len;
static uint8_t vmu_packed[128 + 16384];

static void
line(const char *s)
{
	size_t ll = strlen(s);

	/* CRT overscan eats the edges: keep text inside a safe area
	   (x>=48, y in [24,456)) so photos of the screen stay readable. */
	if (line_y < 456)
		minifont_draw_str(vram_s + line_y * 640 + 48, 640, s);
	line_y += 15;

	if (vmulog_len + ll + 1 < sizeof(vmulog))
	{
		memcpy(vmulog + vmulog_len, s, ll);
		vmulog_len += ll;
		vmulog[vmulog_len++] = '\n';
		vmulog[vmulog_len] = '\0';
	}
}

static void
linef(const char *fmt, ...)
{
	char buf[160];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	line(buf);
}

static unsigned
headroom_kb(void)
{
	uintptr_t now = (uintptr_t)sbrk(0);
	uintptr_t top = (uintptr_t)_arch_mem_top;

	return (top > now) ? (unsigned)((top - now) / 1024) : 0;
}

static uint16_t
lab_crc16(const uint8_t *data, size_t len)
{
	uint16_t rv = 0, tmp;
	size_t n;

	for (n = 0; n < len; n++)
	{
		tmp = (uint16_t)((rv >> 8) ^ data[n]);
		tmp ^= (uint16_t)(tmp >> 4);
		rv = (uint16_t)((rv << 8) ^ (tmp << 12) ^ (tmp << 5) ^ tmp);
	}
	return rv;
}

/* Flush the accumulated screen log to the VMU (SDLBnn slots, same
 * 128 B VMS packing as the game's freeze reports). Best-effort.
 * Markers before every call that can hang (enum/readdir/write) so a
 * freeze inside the flush names the culprit on screen. The payload
 * is the log snapshot taken at entry: marker lines printed during
 * the flush itself land in the NEXT flush, not this one. */
static void
lab_vmu_flush(void)
{
	maple_device_t *dev;
	vmu_dir_t *dirs = NULL;
	int ndirs = 0;
	int slot, i, taken, wr;
	char name[16];
	char fn[VMU_FILENAME_SIZE + 1];
	size_t need, padded, snap;
	uint16_t crc;

	snap = vmulog_len;
	if (!snap)
		return;

	line("flush: enum...");
	dev = maple_enum_dev(0, 1);	/* A1: Makroncast default vmu_port */
	line("flush: enum done");
	if (!dev)
	{
		linef("vmu log: no VMU in A1");
		return;
	}

	strcpy(name, "SDLB00");
	line("flush: readdir...");
	if (vmufs_readdir(dev, &dirs, &ndirs) >= 0)
	{
		line("flush: readdir done");
		for (slot = 0; slot <= 99; slot++)
		{
			snprintf(name, sizeof(name), "SDLB%02d", slot);
			taken = 0;
			for (i = 0; i < ndirs; i++)
			{
				if (dirs[i].filetype == 0x00)
					continue;
				memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
				fn[VMU_FILENAME_SIZE] = '\0';
				if (!strcmp(fn, name))
				{
					taken = 1;
					break;
				}
			}
			if (!taken)
				break;
		}
		free(dirs);
		if (slot > 99)
		{
			linef("vmu log: no free slot");
			return;
		}
	}

	need = 128 + snap;
	memset(vmu_packed, ' ', 5);
	memcpy(vmu_packed, "Q2 SDLB ", 8);
	memset(vmu_packed + 16, ' ', 32);
	memcpy(vmu_packed + 16, "sdlab results", 13);
	memset(vmu_packed + 48, 0, 16);
	memcpy(vmu_packed + 48, "MAKRONCAST_Q2", 13);
	vmu_packed[64] = 0;
	vmu_packed[65] = 0;
	vmu_packed[66] = 1;
	vmu_packed[67] = 0;
	vmu_packed[68] = 0;
	vmu_packed[69] = 0;
	vmu_packed[72] = (uint8_t)(snap & 0xFF);
	vmu_packed[73] = (uint8_t)((snap >> 8) & 0xFF);
	vmu_packed[74] = (uint8_t)((snap >> 16) & 0xFF);
	vmu_packed[75] = (uint8_t)((snap >> 24) & 0xFF);
	memcpy(vmu_packed + 128, vmulog, snap);
	crc = lab_crc16(vmu_packed, need);
	vmu_packed[70] = (uint8_t)(crc & 0xFF);
	vmu_packed[71] = (uint8_t)(crc >> 8);
	padded = (need + 511) / 512;

	linef("flush: write %s (%u B)...", name, (unsigned)need);
	wr = vmufs_write(dev, name, vmu_packed, need, VMUFS_OVERWRITE);
	linef("vmu log %s rc=%d (%u blocks)", name, wr, (unsigned)padded);
}

/* Set once the card was successfully initialized in the pre phase:
 * the post phase must NOT re-run sd_init_ex (second init on an
 * already-initialized SCIF card is a hang suspect and adds nothing).
 * NOTE: only the card init is skipped in post. The blockdev must be
 * recreated every phase/attempt: fs_fat_unmount and every failed
 * fat_fs_init call bd->shutdown(), which frees dev_data. Reusing a
 * stale bd (the v6-v10 post hang) reads start_block from freed
 * memory -- after the 16 MiB carve that chunk is long reused. */
static int sd_inited_once;

/* Partition-0 blockdev (start_block = partition LBA), whole-device
 * fallback for unpartitioned ("superfloppy") cards. Fresh dev_data
 * allocation on every call; callers must not reuse a bd after any
 * mount attempt or unmount. */
static int
sd_fresh_blockdev(const char *tag, kos_blockdev_t *bd)
{
	uint8_t ptype = 0;
	int rc;

	rc = sd_blockdev_for_partition(0, bd, &ptype);
	linef("%s blockdev part0 rc=%d type=%02x", tag, rc, ptype);
	if (rc != 0)
	{
		rc = sd_blockdev_for_device(bd);
		linef("%s blockdev device rc=%d (fallback)", tag, rc);
	}
	return rc;
}

/* One full mount sequence (init -> LBA0 probe -> fat_init -> RW mount
 * retries -> umount+retry -> RO fallback). Returns 0 when /sd ends up
 * mounted, last rc otherwise. Prints every step with the phase tag. */
static int
sd_try_mount(const char *tag, kos_blockdev_t *bd)
{
	static const sd_init_params_t sd_params[2] = {
		{ SD_IF_SCI, true },
		{ SD_IF_SCIF, true },
	};
	unsigned char sector[512];
	int attempt;
	int mtry;
	int mrc;
	int rc = -1;
	int bd_live = 0;

	if (sd_inited_once)
	{
		linef("%s init SKIPPED (reuse pre)", tag);
		rc = 0;
	}
	else
	{
		for (attempt = 0; attempt < 2 && rc != 0; attempt++)
		{
			linef("%s init %s...", tag, attempt ? "SCIF" : "SCI");
			rc = sd_init_ex(&sd_params[attempt]);
			linef("%s init %s rc=%d", tag, attempt ? "SCIF" : "SCI", rc);
		}
		if (rc == 0)
			sd_inited_once = 1;
	}
	if (rc != 0)
		return rc;

	/* Fresh blockdev for this phase (see sd_fresh_blockdev): a bd
	 * from a previous mount/unmount cycle has freed dev_data. */
	rc = sd_fresh_blockdev(tag, bd);
	if (rc != 0)
		return rc;
	bd_live = 1;

	/* Raw boot-sector probe through the partition blockdev: block 0
	 * here is the FAT boot sector the mount will parse (bps must be
	 * 512). On the old whole-device blockdev this read the MBR
	 * instead (bps=0) -- that mismatch alone made every mount -1.
	 * Cache footprint of a mount ~ 8 clusters (FAT_CACHE_BLOCKS). */
	linef("%s boot0 reading block0...", tag);
	rc = bd->read_blocks(bd, 0, 1, sector);
	linef("%s boot0 rc=%d sig=%02x%02x bps=%d spc=%d cache~%uK", tag, rc,
		sector[510], sector[511],
		sector[11] | (sector[12] << 8), sector[13],
		(unsigned)(8 * sector[13] * 512 / 1024));
	if (rc != 0)
		return rc;

	linef("%s fat_init calling... (headroom %u KiB)", tag, headroom_kb());
	rc = fs_fat_init();
	linef("%s fat_init rc=%d", tag, rc);
	if (rc != 0)
		return rc;

	/* Mount attempts use mrc (rc is 0 from fat_init here — reusing it
	   as the loop condition was the v4 false-MOUNTED bug). Every
	   failed attempt frees the blockdev's dev_data (bd->shutdown in
	   the fat failure paths), so a retry must recreate the bd. */
	linef("%s mounting...", tag);
	mrc = -1;
	for (mtry = 0; mtry < 3 && mrc != 0; mtry++)
	{
		thd_sleep(500);
		if (!bd_live)
		{
			rc = sd_fresh_blockdev(tag, bd);
			if (rc != 0)
				break;
			bd_live = 1;
		}
		linef("%s mount try%d calling... (headroom %u KiB)", tag, mtry,
			headroom_kb());
		mrc = fs_fat_mount("/sd", bd, FS_FAT_MOUNT_READWRITE);
		linef("%s mount try%d rc=%d", tag, mtry, mrc);
		if (mrc != 0)
			bd_live = 0;
	}
	if (mrc != 0)
	{
		int urc = fs_fat_unmount("/sd");

		linef("%s unmount rc=%d", tag, urc);
		for (mtry = 0; mtry < 2 && mrc != 0; mtry++)
		{
			thd_sleep(500);
			if (!bd_live)
			{
				rc = sd_fresh_blockdev(tag, bd);
				if (rc != 0)
					break;
				bd_live = 1;
			}
			linef("%s mount2 try%d calling...", tag, mtry);
			mrc = fs_fat_mount("/sd", bd, FS_FAT_MOUNT_READWRITE);
			linef("%s mount2 try%d rc=%d", tag, mtry, mrc);
			if (mrc != 0)
				bd_live = 0;
		}
	}
	if (mrc != 0)
	{
		for (mtry = 0; mtry < 2 && mrc != 0; mtry++)
		{
			if (!bd_live)
			{
				rc = sd_fresh_blockdev(tag, bd);
				if (rc != 0)
					break;
				bd_live = 1;
			}
			linef("%s mountRO try%d calling...", tag, mtry);
			mrc = fs_fat_mount("/sd", bd, FS_FAT_MOUNT_READONLY);
			linef("%s mountRO try%d rc=%d", tag, mtry, mrc);
			if (mrc == 0)
				linef("%s NOTE mounted READ-ONLY", tag);
			else
				bd_live = 0;
		}
	}
	return mrc;
}

static void
test_dir(const char *path)
{
	DIR *d;

	d = opendir(path);
	if (d)
	{
		linef("opendir %-30s OK", path);
		closedir(d);
	}
	else
		linef("opendir %-30s FAIL errno=%d", path, errno);
}

/* Streamed FNV-1a over the whole file (8 KiB chunks, bounded RAM). */
static void
test_read_fnv(const char *path)
{
	FILE *f;
	unsigned char buf[8192];
	uint32_t h = 2166136261u;
	size_t n;
	long total = 0;

	f = fopen(path, "rb");
	if (!f)
	{
		linef("read %-30s FAIL errno=%d", path, errno);
		return;
	}
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
	{
		size_t i;

		for (i = 0; i < n; i++)
		{
			h ^= buf[i];
			h *= 16777619u;
		}
		total += (long)n;
	}
	fclose(f);
	linef("read %-30s size=%ld fnv=%08x", path, total, h);
}

/* Root-level file probe: size via seek-end + FNV of the first 8 KiB
 * only (bounded time/memory even for a 128 MiB CDI). Root-vs-nested
 * split: if this works while nested reads fail, traversal is broken. */
static void
test_read_head(const char *path)
{
	FILE *f;
	unsigned char buf[8192];
	uint32_t h = 2166136261u;
	size_t n;
	long size;

	f = fopen(path, "rb");
	if (!f)
	{
		linef("head %-30s FAIL errno=%d", path, errno);
		return;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	n = fread(buf, 1, sizeof(buf), f);
	fclose(f);
	{
		size_t i;

		for (i = 0; i < n; i++)
		{
			h ^= buf[i];
			h *= 16777619u;
		}
	}
	linef("head %-30s size=%ld fnv8k=%08x", path, size, h);
}

/* First free /sd/quake2/<prefix>NN<ext> slot (same scan the game's
 * Metrics_WriteTextToSD uses), so successive runs never overwrite
 * each other's outputs. Returns slot or -1. */
static int
find_sd_slot(const char *prefix, const char *ext, char *out, size_t outsz)
{
	int slot;

	for (slot = 0; slot <= 99; slot++)
	{
		FILE *f;

		snprintf(out, outsz, "/sd/quake2/%s%02d%s", prefix, slot, ext);
		f = fopen(out, "r");
		if (!f)
			return slot;
		fclose(f);
	}
	return -1;
}

/* Text-log write to SD: /sd/quake2/sdlabNN.log with the accumulated
 * screen log (snapshot at entry), read back and compared byte for
 * byte. This is the write shape the game dumps need. */
static void
test_write_log(void)
{
	char path[64];
	unsigned char buf[8192];
	FILE *f;
	size_t snap = vmulog_len;
	size_t off = 0, n;
	int bad = 0;

	if (find_sd_slot("sdlab", ".log", path, sizeof(path)) < 0)
	{
		line("writelog                  FAIL (no free slot)");
		return;
	}

	linef("writelog writing %s (%u B)...", path, (unsigned)snap);
	f = fopen(path, "wb");
	if (!f)
	{
		linef("writelog %-26s FAIL(open) errno=%d", path, errno);
		return;
	}
	if (fwrite(vmulog, 1, snap, f) != snap)
	{
		linef("writelog %-26s FAIL (short write)", path);
		fclose(f);
		return;
	}
	fclose(f);
	fs_fat_sync("/sd");

	f = fopen(path, "rb");
	if (!f)
	{
		linef("writelog %-26s FAIL (reopen)", path);
		return;
	}
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
	{
		if (off + n > snap || memcmp(buf, vmulog + off, n))
			bad = 1;
		off += n;
	}
	fclose(f);

	if (bad || off != snap)
		linef("writelog %-26s FAIL (mismatch %u/%u)", path,
			(unsigned)off, (unsigned)snap);
	else
		linef("writelog %-26s OK (verify %uB)", path, (unsigned)snap);
}

/* Append probe: v12 used fopen("a") -- libkosfat ignores O_APPEND
 * and silently loses every byte (readback size=0, no hang, both
 * phases). v13 emulates append manually on the proven write path:
 * fopen("r+") + fseek(END) for existing files, fopen("w+") to
 * create. Markers before each step. */
static void
test_append(void)
{
	static const char line1[] = "append line1\n";
	static const char line2[] = "append line2\n";
	char path[64];
	char buf[64];
	FILE *f;
	size_t n;

	if (find_sd_slot("append", ".log", path, sizeof(path)) < 0)
	{
		line("append                    FAIL (no free slot)");
		return;
	}

	linef("append %s create via r+/w+...", path);
	f = fopen(path, "r+");
	if (!f)
		f = fopen(path, "w+");
	if (!f)
	{
		linef("append %-26s FAIL(open1) errno=%d", path, errno);
		return;
	}
	line("append fwrite#1...");
	fwrite(line1, 1, sizeof(line1) - 1, f);
	line("append fclose#1...");
	fclose(f);
	line("append sync#1...");
	fs_fat_sync("/sd");
	line("append sync#1 done");

	line("append reopen r+ seek-end...");
	f = fopen(path, "r+");
	if (!f)
	{
		linef("append %-26s FAIL(open2) errno=%d", path, errno);
		return;
	}
	if (fseek(f, 0, SEEK_END) != 0)
	{
		linef("append %-26s FAIL(seek-end) errno=%d", path, errno);
		fclose(f);
		return;
	}
	line("append fwrite#2...");
	fwrite(line2, 1, sizeof(line2) - 1, f);
	line("append fclose#2...");
	fclose(f);
	line("append sync#2...");
	fs_fat_sync("/sd");
	line("append sync#2 done");

	line("append reopen read...");
	f = fopen(path, "rb");
	if (!f)
	{
		linef("append %-26s FAIL(reopen) errno=%d", path, errno);
		return;
	}
	memset(buf, 0, sizeof(buf));
	n = fread(buf, 1, sizeof(buf) - 1, f);
	fclose(f);
	if (n == (sizeof(line1) - 1) + (sizeof(line2) - 1) &&
	    !memcmp(buf, line1, sizeof(line1) - 1) &&
	    !memcmp(buf + sizeof(line1) - 1, line2, sizeof(line2) - 1))
		linef("append %-26s OK (%u B)", path, (unsigned)n);
	else
		linef("append %-26s FAIL (size=%u)", path, (unsigned)n);
}

static void
test_write(void)
{
	static unsigned char pat[8192];
	char path[64];
	FILE *f;
	size_t i;
	int bad = -1;

	if (find_sd_slot("sdtest", ".bin", path, sizeof(path)) < 0)
	{
		line("write                     FAIL (no free slot)");
		return;
	}

	for (i = 0; i < sizeof(pat); i++)
		pat[i] = (unsigned char)(i * 7 + 3);

	linef("write writing %s...", path);
	f = fopen(path, "wb");
	if (!f)
	{
		linef("write %-30s FAIL(open) errno=%d", path, errno);
		return;
	}
	if (fwrite(pat, 1, sizeof(pat), f) != sizeof(pat))
	{
		linef("write %-30s FAIL (short write)", path);
		fclose(f);
		return;
	}
	fclose(f);
	fs_fat_sync("/sd");

	f = fopen(path, "rb");
	if (!f)
	{
		linef("write %-30s FAIL (reopen)", path);
		return;
	}
	memset(pat, 0, sizeof(pat));
	if (fread(pat, 1, sizeof(pat), f) != sizeof(pat))
		bad = -2;
	else
		for (i = 0; i < sizeof(pat); i++)
			if (pat[i] != (unsigned char)(i * 7 + 3))
			{
				bad = (int)i;
				break;
			}
	fclose(f);

	if (bad == -1)
		linef("write %-30s OK (verify 8192B)", path);
	else if (bad == -2)
		linef("write %-30s FAIL (short readback)", path);
	else
		linef("write %-30s FAIL (mismatch @%d)", path, bad);
}

int
main(int argc, char **argv)
{
	MemConfig mc;
	kos_blockdev_t bd;
	int rc;

	(void)argc;
	(void)argv;

#ifdef SDLAD_SERIAL_SCIF
	/* Replicate the game's WITH_SERIAL=yes boot prefix: dbgio on
	 * SCIF plus early write(1,...) lines BEFORE any SD init. If the
	 * card hangs off the SCIF pins, this UART traffic at boot is
	 * what destroys subsequent SD communication (main_dc.c warns
	 * about exactly this). Baseline v8 has no serial involvement. */
	dbgio_dev_select("scif");
	write(1, "=== Makroncast main() START ===\n",
		strlen("=== Makroncast main() START ===\n"));
	write(1, "--- MEM_Init begin ---\n",
		strlen("--- MEM_Init begin ---\n"));
	write(1, "--- MEM_InitIslands OK ---\n",
		strlen("--- MEM_InitIslands OK ---\n"));
	write(1, "--- calling Qcommon_Init (game thread) ... ---\n",
		strlen("--- calling Qcommon_Init (game thread) ... ---\n"));
#endif

	vid_init(DM_640x480, PM_RGB565);
	memset(vram_s, 0, 640 * 480 * 2);
#ifdef SDLAD_SERIAL_SCIF
	line("sdlab v13-serial: manual append (r+/seek-end) probe");
#else
	line("sdlab v13: manual append (r+/seek-end) probe");
#endif
	linef("headroom at boot        %u KiB", headroom_kb());

	/* --- SD mount BEFORE the carve (full KOS headroom) --- */
	rc = sd_try_mount("pre", &bd);
	linef("pre result              %s (headroom %u KiB)",
		rc == 0 ? "MOUNTED" : "FAILED", headroom_kb());
	if (rc == 0)
	{
		int urc;

		/* Read/write in the PRE phase (v8): until now the lab
		 * mounted and unmounted without ever reading, so the
		 * nested libkosfat read path on HW was never verified.
		 * The game hangs on a black screen with the SD now
		 * mountable -- this is the prime suspect. Markers name
		 * the operation if one of them hangs. */
		line("pre-read: dirs...");
		test_dir("/sd");
		test_dir("/sd/quake2");
		test_dir("/sd/quake2/baseq2/pics");
		line("pre-read: conchars...");
		test_read_fnv("/sd/quake2/baseq2/pics/conchars.pcx");
		line("pre-read: train head...");
		test_read_head("/sd/quake2/baseq2/maps/train.mcbsp");
		line("pre-read: write test...");
		test_write_log();
		test_write();
		line("pre-read: append test...");
		test_append();

		line("pre: unmounting...");
		urc = fs_fat_unmount("/sd");
		linef("pre unmount for post    rc=%d", urc);
	}

	/* Flush the full pre phase to the VMU BEFORE the carve: the
	 * post-carve flush hung in v6, losing exactly this evidence. */
	line("pre: flushing log...");
	lab_vmu_flush();

	/* --- ramcast replica of Makroncast's 16 MB carve-out ---
	 * SDLAD_POOL_MB=4 (sdlab_big): pool shrunk so KOS keeps >10 MiB
	 * of sbrk headroom instead of Makroncast's ~80 KiB — A/B probe. */
	memset(&mc, 0, sizeof(mc));
	mc.pool_addr = NULL;
	mc.pool_size = (size_t)SDLAD_POOL_MB * 1024 * 1024 -
		(size_t)SDLAD_CARVE_TRIM_KB * 1024;
	mc.heap_size = (SDLAD_POOL_MB >= 16) ? (2 * 1024 * 1024 + 512 * 1024)
					      : (1 * 1024 * 1024);
	mc.stack_margin = 65536 + 64 + 16 * 1024; /* THD_KERNEL_STACK + KOS_HEADROOM_KB=16 */
	linef("variant pool=%d MiB trim=%d KiB heap=%u KiB", SDLAD_POOL_MB,
		SDLAD_CARVE_TRIM_KB, (unsigned)(mc.heap_size / 1024));
	line("carve: Mem_Init calling...");
	Mem_Init(&mc);
	linef("ramcast pool audited    %u KiB", (unsigned)(ramcast_pool_total / 1024));
	Mem_CreateIsland("StaticPool", 512 * 1024, RC_TAG_USER_BASE + 20, RAMCAST_ISL_STATIC);
	if (ramcast_pool_total > 512 * 1024 + mc.heap_size + 1024)
		Mem_CreateIsland("HunkPool",
			ramcast_pool_total - 512 * 1024 - mc.heap_size - 1024,
			RC_TAG_USER_BASE + 3, RAMCAST_ISL_TRANSIENT);
	linef("headroom after ramcast  %u KiB", headroom_kb());
	/* Flush before the risky post-carve mount: if that hangs, this
	   slot (with the full pre phase) is already on the VMU. The
	   marker line separates flush-hang from mount-hang on screen. */
	line("post: flushing log...");
	lab_vmu_flush();

	/* --- SD mount AFTER the carve (Makroncast conditions) --- */
	rc = sd_try_mount("post", &bd);
	linef("post result             %s (headroom %u KiB)",
		rc == 0 ? "MOUNTED" : "FAILED", headroom_kb());
	lab_vmu_flush();

	/* --- directory probes: root first, then nested --- */
	line("post-read: dirs...");
	test_dir("/sd");
	test_dir("/sd/quake2");
	test_dir("/sd/quake2/baseq2");
	test_dir("/sd/quake2/baseq2/pics");
	test_dir("/sd/baseq2");
	test_dir("/sd/baseq2/pics");

	/* --- streamed reads with FNV-1a (compare vs README values) --- */
	line("post-read: conchars...");
	test_read_fnv("/sd/quake2/baseq2/pics/conchars.pcx");
	test_read_fnv("/sd/baseq2/pics/conchars.pcx");
	test_read_fnv("/sd/quake2/baseq2/maps/train.mcbsp");
	/* 8.3 uppercase-alias probe: separates LFN lookup failure from
	   traversal failure (all other probes use the lowercase LFNs). */
	test_read_fnv("/sd/QUAKE2/BASEQ2/PICS/CONCHARS.PCX");
	/* Root-level file probe (the CDI itself lives at /sd root). */
	test_read_head("/sd/makroncast_dc_min_pvr_aica.cdi");

	/* --- write + readback verify (8192B pattern + text log) --- */
	line("post-read: write test...");
	lab_vmu_flush();	/* log so far survives even if the write hangs */
	test_write_log();
	test_write();
	line("post-read: append test...");
	test_append();

	linef("headroom at end         %u KiB", headroom_kb());
	lab_vmu_flush();
	line("done. reboot to exit.");

	while (1)
		thd_sleep(1000);

	return 0;
}
