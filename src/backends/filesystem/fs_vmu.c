/*
 * Makroncast - fs_vmu.c
 *
 * VMU save storage: VMS package build/parse, CRC, slot naming and
 * transport. Saves only; independent from the diagnostic subsystem.
 *
 * PC: one raw MKQ2U sidecar per slot under <gamedir>/save/<slot>/.
 * DC: VMS package through vmufs; the VMS CRC is computed with
 *     mkvl_crc16 (same algorithm as vmu_pkg_build/parse).
 *
 * The API is declared in filesystem.h (no separate fs_vmu.h header).
 * No Com_Printf inside this module: results/status are returned to
 * the caller (sv_savevmu.c), which prints the user-facing messages.
 */

#include "../../common/header/common.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FS_VMU_UNIT_FILE "MKQ2U"

const char *
FS_VMU_StatusName(int status)
{
	switch (status)
	{
		case FS_VMU_OK:
			return "OK";
		case FS_VMU_ERR_NO_CARD:
			return "no memory card";
		case FS_VMU_ERR_NO_SPACE:
			return "not enough free space";
		case FS_VMU_ERR_WRITE:
			return "write failed";
		case FS_VMU_ERR_READ:
			return "read failed";
		case FS_VMU_ERR_BAD_SAVE:
			return "bad save";
		case FS_VMU_ERR_OPEN:
			return "open failed";
		case FS_VMU_ERR_NO_MEM:
			return "out of memory";
		case FS_VMU_ERR_BAD_SLOT:
			return "bad slot";
		case FS_VMU_ERR_RESERVED:
			return "reserved slot";
		case FS_VMU_ERR_LIST:
			return "list failed";
		case FS_VMU_ERR_INVALID:
			return "invalid argument";
		default:
			return "unknown error";
	}
}

int
FS_VMU_SlotSafe(const char *slot)
{
	size_t i, n;

	if (!slot || !slot[0])
	{
		return 0;
	}

	n = strlen(slot);
	if ((n == 0) || (n > FS_VMU_NAME_MAX))
	{
		return 0;
	}

	for (i = 0; i < n; i++)
	{
		char c = slot[i];
		int ok = (c >= 'A' && c <= 'Z') ||
			(c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || (c == '_');

		if (!ok)
		{
			return 0;
		}
	}

	if (strstr(slot, ".."))
	{
		return 0;
	}

	return 1;
}

/* Reserved VMU file names (compared case-insensitively: the DC side
   uppercases every slot, so "auto"/"sys" collide with AUTO/SYS even
   though FS_VMU_SlotSafe allows lowercase). Manual saves may never
   take these: AUTO is the rolling checkpoint, SYS/MKQ2_SYS the
   finished flag. */
int
FS_VMU_SlotReserved(const char *slot)
{
	if (!slot || !slot[0])
	{
		return 1;
	}

	if (!Q_stricmp(slot, FS_VMU_AUTO_SLOT) ||
		!Q_stricmp(slot, "SYS") ||
		!Q_stricmp(slot, FS_VMU_SYS_FILE))
	{
		return 1;
	}

	return 0;
}

#ifdef PLATFORM_DC

#include <dc/maple.h>
#include <dc/vmufs.h>

#define FS_VMU_DC_AUTO "AUTO"
#define FS_VMU_DC_SYS "MKQ2_SYS"

static maple_device_t *
FS_VMU_Device(void)
{
	cvar_t *port;
	int p, u;

	port = Cvar_Get("vmu_port", "a1", CVAR_ARCHIVE);

	if (!port || strlen(port->string) < 2)
	{
		return NULL;
	}

	p = (port->string[0] | 32) - 'a';
	u = port->string[1] - '0';

	if ((p < 0) || (p > 3) || (u < 0) || (u > 5))
	{
		return NULL;
	}

	return maple_enum_dev(p, u);
}

static void
FS_VMU_DCName(char *out, size_t outlen, const char *slot)
{
	size_t i;

	/* The slot already comes validated (charset + 12 max): uppercase only. */
	if (!strcmp(slot, FS_VMU_AUTO_SLOT))
	{
		Q_strlcpy(out, FS_VMU_DC_AUTO, outlen);
	}
	else if (!strcmp(slot, "SYS"))
	{
		Q_strlcpy(out, FS_VMU_DC_SYS, outlen);
	}
	else
	{
		Q_strlcpy(out, slot, outlen);
	}

	for (i = 0; out[i]; i++)
	{
		if ((out[i] >= 'a') && (out[i] <= 'z'))
		{
			out[i] -= 32;
		}
	}
}

/* Blocks already held by this file on the card (0 = missing/unreadable).
   Overwriting reuses them, so the free-space check must count them. */
static int
FS_VMU_ExistingBlocks(maple_device_t *dev, const char *name)
{
	vmu_dir_t *dirs = NULL;
	int ndirs = 0;
	int i;
	int blocks = 0;
	char fn[VMU_FILENAME_SIZE + 1];

	if (vmufs_readdir(dev, &dirs, &ndirs) < 0)
	{
		return 0;
	}

	for (i = 0; i < ndirs; i++)
	{
		if (dirs[i].filetype == 0x00)
		{
			continue;
		}

		memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
		fn[VMU_FILENAME_SIZE] = '\0';

		if (!strcmp(fn, name))
		{
			blocks = (int)dirs[i].filesize;
			break;
		}
	}

	free(dirs);
	return blocks;
}

/* Validates a raw VMS file (128 B header + icons + payload, CRC with the
   field zeroed) and slides the payload to the base. Shared by the
   single-slot read and the directory listing. */
static int
FS_VMU_StripVMS(uint8_t *file, int fsize, size_t *paylen)
{
	uint16_t want, save, got;
	uint32_t dlen;
	size_t hdr, total;
	uint32_t icons;

	if (!file || (fsize < 128))
	{
		return -1;
	}

	icons = (uint32_t)file[64] | ((uint32_t)file[65] << 8);
	if (icons > 4)
	{
		return -1;
	}

	hdr = 128 + (size_t)icons * 512;

	dlen = (uint32_t)file[72] | ((uint32_t)file[73] << 8) |
		((uint32_t)file[74] << 16) | ((uint32_t)file[75] << 24);
	total = hdr + dlen;

	if ((total > (size_t)fsize) || (file[68] != 0))
	{
		return -1;
	}

	want = (uint16_t)file[70] | ((uint16_t)file[71] << 8);
	save = want;
	file[70] = 0;
	file[71] = 0;
	got = mkvl_crc16(file, total);
	file[70] = (uint8_t)(save & 0xFF);
	file[71] = (uint8_t)((save >> 8) & 0xFF);

	if (got != want)
	{
		return -1;
	}

	if (hdr != 0)
	{
		memmove(file, file + hdr, (size_t)dlen);
	}

	*paylen = (size_t)dlen;
	return 0;
}

int
FS_VMU_WriteFile(const char *slot, const char *label,
		const uint8_t *data, size_t len, fs_vmu_result_t *res)
{
	char name[16];
	char dlong[32];
	char tmp[64];
	maple_device_t *dev;
	uint8_t *packed;
	size_t need, padded, sn;
	uint16_t crc;
	int wr;
	int free_blocks;

	if (res)
	{
		memset(res, 0, sizeof(*res));
		res->status = FS_VMU_ERR_INVALID;
	}
	if (!slot || !slot[0] || !data || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	FS_VMU_DCName(name, sizeof(name), slot);

	if (res)
	{
		Q_strlcpy(res->path, name, sizeof(res->path));
	}

	dev = FS_VMU_Device();
	if (!dev)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_NO_CARD;
		}
		return FS_VMU_ERR_NO_CARD;
	}

	/* icon_cnt = 0 (placeholder; art lives in a separate file) */
	need = 128 + len;
	packed = Z_TagMalloc(need, TAG_SAVEGAME);
	if (!packed)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_NO_MEM;
		}
		return FS_VMU_ERR_NO_MEM;
	}

	/* Per-slot BIOS descriptions (space-padded, no NUL: the slot always
	   fits at the front, the map may truncate). */
	Mem_Zero(packed, need);
	memset(packed, ' ', 5);
	memcpy(packed, "Q2 ", 3);
	sn = strlen(slot);
	if (sn > 12)
	{
		sn = 12;
	}
	memcpy(packed + 3, slot, sn);

	memset(dlong, ' ', sizeof(dlong));
	Q_strlcpy(tmp, "Quake2 ", sizeof(tmp));
	Q_strlcat(tmp, slot, sizeof(tmp));
	Q_strlcat(tmp, " ", sizeof(tmp));
	if (label)
	{
		Q_strlcat(tmp, label, sizeof(tmp));
	}
	sn = strlen(tmp);
	if (sn > sizeof(dlong))
	{
		sn = sizeof(dlong);
	}
	memcpy(dlong, tmp, sn);
	memcpy(packed + 16, dlong, 32);
	memset(packed + 48, 0, 16);
	memcpy(packed + 48, "MAKRONCAST_Q2", 13);
	packed[64] = 0;	/* icon_cnt */
	packed[65] = 0;
	packed[66] = 1;	/* anim speed */
	packed[67] = 0;
	packed[68] = 0;	/* EC_NONE */
	packed[69] = 0;
	/* crc at 70..71 computed below */
	packed[72] = (uint8_t)(len & 0xFF);
	packed[73] = (uint8_t)((len >> 8) & 0xFF);
	packed[74] = (uint8_t)((len >> 16) & 0xFF);
	packed[75] = (uint8_t)((len >> 24) & 0xFF);
	memcpy(packed + 128, data, len);

	crc = mkvl_crc16(packed, need);
	packed[70] = (uint8_t)(crc & 0xFF);
	packed[71] = (uint8_t)((crc >> 8) & 0xFF);

	padded = (need + 511) / 512;
	if (res)
	{
		res->blocks = padded;
	}

	/* Overwriting reuses the file's own blocks: without this a nearly
	   full card refuses to re-save the same slot. */
	free_blocks = vmufs_free_blocks(dev);
	if (free_blocks + FS_VMU_ExistingBlocks(dev, name) < (int)padded)
	{
		Z_Free(packed);
		if (res)
		{
			res->status = FS_VMU_ERR_NO_SPACE;
		}
		return FS_VMU_ERR_NO_SPACE;
	}

	wr = vmufs_write(dev, name, packed, (int)need, VMUFS_OVERWRITE);
	if (wr == -7)
	{
		Z_Free(packed);
		if (res)
		{
			res->status = FS_VMU_ERR_NO_SPACE;
		}
		return FS_VMU_ERR_NO_SPACE;
	}
	if (wr < 0)
	{
		Z_Free(packed);
		if (res)
		{
			res->status = FS_VMU_ERR_WRITE;
		}
		return FS_VMU_ERR_WRITE;
	}

	Z_Free(packed);
	if (res)
	{
		res->status = FS_VMU_OK;
	}
	return FS_VMU_OK;
}

int
FS_VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char name[16];
	maple_device_t *dev;
	uint8_t *file = NULL;
	int fsize = 0;
	size_t paylen = 0;
	int rc;

	if (out)
	{
		*out = NULL;
	}
	if (outlen)
	{
		*outlen = 0;
	}
	if (!slot || !slot[0] || !out || !outlen || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	dev = FS_VMU_Device();
	if (!dev)
	{
		return FS_VMU_ERR_NO_CARD;
	}

	FS_VMU_DCName(name, sizeof(name), slot);
	rc = vmufs_read(dev, name, (void **)&file, &fsize);
	if (rc < 0)
	{
		if (file)
		{
			free(file);
		}
		return FS_VMU_ERR_READ;
	}

	if (FS_VMU_StripVMS(file, fsize, &paylen) != 0)
	{
		free(file);
		return FS_VMU_ERR_BAD_SAVE;
	}

	*out = file;	/* payload first; caller frees with FS_VMU_Free() */
	*outlen = paylen;
	return FS_VMU_OK;
}

int
FS_VMU_List(fs_vmu_list_cb_t cb, void *user, fs_vmu_list_info_t *info)
{
	maple_device_t *dev;
	vmu_dir_t *dirs = NULL;
	int ndirs = 0;
	int i;
	char fn[VMU_FILENAME_SIZE + 1];

	if (!info)
	{
		return FS_VMU_ERR_INVALID;
	}
	memset(info, 0, sizeof(*info));
	info->free_blocks = -1;
	info->status = FS_VMU_ERR_NO_CARD;

	dev = FS_VMU_Device();
	if (!dev)
	{
		return FS_VMU_ERR_NO_CARD;
	}

	if (vmufs_readdir(dev, &dirs, &ndirs) < 0)
	{
		info->status = FS_VMU_ERR_LIST;
		return FS_VMU_ERR_LIST;
	}

	info->files = ndirs;
	info->free_blocks = vmufs_free_blocks(dev);
	info->status = FS_VMU_OK;

	for (i = 0; i < ndirs; i++)
	{
		fs_vmu_entry_t e;
		uint8_t *file = NULL;
		int fsize = 0;
		size_t flen = 0;
		int read_rc;

		if (dirs[i].filetype == 0x00)
		{
			continue;
		}

		memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
		fn[VMU_FILENAME_SIZE] = '\0';
		memset(&e, 0, sizeof(e));
		e.name = fn;
		e.blocks = (int)dirs[i].filesize;

		read_rc = vmufs_read_dirent(dev, &dirs[i], (void **)&file, &fsize);
		if (read_rc < 0)
		{
			if (file)
			{
				free(file);
			}
			e.status = FS_VMU_ERR_READ;
			if (cb)
			{
				cb(user, &e);
			}
			continue;
		}

		if (FS_VMU_StripVMS(file, fsize, &flen) != 0)
		{
			free(file);
			e.status = FS_VMU_ERR_BAD_SAVE;
			if (cb)
			{
				cb(user, &e);
			}
			continue;
		}

		e.status = FS_VMU_OK;
		e.data = file;
		e.len = flen;
		if (cb)
		{
			cb(user, &e);
		}
		free(file);
	}

	free(dirs);
	return FS_VMU_OK;
}

#else /* !PLATFORM_DC: PC sidecar under <gamedir>/save/<slot>/MKQ2U */

#include <dirent.h>

static void
FS_VMU_SlotPath(char *out, size_t outlen, const char *slot)
{
	Com_sprintf(out, outlen, "%s/save/%s/%s", FS_Gamedir(), slot,
		FS_VMU_UNIT_FILE);
}

int
FS_VMU_WriteFile(const char *slot, const char *label,
		const uint8_t *data, size_t len, fs_vmu_result_t *res)
{
	char path[MAX_OSPATH];
	FILE *f;

	(void)label;
	if (res)
	{
		memset(res, 0, sizeof(*res));
		res->status = FS_VMU_ERR_INVALID;
	}
	if (!slot || !slot[0] || !data || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	FS_VMU_SlotPath(path, sizeof(path), slot);
	if (res)
	{
		Q_strlcpy(res->path, path, sizeof(res->path));
		res->blocks = (128 + 512 + len + 511) / 512;
	}

	FS_CreatePath(path);
	f = Q_fopen(path, "wb");
	if (!f)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_OPEN;
			res->err = errno;
		}
		return FS_VMU_ERR_OPEN;
	}

	if (fwrite(data, 1, len, f) != len)
	{
		if (res)
		{
			res->status = FS_VMU_ERR_WRITE;
			res->err = errno;
		}
		fclose(f);
		return FS_VMU_ERR_WRITE;
	}

	fclose(f);
	if (res)
	{
		res->status = FS_VMU_OK;
	}
	return FS_VMU_OK;
}

int
FS_VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char path[MAX_OSPATH];
	FILE *f;
	long len;
	uint8_t *buf;

	if (out)
	{
		*out = NULL;
	}
	if (outlen)
	{
		*outlen = 0;
	}
	if (!slot || !slot[0] || !out || !outlen || !FS_VMU_SlotSafe(slot))
	{
		return FS_VMU_ERR_BAD_SLOT;
	}

	FS_VMU_SlotPath(path, sizeof(path), slot);
	f = Q_fopen(path, "rb");
	if (!f)
	{
		return FS_VMU_ERR_READ;
	}

	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);

	if ((len <= 0) || (len > 65536))
	{
		fclose(f);
		return FS_VMU_ERR_BAD_SAVE;
	}

	buf = Z_TagMalloc(len, TAG_SAVEGAME);
	if (!buf)
	{
		fclose(f);
		return FS_VMU_ERR_NO_MEM;
	}

	if (fread(buf, 1, len, f) != (size_t)len)
	{
		Z_Free(buf);
		fclose(f);
		return FS_VMU_ERR_READ;
	}

	fclose(f);
	*out = buf;
	*outlen = (size_t)len;
	return FS_VMU_OK;
}

int
FS_VMU_List(fs_vmu_list_cb_t cb, void *user, fs_vmu_list_info_t *info)
{
	char dirpath[MAX_OSPATH];
	DIR *d;
	struct dirent *e;

	if (!info)
	{
		return FS_VMU_ERR_INVALID;
	}
	memset(info, 0, sizeof(*info));
	info->free_blocks = -1;
	info->status = FS_VMU_ERR_LIST;

	Com_sprintf(dirpath, sizeof(dirpath), "%s/save", FS_Gamedir());
	d = opendir(dirpath);
	if (!d)
	{
		return FS_VMU_ERR_LIST;
	}

	info->status = FS_VMU_OK;
	while ((e = readdir(d)) != NULL)
	{
		fs_vmu_entry_t ent;
		uint8_t *file = NULL;
		size_t flen = 0;
		int rc;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
		{
			continue;
		}

		rc = FS_VMU_ReadFile(e->d_name, &file, &flen);
		if (rc != FS_VMU_OK)
		{
			continue;
		}

		memset(&ent, 0, sizeof(ent));
		ent.status = FS_VMU_OK;
		ent.name = e->d_name;
		ent.data = file;
		ent.len = flen;
		ent.blocks = (int)((128 + 512 + flen + 511) / 512);
		info->files++;
		if (cb)
		{
			cb(user, &ent);
		}
		FS_VMU_Free(file);
	}

	closedir(d);
	return FS_VMU_OK;
}

#endif /* PLATFORM_DC */

void
FS_VMU_Free(void *data)
{
	if (!data)
	{
		return;
	}
#ifdef PLATFORM_DC
	free(data);
#else
	Z_Free(data);
#endif
}
