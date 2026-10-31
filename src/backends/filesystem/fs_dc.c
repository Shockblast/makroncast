#include "../../common/header/common.h"
#include "../../common/header/vmu.h"
#include "../hal_fs.h"
#include "vmu_icon.h"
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

/*
 * VMU slots (Dreamcast native: maple bus + vmufs + VMS container).
 *
 * Straight through vmufs (bypassing the fs layer: vmu_open()
 * transparently skips the VMS header and reports padded sizes, which
 * makes newlib fread/ftell unusable for exact reads). Validates the
 * container, then hands back the raw MKV1 payload in the caller buffer.
 */

#include "../../common/header/vmu.h"
#include <dc/fs_vmu.h>
#include <dc/maple.h>
#include <dc/vmufs.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

/* Comstedt CRC-16 (poly 0x1021), same algorithm as the file headers
   written by KOS vmu_pkg_build: validates the VMS container itself
   before we touch the MKV1 payload inside. */
static uint16_t
VMU_VmsCrc(const uint8_t *data, size_t len)
{
	uint16_t crc = 0;
	size_t i;
	int b;

	for (i = 0; i < len; i++)
	{
		crc ^= (uint16_t)(data[i] << 8);

		for (b = 0; b < 8; b++)
		{
			if (crc & 0x8000)
			{
				crc = (uint16_t)((crc << 1) ^ 0x1021);
			}
			else
			{
				crc <<= 1;
			}
		}
	}

	return crc;
}

static maple_device_t *
VMU_CardDev(int port, int unit, char *err, size_t errlen)
{
	maple_device_t *dev;

	if ((port < 0) || (port > 3) || (unit < 1) || (unit > 2))
	{
		Com_sprintf(err, errlen, "bad card %d/%d", port, unit);
		return NULL;
	}

	dev = maple_enum_dev(port, unit);

	if (!dev)
	{
		Com_sprintf(err, errlen, "no VMU in %c%d (vmu_info?)",
			'a' + port, unit);
		return NULL;
	}

	if (!(dev->info.functions & MAPLE_FUNC_MEMCARD))
	{
		Com_sprintf(err, errlen, "%c%d is not a memory card",
			'a' + port, unit);
		return NULL;
	}

	return dev;
}

/* slot names are short alphanumeric tags ("S0", "A05", "AUTO");
   the backend anchors them as MKQ2_<slot>. Anything else could
   escape the card directory, so it is rejected here. */
static int
VMU_SlotOk(const char *slot)
{
	size_t i, n;

	if (!slot)
	{
		return 0;
	}

	n = strlen(slot);

	if ((n < 2) || (n > 4))
	{
		return 0;
	}

	for (i = 0; i < n; i++)
	{
		char c = slot[i];

		if (!((c >= '0' && c <= '9') ||
			(c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
		{
			return 0;
		}
	}

	return 1;
}

int
IO_VMURead(int port, int unit, const char *gamedir, const char *slot,
	unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, size_t errlen)
{
	maple_device_t *dev;
	char name[16];
	void *raw = NULL;
	int rawlen = 0;
	uint8_t *file;
	uint16_t icons, eye, vcrc, calc;
	uint32_t dlen, hoff;

	(void)gamedir;

	if (!VMU_SlotOk(slot))
	{
		Com_sprintf(err, errlen, "bad VMU slot");
		return -1;
	}

	dev = VMU_CardDev(port, unit, err, errlen);

	if (!dev)
	{
		return -1;
	}

	Com_sprintf(name, sizeof(name), "MKQ2_%s", slot);

	if (vmufs_read(dev, name, &raw, &rawlen) != 0)
	{
		Com_sprintf(err, errlen, "can't read %s from %c%d", name,
			'a' + port, unit);
		return -1;
	}

	file = raw;

	if (rawlen < 128)
	{
		Com_sprintf(err, errlen, "file too small (%d)", rawlen);
		free(raw);
		return -1;
	}

	icons = (uint16_t)file[64] | ((uint16_t)file[65] << 8);
	eye = (uint16_t)file[68] | ((uint16_t)file[69] << 8);

	/* 1-frame zero-icon saves (pre-animation builds) still load. */
	if ((icons < 1) || (icons > VMU_ICON_FRAMES) ||
		(eye != VMUPKG_EC_NONE))
	{
		Com_sprintf(err, errlen, "unexpected package (icons %d eye %d)",
			icons, eye);
		free(raw);
		return -1;
	}

	vcrc = (uint16_t)file[70] | ((uint16_t)file[71] << 8);
	dlen = (uint32_t)file[72] | ((uint32_t)file[73] << 8) |
		((uint32_t)file[74] << 16) | ((uint32_t)file[75] << 24);
	hoff = 128 + (uint32_t)512 * icons;

	if ((dlen == 0) || (dlen > VMU_MAX_PAYLOAD) || (dlen > cap) ||
		(hoff + dlen > (uint32_t)rawlen))
	{
		Com_sprintf(err, errlen, "bad payload size %u", dlen);
		free(raw);
		return -1;
	}

	/* KOS computes the header CRC with its own field zeroed;
	   do the same before comparing */
	file[70] = 0;
	file[71] = 0;
	calc = VMU_VmsCrc(file, hoff + dlen);

	if (calc != vcrc)
	{
		Com_sprintf(err, errlen, "VMS CRC mismatch (card error?)");
		free(raw);
		return -1;
	}

	memcpy(buf, file + hoff, dlen);
	free(raw);

	*outlen = dlen;
	return 0;
}

int
IO_VMUWrite(int port, int unit, const char *gamedir, const char *slot,
	const unsigned char *buf, unsigned len, int *blocks,
	char *err, size_t errlen)
{
	maple_device_t *dev;
	char path[MAX_OSPATH];
	char desc[36];
	file_t fd;
	vmu_pkg_t pkg;
	unsigned written = 0;
	int need, free;

	(void)gamedir;

	if (!VMU_SlotOk(slot))
	{
		Com_sprintf(err, errlen, "bad VMU slot");
		return -1;
	}

	if (len == 0)
	{
		Com_sprintf(err, errlen, "nothing to write");
		return -1;
	}

	dev = VMU_CardDev(port, unit, err, errlen);

	if (!dev)
	{
		return -1;
	}

	need = ((128 + 512 * VMU_ICON_FRAMES) + (int)len + 511) / 512;
	free = vmufs_free_blocks(dev);

	if (free < need)
	{
		Com_sprintf(err, errlen, "need %d blocks, only %d free",
			need, free);
		return -1;
	}

	Com_sprintf(path, sizeof(path), "/vmu/%c%d/MKQ2_%s",
		'a' + port, unit, slot);
	fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);

	if (fd == FILEHND_INVALID)
	{
		Com_sprintf(err, errlen, "couldn't open %s", path);
		return -1;
	}

	memset(&pkg, 0, sizeof(pkg));
	/* BIOS listing: game title + human-readable slot purpose.
	   Filenames stay MKQ2_* (compat); only descs are cosmetic. */
	Q_strlcpy(pkg.desc_short, "Quake II", sizeof(pkg.desc_short));

	if ((strlen(slot) == 2) && (slot[0] == 'S') &&
		(slot[1] >= '0') && (slot[1] <= '9'))
	{
		Com_sprintf(desc, sizeof(desc), "Slot %c", slot[1]);
	}
	else if (!strcmp(slot, "AUTO"))
	{
		Com_sprintf(desc, sizeof(desc), "Auto checkpoint");
	}
	else if ((strlen(slot) == 3) && (slot[0] == 'A') &&
		(slot[1] >= '0') && (slot[1] <= '9') &&
		(slot[2] >= '0') && (slot[2] <= '9'))
	{
		int mid = (slot[1] - '0') * 10 + (slot[2] - '0');

		if ((mid >= 0) && (mid < VMU_MAP_COUNT))
		{
			Com_sprintf(desc, sizeof(desc), "Trail %s",
				vmu_map_names[mid]);
		}
		else
		{
			Com_sprintf(desc, sizeof(desc), "Trail %s", slot);
		}
	}
	else
	{
		Com_sprintf(desc, sizeof(desc), "MKV1 %s", slot);
	}

	Q_strlcpy(pkg.desc_long, desc, sizeof(pkg.desc_long));
	Q_strlcpy(pkg.app_id, "MAKRONCAST_Q2", sizeof(pkg.app_id));
	pkg.icon_cnt = VMU_ICON_FRAMES;
	pkg.icon_anim_speed = VMU_ICON_ANIM;
	pkg.eyecatch_type = VMUPKG_EC_NONE;
	pkg.data_len = len;
	pkg.data = (uint8_t *)buf;
	memcpy(pkg.icon_pal, vmu_icon_pal, sizeof(pkg.icon_pal));
	pkg.icon_data = (uint8_t *)vmu_icon_frames;

	if (fs_vmu_set_header(fd, &pkg) < 0)
	{
		Com_sprintf(err, errlen, "couldn't set VMS header");
		fs_close(fd);
		return -1;
	}

	while (written < len)
	{
		long n = (long)fs_write(fd, buf + written, len - written);

		if (n <= 0)
		{
			Com_sprintf(err, errlen, "write failed at %u/%u",
				written, len);
			fs_close(fd);
			return -1;
		}

		written += (unsigned)n;
	}

	fs_close(fd);

	if (blocks)
	{
		*blocks = need;
	}

	return 0;
}

/* Hotplug: KOS rescans the maple bus itself and fires attach/detach
   callbacks (attach runs in IRQ context, so it only sets a flag).
   The menu polls the flag per frame while open and re-probes on
   change: inserting a card with the browser open updates the list
   with no manual refresh. Hooking is lazy (first VMU call). */
static volatile int vmu_topo_dirty = 0;
static qboolean vmu_topo_hooked = false;

static void
VMU_TopologyEvent(maple_device_t *dev, void *ud)
{
	(void)dev;
	(void)ud;
	vmu_topo_dirty = 1;
}

static void
VMU_HookTopology(void)
{
	if (vmu_topo_hooked)
	{
		return;
	}

	vmu_topo_hooked = true;
	maple_attach_callback(MAPLE_FUNC_MEMCARD, VMU_TopologyEvent, NULL);
	maple_detach_callback(MAPLE_FUNC_MEMCARD, VMU_TopologyEvent, NULL);
}

/* Returns 1 once per topology change (clears the flag). Client polls
   this while a load/save menu is open. */
int
IO_VMUTopologyChanged(void)
{
	VMU_HookTopology();

	if (vmu_topo_dirty)
	{
		vmu_topo_dirty = 0;
		return 1;
	}

	return 0;
}

int
IO_VMUCardStatus(int port, int unit, int *freeblocks)
{
	maple_device_t *dev;
	int freeb;

	VMU_HookTopology();

	VMU_HookTopology();

	if ((port < 0) || (port > 3) || (unit < 1) || (unit > 2))
	{
		return IO_VMU_NODEV;
	}

	dev = maple_enum_dev(port, unit);

	if (!dev)
	{
		return IO_VMU_NODEV;
	}

	if (!(dev->info.functions & MAPLE_FUNC_MEMCARD))
	{
		return IO_VMU_NOTCARD;
	}

	freeb = vmufs_free_blocks(dev);

	if (freeb < 0)
	{
		return IO_VMU_FATERR;
	}

	if (freeblocks)
	{
		*freeblocks = freeb;
	}

	return IO_VMU_OK;
}

/* Delete one slot file. Quiet when missing (fs_unlink would spam
   KOS logs): the menu lists first, deletion never probes. Uses
   readdir instead of blind unlink + existence check in one pass. */
int
IO_VMUDelete(int port, int unit, const char *gamedir, const char *slot,
	char *err, size_t errlen)
{
	maple_device_t *dev;
	vmu_dir_t *dir = NULL;
	char path[MAX_OSPATH];
	int count = 0;
	int i, found = 0;

	(void)gamedir;
	(void)err;
	(void)errlen;

	if (!VMU_SlotOk(slot))
	{
		Com_sprintf(err, errlen, "bad VMU slot");
		return -1;
	}

	if ((port < 0) || (port > 3) || (unit < 1) || (unit > 2))
	{
		return -1;
	}

	dev = maple_enum_dev(port, unit);

	if (!dev || !(dev->info.functions & MAPLE_FUNC_MEMCARD))
	{
		Com_sprintf(err, errlen, "no memory card");
		return -1;
	}

	if (vmufs_readdir(dev, &dir, &count) != 0)
	{
		Com_sprintf(err, errlen, "can't list card");
		return -1;
	}

	for (i = 0; i < count; i++)
	{
		char want[16];

		Com_sprintf(want, sizeof(want), "MKQ2_%s", slot);

		if (!strncmp(dir[i].filename, want, VMU_FILENAME_SIZE))
		{
			found = 1;
			break;
		}
	}

	free(dir);

	if (!found)
	{
		return 0;
	}

	Com_sprintf(path, sizeof(path), "/vmu/%c%d/MKQ2_%s",
		'a' + port, unit, slot);
	fs_unlink(path);
	return 0;
}

/* Drop the whole per-map trail (new campaign). Lists the card
   once and deletes only what is there: no spam, no blind unlinks. */
int
IO_VMUWipeAutos(int port, int unit, const char *gamedir, char *err,
	size_t errlen)
{
	maple_device_t *dev;
	vmu_dir_t *dir = NULL;
	char path[MAX_OSPATH];
	int count = 0;
	int i;

	(void)gamedir;
	(void)err;
	(void)errlen;

	if ((port < 0) || (port > 3) || (unit < 1) || (unit > 2))
	{
		return -1;
	}

	dev = maple_enum_dev(port, unit);

	if (!dev || !(dev->info.functions & MAPLE_FUNC_MEMCARD))
	{
		return 0;
	}

	if (vmufs_readdir(dev, &dir, &count) != 0)
	{
		return -1;
	}

	for (i = 0; i < count; i++)
	{
		if (strncmp(dir[i].filename, "MKQ2_A", 6) != 0)
		{
			continue;
		}

		Com_sprintf(path, sizeof(path), "/vmu/%c%d/%s",
			'a' + port, unit, dir[i].filename);
		fs_unlink(path);
	}

	free(dir);
	return 0;
}

/* List MKQ2_* slot files (names only, single directory read). */
int
IO_VMUList(int port, int unit, const char *gamedir, char names[][16],
	int cap)
{
	maple_device_t *dev;
	vmu_dir_t *dir = NULL;
	int count = 0;
	int i, n = 0;

	(void)gamedir;

	if ((port < 0) || (port > 3) || (unit < 1) || (unit > 2) ||
		!names || (cap <= 0))
	{
		return -1;
	}

	dev = maple_enum_dev(port, unit);

	if (!dev || !(dev->info.functions & MAPLE_FUNC_MEMCARD))
	{
		return -1;
	}

	if (vmufs_readdir(dev, &dir, &count) != 0)
	{
		return -1;
	}

	for (i = 0; (i < count) && (n < cap); i++)
	{
		if (strncmp(dir[i].filename, "MKQ2_", 5) != 0)
		{
			continue;
		}

		Q_strlcpy(names[n], dir[i].filename, 16);
		n++;
	}

	free(dir);
	return n;
}
