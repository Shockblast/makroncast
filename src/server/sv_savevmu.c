/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: server-side transport (stash + commands).
 *
 * The format (MKVL/MKLU) plus build/apply live in game + common codec;
 * here only: unit stash in zone, files (PC: sidecar in save/<slot>/;
 * DC: VMS package via vmufs) and commands.
 * Without VMU/blocks/errors: message, never crash. Nothing is fatal.
 */

#include "header/server.h"

/* File names (PC: save/<slot>/MKQ2U; DC: UPPERCASE slot,
   12 max, no prefix to save the budget). */
#define VMU_UNIT_FILE "MKQ2U"
#define VMU_AUTO_SLOT "AUTO"
#define VMU_SYS_FILE "MKQ2_SYS"
#define VMU_DC_AUTO "AUTO"
#define VMU_DC_SYS "MKQ2_SYS"
#define VMU_DC_NAME_MAX 12

/* Manual slots shown in the menus (SLOT0..SLOT7): 8 x worst unit
   (20 blocks) + AUTO (20) = 180 of 200 blocks. "refresh list"
   reports the real free count, so a fuller card simply fails
   with a message. */
#define VMU_MENU_SLOTS 8

/* Unit stash: per-map payloads in zone (cap 8, evict-oldest). */
typedef struct
{
	int nmaps;
	uint8_t map_ids[MKLU_MAX_MAPS];
	uint8_t *pay[MKLU_MAX_MAPS];
	uint16_t lens[MKLU_MAX_MAPS];
	int skill;
	int serverflags;
} vmu_stash_t;

static vmu_stash_t vmu_stash;
static uint8_t *vmu_pending = NULL;	/* payload curmap pendiente */
static size_t vmu_pending_len = 0;
static int vmu_pending_world = 1;	/* 0 = full, 1 = world-only */

/* Shared serialization scratch (was 3x unit + tmp + cur = 225 KiB BSS):
   unit is filled by VMU_BuildUnit and consumed synchronously by the
   caller (console save/selftest, post-spawn AUTO refresh) on the
   single server thread, never nested; the payload scratch is copied
   into the zone stash before returning. One copy of each suffices. */
static uint8_t vmu_unit[MKLU_MAX_MAPS * MKVL_MAX_PAYLOAD + 512];
static uint8_t vmu_scratch[MKVL_MAX_PAYLOAD * 2];	/* tmp (stash) + cur (build) */

/* ------------------------------------------------------------------ */
/* stash                                                               */
/* ------------------------------------------------------------------ */

void
SV_VMU_StashWipe(void)
{
	int i;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		if (vmu_stash.pay[i])
		{
			Z_Free(vmu_stash.pay[i]);
			vmu_stash.pay[i] = NULL;
		}
	}

	Mem_Zero(&vmu_stash, sizeof(vmu_stash));
}

static int
VMU_StashFind(uint8_t map_id)
{
	int i;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		if (vmu_stash.map_ids[i] == map_id)
		{
			return i;
		}
	}

	return -1;
}

/* Stashes the current map (transitions and savevmu). */
static qboolean
VMU_StashCurrent(void)
{
	size_t len;
	int id, idx;

	if (!VMU_SpawnReady())
	{
		return false;
	}

	id = mkvl_map_id(sv.name);

	if (id < 0)
	{
		return false;
	}

	len = G_BuildVMUSave(vmu_scratch, sizeof(vmu_scratch));

	if (len == 0)
	{
		return false;
	}

	idx = VMU_StashFind((uint8_t)id);

	if (idx < 0)
	{
		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			/* evict-oldest: the real max unit is 7 */
			Z_Free(vmu_stash.pay[0]);
			memmove(&vmu_stash.pay[0], &vmu_stash.pay[1],
				sizeof(vmu_stash.pay[0]) * (MKLU_MAX_MAPS - 1));
			memmove(&vmu_stash.map_ids[0], &vmu_stash.map_ids[1],
				MKLU_MAX_MAPS - 1);
			memmove(&vmu_stash.lens[0], &vmu_stash.lens[1],
				sizeof(vmu_stash.lens[0]) * (MKLU_MAX_MAPS - 1));
			vmu_stash.nmaps = MKLU_MAX_MAPS - 1;
		}

		idx = vmu_stash.nmaps++;
		vmu_stash.pay[idx] = NULL;
	}

	if (vmu_stash.pay[idx])
	{
		Z_Free(vmu_stash.pay[idx]);
	}

	vmu_stash.pay[idx] = Z_TagMalloc(len, TAG_SAVEGAME);

	if (!vmu_stash.pay[idx])
	{
		return false;
	}

	memcpy(vmu_stash.pay[idx], vmu_scratch, len);
	vmu_stash.map_ids[idx] = (uint8_t)id;
	vmu_stash.lens[idx] = (uint16_t)len;
	vmu_stash.skill = (int)Cvar_VariableValue("skill");
	vmu_stash.serverflags = G_VMU_ServerFlags() & 0xFF;

	return true;
}

static const uint8_t *
VMU_StashGet(uint8_t map_id, size_t *len)
{
	int idx = VMU_StashFind(map_id);

	if (idx < 0)
	{
		return NULL;
	}

	if (len)
	{
		*len = vmu_stash.lens[idx];
	}

	return vmu_stash.pay[idx];
}

/* ------------------------------------------------------------------ */
/* files (PC sidecar; DC VMS package)                               */
/* ------------------------------------------------------------------ */

#ifndef PLATFORM_DREAMCAST
static void
VMU_SlotPath(char *out, size_t outlen, const char *slot)
{
	Com_sprintf(out, outlen, "%s/save/%s/%s", FS_Gamedir(), slot,
		VMU_UNIT_FILE);
}
#endif

static qboolean
VMU_SlotSafe(const char *slot)
{
	size_t i, n;

	if (!slot || !slot[0])
	{
		return false;
	}

	/* Single rule for PC and DC: the name must also work
	   as a VMU file (12 UPPERCASE, no padding). */
	n = strlen(slot);

	if ((n == 0) || (n > VMU_DC_NAME_MAX))
	{
		return false;
	}

	for (i = 0; i < n; i++)
	{
		char c = slot[i];
		int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
			(c >= '0' && c <= '9') || (c == '_');

		if (!ok)
		{
			return false;
		}
	}

	if (strstr(slot, ".."))
	{
		return false;
	}

	return true;
}

/* Reserved VMU file names (compared case-insensitively: the DC side
   uppercases every slot, so "auto"/"sys" collide with AUTO/SYS even
   though VMU_SlotSafe allows lowercase). Manual saves may never take
   these: AUTO is the rolling checkpoint, SYS/MKQ2_SYS the finished
   flag. */
static qboolean
VMU_SlotReserved(const char *slot)
{
	if (!slot || !slot[0])
	{
		return true;
	}

	if (!Q_stricmp(slot, VMU_AUTO_SLOT) ||
		!Q_stricmp(slot, "SYS") ||
		!Q_stricmp(slot, VMU_SYS_FILE))
	{
		return true;
	}

	return false;
}

/* One-line summary of a unit payload for the refresh listing
   (never fatal: prints what it can, tags the rest). */
static void
VMU_Describe(const char *tag, const uint8_t *data, size_t len, int blocks)
{
	mkvl_unit_t u;

	if ((len == 9) && !memcmp(data, "MKQ2_SYS", 8))
	{
		Com_Printf("  %s (%d blocks): campaign finished flag\n",
			tag, blocks);
		return;
	}

	Mem_Zero(&u, sizeof(u));

	if ((mkvl_unit_parse(data, len, &u) != 0) || (u.curmap >= u.nmaps))
	{
		Com_Printf("  %s (%d blocks): not a Quake II save\n",
			tag, blocks);
		return;
	}

	if (u.map_ids[u.curmap] >= (uint8_t)mkvl_map_count)
	{
		Com_Printf("  %s (%d blocks): unknown map id\n", tag, blocks);
		return;
	}

	Com_Printf("  %s (%d blocks): skill %d maps %d cur %s\n", tag,
		blocks, u.skill, u.nmaps,
		mkvl_map_names[u.map_ids[u.curmap]]);
}

#ifdef PLATFORM_DREAMCAST
/* DC transport: VMS package via vmufs (same semantics as the
   lab simulator: 128 B header + icons + payload, CRC with the
   field zeroed, exact data_len). */
#include <dc/maple.h>
#include <dc/vmufs.h>

static maple_device_t *
VMU_Device(void)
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
VMU_DCName(char *out, size_t outlen, const char *slot)
{
	size_t i;

	/* The slot already comes validated (charset + 12 max): uppercase only. */
	if (!strcmp(slot, VMU_AUTO_SLOT))
	{
		Q_strlcpy(out, VMU_DC_AUTO, outlen);
	}
	else if (!strcmp(slot, "SYS"))
	{
		Q_strlcpy(out, VMU_DC_SYS, outlen);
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
VMU_ExistingBlocks(maple_device_t *dev, const char *name)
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

static qboolean
VMU_WriteFile(const char *slot, const uint8_t *data, size_t len)
{
	char name[16];
	maple_device_t *dev;
	uint8_t *packed;
	size_t need, padded;
	uint16_t crc;
	char dlong[32];
	char tmp[64];
	size_t sn;
	int wr;

	dev = VMU_Device();

	if (!dev)
	{
		Com_Printf("VMU: no memory card.\n");
		return false;
	}

	VMU_DCName(name, sizeof(name), slot);

	/* icon_cnt = 0 (placeholder; art lives in a separate file) */
	need = 128 + len;
	packed = Z_TagMalloc(need, TAG_SAVEGAME);

	if (!packed)
	{
		return false;
	}

	/* Per-slot BIOS descriptions (space-padded, no NUL: the slot
	   always fits at the front, the map may truncate). Shared
	   before: every file said the same and the BIOS couldn't tell
	   saves apart. */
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
	Q_strlcat(tmp, sv.name, sizeof(tmp));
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

	/* Overwriting reuses the file's own blocks: without this a nearly
	   full card refuses to re-save the same slot. (KOS itself also
	   counts them in the overwrite branch; this is the early message
	   before touching the card.) */
	if (vmufs_free_blocks(dev) + VMU_ExistingBlocks(dev, name) < (int)padded)
	{
		Com_Printf("VMU: need %d blocks, not enough free.\n",
			(int)padded);
		Z_Free(packed);
		return false;
	}

	wr = vmufs_write(dev, name, packed, (int)need,
		VMUFS_OVERWRITE);

	if (wr == -7)
	{
		Com_Printf("VMU: need %d blocks, not enough free.\n",
			(int)padded);
		Z_Free(packed);
		return false;
	}

	if (wr < 0)
	{
		Com_Printf("VMU: write failed.\n");
		Z_Free(packed);
		return false;
	}

	Z_Free(packed);
	Com_Printf("VMU: wrote %s (%d blocks).\n", name, (int)padded);
	return true;
}

/* Validates a raw VMS file (128 B header + icons + payload, CRC
   with the field zeroed) and slides the payload to the base.
   Shared by the single-slot read and vmu_dir. */
static int
VMU_StripVMS(uint8_t *file, int fsize, size_t *paylen)
{
	uint16_t want, save, got;
	uint32_t dlen;
	size_t hdr, total;

	/* validates like vmu_pkg_parse: total = hdr + data_len,
	   hdr = 128 + 512*icon_cnt (icon_cnt at 64..65, LE) */
	if (!file || (fsize < 128))
	{
		return -1;
	}

	{
		uint32_t icons = (uint32_t)file[64] |
			((uint32_t)file[65] << 8);

		if (icons > 4)
		{
			return -1;
		}

		hdr = 128 + (size_t)icons * 512;
	}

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

static int
VMU_ReadFileExact(const char *name, uint8_t **out, size_t *outlen)
{
	maple_device_t *dev;
	uint8_t *file = NULL;
	int fsize = 0;
	size_t paylen = 0;

	dev = VMU_Device();

	if (!dev)
	{
		return -1;
	}

	if (vmufs_read(dev, name, (void **)&file, &fsize) < 0)
	{
		return -1;
	}

	if (VMU_StripVMS(file, fsize, &paylen) != 0)
	{
		free(file);
		return -1;
	}

	*out = file;	/* payload first; the caller frees with
			   free() (KOS heap). memmove keeps the base. */
	*outlen = paylen;
	return 0;
}

static int
VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char name[16];

	VMU_DCName(name, sizeof(name), slot);
	return VMU_ReadFileExact(name, out, outlen);
}

/* Lists the card contents ("refresh list" menu button): per-file
   unit summary plus free blocks, so a slot with room can be picked. */
static void
VMU_DirFiles(void)
{
	maple_device_t *dev;
	vmu_dir_t *dirs = NULL;
	int ndirs = 0;
	int i;
	char fn[VMU_FILENAME_SIZE + 1];

	dev = VMU_Device();

	if (!dev)
	{
		Com_Printf("VMU: no memory card.\n");
		return;
	}

	if (vmufs_readdir(dev, &dirs, &ndirs) < 0)
	{
		Com_Printf("VMU: can't read directory.\n");
		return;
	}

	Com_Printf("VMU card %s: %d file(s), %d blocks free.\n",
		Cvar_VariableString("vmu_port"), ndirs,
		vmufs_free_blocks(dev));

	for (i = 0; i < ndirs; i++)
	{
		uint8_t *file = NULL;
		int fsize = 0;
		size_t flen = 0;

		if (dirs[i].filetype == 0x00)
		{
			continue;
		}

		memcpy(fn, dirs[i].filename, VMU_FILENAME_SIZE);
		fn[VMU_FILENAME_SIZE] = '\0';

		/* read_dirent reuses the dir entry: no per-file rescan. */
		if ((vmufs_read_dirent(dev, &dirs[i], (void **)&file,
			&fsize) < 0) || (VMU_StripVMS(file, fsize, &flen) != 0))
		{
			Com_Printf("  %s (%d blocks): can't read\n", fn,
				(int)dirs[i].filesize);

			if (file)
			{
				free(file);
			}

			continue;
		}

		VMU_Describe(fn, file, flen, (int)dirs[i].filesize);
		free(file);
	}

	free(dirs);
	Com_Printf("Use: vmu_check <slot> for details.\n");
}

#else /* PC: sidecar en el gamedir */

#include <dirent.h>

static qboolean
VMU_WriteFile(const char *slot, const uint8_t *data, size_t len)
{
	char path[MAX_OSPATH];
	FILE *f;

	VMU_SlotPath(path, sizeof(path), slot);
	FS_CreatePath(path);
	f = Q_fopen(path, "wb");

	if (!f)
	{
		Com_Printf("Couldn't write %s\n", path);
		return false;
	}

	if (fwrite(data, 1, len, f) != len)
	{
		Com_Printf("Couldn't write %s\n", path);
		fclose(f);
		return false;
	}

	fclose(f);
	Com_Printf("Wrote %s (%d blocks).\n", path,
		(int)((128 + 512 + len + 511) / 512));
	return true;
}

static int
VMU_ReadFile(const char *slot, uint8_t **out, size_t *outlen)
{
	char path[MAX_OSPATH];
	FILE *f;
	long len;
	uint8_t *buf;

	VMU_SlotPath(path, sizeof(path), slot);
	f = Q_fopen(path, "rb");

	if (!f)
	{
		return -1;
	}

	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);

	if ((len <= 0) || (len > 65536))
	{
		fclose(f);
		return -1;
	}

	buf = Z_TagMalloc(len, TAG_SAVEGAME);

	if (!buf)
	{
		fclose(f);
		return -1;
	}

	if (fread(buf, 1, len, f) != (size_t)len)
	{
		Z_Free(buf);
		fclose(f);
		return -1;
	}

	fclose(f);
	*out = buf;
	*outlen = (size_t)len;
	return 0;
}

/* PC side of the refresh: per-slot unit summary, so an occupied
   slot can be told apart from a free one. */
static void
VMU_DirFiles(void)
{
	char dirpath[MAX_OSPATH];
	DIR *d;
	struct dirent *e;

	Com_sprintf(dirpath, sizeof(dirpath), "%s/save", FS_Gamedir());
	d = opendir(dirpath);

	if (!d)
	{
		Com_Printf("VMU: no saves yet.\n");
		return;
	}

	while ((e = readdir(d)) != NULL)
	{
		uint8_t *file = NULL;
		size_t flen = 0;

		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
		{
			continue;
		}

		if (VMU_ReadFile(e->d_name, &file, &flen) != 0)
		{
			continue;
		}

		VMU_Describe(e->d_name, file, flen,
			(int)((128 + 512 + flen + 511) / 512));

		if (file)
		{
			Z_Free(file);
		}
	}

	closedir(d);
	Com_Printf("Use: vmu_check <slot> for details.\n");
}

#endif /* PLATFORM_DREAMCAST */

/* ------------------------------------------------------------------ */
/* unit: stash + current map                                         */
/* ------------------------------------------------------------------ */

static size_t
VMU_BuildUnit(uint8_t *out, size_t cap, int *curmap_out)
{
	mkvl_unit_t u;
	size_t curlen;
	int id, idx, i;

	Mem_Zero(&u, sizeof(u));

	if (!VMU_SpawnReady() || (maxclients->value != 1) ||
		Cvar_VariableValue("deathmatch"))
	{
		return 0;
	}

	id = mkvl_map_id(sv.name);

	if (id < 0)
	{
		Com_Printf("VMU: unknown map %s.\n", sv.name);
		return 0;
	}

	curlen = G_BuildVMUSave(vmu_scratch, sizeof(vmu_scratch));

	if (curlen == 0)
	{
		Com_DPrintf("VMU: can't build save (dead? new map?).\n");
		return 0;
	}

	/* the stash already holds the current map if a transition happened;
	   here the live state rules */
	idx = VMU_StashFind((uint8_t)id);

	if (idx < 0)
	{
		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			Com_Printf("VMU: unit full.\n");
			return 0;
		}

		idx = vmu_stash.nmaps++;
		vmu_stash.pay[idx] = NULL;
	}

	if (vmu_stash.pay[idx])
	{
		Z_Free(vmu_stash.pay[idx]);
	}

	vmu_stash.pay[idx] = Z_TagMalloc(curlen, TAG_SAVEGAME);

	if (!vmu_stash.pay[idx])
	{
		return 0;
	}

	memcpy(vmu_stash.pay[idx], vmu_scratch, curlen);
	vmu_stash.map_ids[idx] = (uint8_t)id;
	vmu_stash.lens[idx] = (uint16_t)curlen;
	vmu_stash.skill = (int)Cvar_VariableValue("skill");
	vmu_stash.serverflags = G_VMU_ServerFlags() & 0xFF;

	u.skill = (uint8_t)vmu_stash.skill;
	u.serverflags = (uint8_t)vmu_stash.serverflags;
	u.nmaps = (uint8_t)vmu_stash.nmaps;
	u.curmap = (uint8_t)idx;

	for (i = 0; i < vmu_stash.nmaps; i++)
	{
		u.map_ids[i] = vmu_stash.map_ids[i];
		u.lens[i] = vmu_stash.lens[i];
		u.payloads[i] = vmu_stash.pay[i];
	}

	if (curmap_out)
	{
		*curmap_out = idx;
	}

	return mkvl_unit_build(out, cap, &u);
}

/* ------------------------------------------------------------------ */
/* commands                                                            */
/* ------------------------------------------------------------------ */

void
SV_SaveVMU_f(void)
{
	char *slot;
	size_t ulen;

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a game to save.\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: savevmu <slot>\n");
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	if ((CL_EDICT(&svs.clients[0])->client->ps.stats[STAT_HEALTH] <= 0))
	{
		Com_Printf("\nCan't savegame while dead!\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!VMU_SlotSafe(slot) || VMU_SlotReserved(slot))
	{
		Com_Printf("Bad slot (AUTO/SYS are reserved).\n");
		return;
	}

	Com_Printf("Saving VMU game...\n");

	if (!G_VMU_CanBuild())
	{
		Com_Printf("\nCan't savegame while dead!\n");
		return;
	}

	ulen = VMU_BuildUnit(vmu_unit, sizeof(vmu_unit), NULL);

	if (ulen == 0)
	{
		Com_Printf("VMU: build failed.\n");
		return;
	}

	if (!VMU_WriteFile(slot, vmu_unit, ulen))
	{
		return;
	}

	G_VMU_SetAutosaved(true);
	Com_Printf("Done.\n");
}

/* Load: post-spawn (from CheckForSavegame) applies the pending. */
static void
VMU_DoLoad(const char *slot, int isauto)
{
	uint8_t *file = NULL;
	size_t flen = 0;
	mkvl_unit_t u;
	int i;
	char mapcmd[MAX_QPATH];
	char spot[MKVL_SPAWNPOINT_LEN];

	(void)isauto;

	if (VMU_ReadFile(slot, &file, &flen) != 0)
	{
		Com_Printf("VMU: no such save.\n");
		return;
	}

	Mem_Zero(&u, sizeof(u));

	{
		int urc = mkvl_unit_parse(file, flen, &u);

		if (urc != 0)
		{
			if (urc == -3)
			{
				Com_Printf("VMU: unsupported unit version.\n");
			}
			else
			{
				Com_Printf("VMU: corrupt save.\n");
			}

			goto freeret;
		}
	}

	/* gates before touching anything live */
	for (i = 0; i < u.nmaps; i++)
	{
		if (mkvl_map_id(mkvl_map_names[u.map_ids[i]]) < 0)
		{
			Com_Printf("VMU: unknown map id %d.\n", u.map_ids[i]);
			goto freeret;
		}
	}

	if (u.skill != (int)Cvar_VariableValue("skill"))
	{
		Cvar_ForceSet("skill", va("%d", u.skill));
	}

	/* stash = rest of the unit; pending = current map */
	SV_VMU_StashWipe();

	for (i = 0; i < u.nmaps; i++)
	{
		if (i == u.curmap)
		{
			continue;
		}

		if (vmu_stash.nmaps >= MKLU_MAX_MAPS)
		{
			break;
		}

		vmu_stash.pay[vmu_stash.nmaps] = Z_TagMalloc(u.lens[i],
			TAG_SAVEGAME);

		if (!vmu_stash.pay[vmu_stash.nmaps])
		{
			break;
		}

		memcpy(vmu_stash.pay[vmu_stash.nmaps], u.payloads[i],
			u.lens[i]);
		vmu_stash.map_ids[vmu_stash.nmaps] = u.map_ids[i];
		vmu_stash.lens[vmu_stash.nmaps] = u.lens[i];
		vmu_stash.nmaps++;
	}

	vmu_stash.skill = u.skill;
	vmu_stash.serverflags = u.serverflags;

	if (vmu_pending)
	{
		Z_Free(vmu_pending);
		vmu_pending = NULL;
	}

	vmu_pending = Z_TagMalloc(u.lens[u.curmap], TAG_SAVEGAME);

	if (!vmu_pending)
	{
		Com_Printf("VMU: out of memory.\n");
		goto freeret;
	}

	memcpy(vmu_pending, u.payloads[u.curmap], u.lens[u.curmap]);
	vmu_pending_len = u.lens[u.curmap];
	vmu_pending_world = 0;	/* explicit load: full */

	/* spawnpoint from the parsed payload (never a raw +15: that
	   bypasses CRC/length checks) */
	{
		mkvl_save_t cur;

		Mem_Zero(&cur, sizeof(cur));
		Mem_Zero(spot, sizeof(spot));

		if (mkvl_parse(u.payloads[u.curmap], u.lens[u.curmap],
			&cur) == 0)
		{
			Q_strlcpy(spot, cur.spawnpoint, sizeof(spot));
		}
		else
		{
			Com_Printf("VMU: current payload corrupt, entry spawn.\n");
		}
	}
	spot[MKVL_SPAWNPOINT_LEN - 1] = '\0';

	if (spot[0])
	{
		Com_sprintf(mapcmd, sizeof(mapcmd), "%s$%s",
			mkvl_map_names[u.map_ids[u.curmap]], spot);
	}
	else
	{
		Q_strlcpy(mapcmd, mkvl_map_names[u.map_ids[u.curmap]],
			sizeof(mapcmd));
	}

	/* like the classic load: restart server and enter the map.
	   PreSpawn AFTER SV_InitGame: the restart runs ShutdownGame/
	   InitGame, which zeroes the game struct (serverflags with it).
	   Before it, the flags never reached the spawn. */
	SV_InitGame();
	G_VMU_PreSpawn(u.serverflags);
	sv.state = ss_dead; /* no guardes el nivel actual al cambiar */
	SV_Map(false, mapcmd, true, false);
	Q_strlcpy(svs.mapcmd, mapcmd, sizeof(svs.mapcmd));

freeret:
#ifdef PLATFORM_DREAMCAST
	free(file);	/* heap KOS */
#else
	if (file)
	{
		Z_Free(file);
	}
#endif
}

void
SV_LoadVMU_f(void)
{
	char *slot;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: loadvmu <slot>\n");
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!VMU_SlotSafe(slot))
	{
		Com_Printf("Bad slot.\n");
		return;
	}

	Com_Printf("Loading VMU game...\n");
	VMU_DoLoad(slot, !strcmp(slot, VMU_AUTO_SLOT));
}

void
SV_CheckVMU_f(void)
{
	uint8_t *file = NULL;
	size_t flen = 0;
	mkvl_unit_t u;
	char *slot;
	int i;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: vmu_check <slot>\n");
		return;
	}

	slot = Cmd_Argv(1);

	if (!VMU_SlotSafe(slot))
	{
		Com_Printf("Bad slot.\n");
		return;
	}

	if (VMU_ReadFile(slot, &file, &flen) != 0)
	{
		Com_Printf("VMU: can't read %s.\n", slot);
		return;
	}

	{
		int urc = mkvl_unit_parse(file, flen, &u);

		if (urc == -3)
		{
			Com_Printf("VMU: %s unsupported unit version.\n", slot);
			goto done;
		}

		if (urc != 0)
		{
			Com_Printf("VMU: %s corrupt.\n", slot);
			goto done;
		}
	}

	Com_Printf("VMU %s (impl v%d): skill %d serverflags %02x maps %d cur %d\n",
		slot, VMU_IMPL_VERSION, u.skill, u.serverflags, u.nmaps, u.curmap);

	for (i = 0; i < u.nmaps; i++)
	{
		mkvl_save_t s;

		Com_Printf("  %s: payload %d B%s\n",
			mkvl_map_names[u.map_ids[i]], u.lens[i],
			(i == u.curmap) ? " (cur)" : "");

		{
			int prc = mkvl_parse(u.payloads[i], u.lens[i], &s);

			if (prc == -3)
			{
				Com_Printf("    (payload version mismatch)\n");
				continue;
			}

			if (prc != 0)
			{
				Com_Printf("    (payload corrupt)\n");
				continue;
			}
		}

		Com_Printf("    hp %d/%d weapon %d items %d mons %d ents %d k2 %d k5 %d k6 %d%s\n",
			s.health, s.max_health, s.weapon, s.itemcount,
			s.moncount, s.entcount, s.k2count, s.k5count,
			s.k6count, s.has_caps ? "" : " (no caps)");
		Com_Printf("    caps %d/%d/%d/%d/%d/%d%s\n",
			s.caps[0], s.caps[1], s.caps[2],
			s.caps[3], s.caps[4], s.caps[5],
			s.has_caps ? "" : " (defaults)");
		Com_Printf("    secrets %d goals %d%s\n",
			s.secrets, s.goals,
			s.has_stats ? "" : " (old save)");
		Com_Printf("    pflags %02x%s%s%s%s%s%s org %.0f %.0f %.0f yaw %.0f\n",
			s.pflags,
			(s.pflags & 1) ? " onground" : " air",
			(s.pflags & 2) ? " exact" : "",
			(s.pflags & 4) ? " duck" : "",
			(s.pflags & 8) ? " GOD" : "",
			(s.pflags & 16) ? " NOTARGET" : "",
			(s.pflags & 64) ? " NOCLIP" : "",
			s.porigin[0], s.porigin[1], s.porigin[2], s.yaw);

		if (s.moncount > 0)
		{
			int m;

			Com_Printf("    monsters:\n");

			for (m = 0; m < s.moncount && m < 40; m++)
			{
				const uint8_t *base = (const uint8_t *)s.mons +
					(size_t)m * MKVL_MONREC_SIZE;
				mkvl_mon_t mon;

				mkvl_decode_mon(base, &mon);
				Com_Printf("      #%d idx %d cls %d hp %d flags %d(%s%s%s) frame %d skin %d org %.0f %.0f %.0f yaw %.0f\n",
					m, mon.spawn_idx, mon.cls, mon.health,
					mon.mflags,
					(mon.mflags & 1) ? " aggro" : "",
					(mon.mflags & 2) ? " DEAD" : "",
					(mon.mflags & 8) ? " middeath" : "",
					mon.frame, mon.skin,
					mon.origin[0], mon.origin[1],
					mon.origin[2], mon.yaw);
			}

			if (s.moncount >= 40)
			{
				Com_Printf("      ... (%d more)\n",
					s.moncount - 40);
			}
		}

		if (s.k2count > 0)
		{
			int k;

			Com_Printf("    damaged walls:\n");

			for (k = 0; k < s.k2count && k < 16; k++)
			{
				const uint8_t *base = (const uint8_t *)s.k2 +
					(size_t)k * MKVL_K2REC_SIZE;
				size_t q = 1;
				int isok = 1;
				uint16_t idx, hp;

				mkvl_get_u8(base, &q, MKVL_K2REC_SIZE, &isok);
				idx = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);
				hp = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);

				if (isok)
				{
					Com_Printf("      #%d lump %d hp %d\n",
						k, idx, hp);
				}
			}
		}

		{
			int b, nbits = 0;
			int same = VMU_SpawnReady() &&
				(mkvl_map_id(sv.name) == u.map_ids[i]);

			for (b = 0; b < s.entcount; b++)
			{
				if (!(s.mask[b >> 3] & (uint8_t)(1 << (b & 7))))
				{
					continue;
				}

				if (nbits < 40)
				{
					if (same)
					{
						const char *cn = G_VMU_LumpClass(b);

						Com_Printf("      bit %d: %s\n", b,
							cn ? cn : "?");
					}
					else
					{
						Com_Printf("      bit %d\n", b);
					}
				}

				nbits++;
			}

			Com_Printf("    changed bits: %d\n", nbits);
		}
	}

done:
#ifdef PLATFORM_DREAMCAST
	free(file);
#else
	if (file)
	{
		Z_Free(file);
	}
#endif
}

void
SV_StatVMU_f(void)
{
	G_VMU_Stat();
}

void
SV_AuditVMU_f(void)
{
	int dirty = G_VMU_Audit();

	(void)dirty;
}

/* Live CS_LIGHTS+style string for the VMU k11 records. */
const char *
SV_VMU_GetLightstyle(int style)
{
	if ((style < 0) || (CS_LIGHTS + style >= MAX_CONFIGSTRINGS))
	{
		return "";
	}

	return sv.configstrings[CS_LIGHTS + style];
}

#define VMU_TEST_SLOT "selftest"

/* Selftest roundtrip (vmu_selftest): game drops a quad + parks a
   timer/speaker, server saves to the selftest slot and reloads it,
   PostSpawn verifies. Catches build/apply regressions without
   playing (the mine4 rock/quad class of bugs). Async: the verify
   runs on the next spawn. */
static struct {
	int active;
	float qx, qy, qz;
	int timer_lump;
	int speaker_lump;
	int style_idx;
	char style_text[64];
} vmu_test;

void
SV_SelfTestVMU_f(void)
{
	size_t ulen;
	float q[3];
	int tl, sl, si, k5n, k10n, k11n;
	char stext[64];

	if (vmu_test.active)
	{
		Com_Printf("VMU selftest already running.\n");
		return;
	}

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a game to selftest.\n");
		return;
	}

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	if (!G_VMU_CanBuild())
	{
		Com_Printf("\nCan't selftest while dead!\n");
		return;
	}

	stext[0] = 0;

	if (!G_VMU_TestSetup(q, &tl, &sl, &si, stext, &k5n, &k10n, &k11n))
	{
		Com_Printf("VMU selftest: setup failed.\n");
		return;
	}

	ulen = VMU_BuildUnit(vmu_unit, sizeof(vmu_unit), NULL);

	if (!ulen || !VMU_WriteFile(VMU_TEST_SLOT, vmu_unit, ulen))
	{
		Com_Printf("VMU selftest: save failed.\n");
		return;
	}

	vmu_test.active = 1;
	vmu_test.qx = q[0];
	vmu_test.qy = q[1];
	vmu_test.qz = q[2];
	vmu_test.timer_lump = tl;
	vmu_test.speaker_lump = sl;
	vmu_test.style_idx = si;
	Q_strlcpy(vmu_test.style_text, stext, sizeof(vmu_test.style_text));

	Com_Printf("VMU selftest: setup k5=%d k10=%d k11=%d (timer %d speaker %d style %d), reloading...\n",
		k5n, k10n, k11n, tl, sl, si);

	VMU_DoLoad(VMU_TEST_SLOT, 0);
}

/* "refresh list" menu button: per-file unit summary + free blocks
   (card on DC, save/ on PC). Per-slot details stay in vmu_check. */
void
SV_VMURefresh_f(void)
{
	VMU_DirFiles();
}

/* "details" menu button: per-file unit summary + free blocks. */
void
SV_VMUDir_f(void)
{
	VMU_DirFiles();
}

/* "continue..." menu entry: loads the AUTO checkpoint. */
void
SV_VMUContinue_f(void)
{
	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		Com_Printf("VMU saves are single player only.\n");
		return;
	}

	Com_Printf("Loading VMU checkpoint...\n");
	VMU_DoLoad(VMU_AUTO_SLOT, 1);
}

/* SYS: global finished flag (written by the game on campaign
   completion; here the command is for testing). */
void
SV_FinishVMU_f(void)
{
	static const uint8_t sys[] = { 'M', 'K', 'Q', '2', '_', 'S', 'Y', 'S', 1 };

	VMU_WriteFile("SYS", sys, sizeof(sys));
}

/* ------------------------------------------------------------------ */
/* flow hooks (transitions and post-spawn)                          */
/* ------------------------------------------------------------------ */

/* Does the gamemap target open a new unit? (eouN.cin+*map$spot) */
static qboolean
VMU_IsNewUnit(const char *map)
{
	const char *m = map;
	const char *plus, *dollar;

	if (!m)
	{
		return true;
	}

	plus = strrchr(m, '+');

	if (plus)
	{
		m = plus + 1;
	}

	dollar = strchr(m, '$');

	/* '*' before the $ (or the end) = new unit */
	if (dollar)
	{
		while (m < dollar)
		{
			if (*m++ == '*')
			{
				return true;
			}
		}
	}
	else if (strchr(m, '*'))
	{
		return true;
	}

	return false;
}

void
SV_VMU_OnGameMap(const char *map)
{
	if (VMU_IsNewUnit(map))
	{
		SV_VMU_StashWipe();
	}
	else if (sv.state == ss_game)
	{
		if (VMU_StashCurrent())
		{
			G_VMU_SetAutosaved(true);
		}
	}

	(void)map;
}

void
SV_VMU_OnFreshMap(void)
{
	SV_VMU_StashWipe();
	G_VMU_OnFreshMap();
}

/* Post-spawn (from SV_CheckForSavegame): applies pending or
   backtrack, and refreshes AUTO. Never fatal. Returns true if the
   VMU claimed this spawn (pending consumed or backtrack with hit):
   the caller must skip the classic .sav path to avoid mixing
   two systems (the classic ClearWorld would wipe the freshly
   restored world). */
qboolean
SV_VMU_PostSpawn(void)
{
	size_t ulen;
	int id;
	qboolean handled = false;

	if (Cvar_VariableValue("deathmatch") || (maxclients->value != 1))
	{
		return false;
	}

	if (sv.state != ss_game)
	{
		return false;
	}

	if (!VMU_SpawnReady())
	{
		return false;
	}

	id = mkvl_map_id(sv.name);

	if (vmu_pending)
	{
		char err[128] = {0};

		/* explicit load: the pending wins even if the
		   apply fails (fresh world + message, never a
		   classic frankenstein on top) */
		handled = true;

		if ((id >= 0) && G_ApplyVMUSave(vmu_pending, vmu_pending_len,
			vmu_pending_world, err, sizeof(err)))
		{
			G_VMU_SetAutosaved(true);
			Com_Printf("VMU: save applied (%s).\n", sv.name);
		}
		else
		{
			Com_Printf("VMU: apply failed: %s.\n",
				err[0] ? err : "bad payload");
		}

		Z_Free(vmu_pending);
		vmu_pending = NULL;
		vmu_pending_len = 0;
	}
	else if (id >= 0)
	{
		size_t slen;
		const uint8_t *sp = VMU_StashGet((uint8_t)id, &slen);

		if (sp)
		{
			char err[128] = {0};

			/* backtrack with hit: the VMU claims the spawn */
			handled = true;

			/* backtrack: stash world, live player */
			if (G_ApplyVMUSave(sp, slen, 1, err, sizeof(err)))
			{
				Com_Printf("VMU: backtrack %s restored.\n",
					sv.name);
			}
			else
			{
				Com_Printf("VMU: backtrack failed: %s.\n",
					err[0] ? err : "bad payload");
			}
		}
	}

	/* AUTO = state on entry (stash + current map) */
	if (vmu_test.active)
	{
		char msg[128] = {0};
		float q[3];
		int ok = 0;

		vmu_test.active = 0;
		q[0] = vmu_test.qx;
		q[1] = vmu_test.qy;
		q[2] = vmu_test.qz;

		if (handled)
		{
			ok = G_VMU_TestVerify(q, vmu_test.timer_lump,
				vmu_test.speaker_lump, vmu_test.style_idx,
				vmu_test.style_text, msg, sizeof(msg));
		}
		else
		{
			Q_strlcpy(msg, "load did not apply", sizeof(msg));
		}

		Com_Printf("VMU selftest: %s (%s)\n",
			ok ? "PASS" : "FAIL", msg[0] ? msg : "?");
	}

	if (!G_VMU_CanBuild())
	{
		return handled;
	}

	ulen = VMU_BuildUnit(vmu_unit, sizeof(vmu_unit), NULL);

	if (ulen > 0)
	{
		VMU_WriteFile(VMU_AUTO_SLOT, vmu_unit, ulen);
	}

	return handled;
}

/* Classic `load`: drops the live VMU session (stash + pending)
   so a stale backtrack never applies over the freshly copied
   classic state in current/. */
void
SV_VMU_ResetLive(void)
{
	SV_VMU_StashWipe();

	if (vmu_pending)
	{
		Z_Free(vmu_pending);
		vmu_pending = NULL;
	}

	vmu_pending_len = 0;
}
