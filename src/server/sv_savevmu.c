/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or (at
 * your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA
 * 02111-1307, USA.
 *
 * =======================================================================
 *
 * Serverside VMU checkpoint code (MKV1 transport: files, slots,
 * console commands, unit stash). Classic savegames stay in sv_save.c.
 *
 * =======================================================================
 */

#include "header/server.h"
#include "../common/header/vmu.h"

#ifdef PLATFORM_DC
#include <kos/fs.h>
#include <dc/fs_vmu.h>
#include <dc/maple.h>
#include <dc/vmufs.h>
#include <fcntl.h>
#endif

/* Print a VMU payload breakdown (shared: vmusim + vmu_check) */
static void
SV_VmuDump(const uint8_t *buf, unsigned len)
{
	size_t pos = 0;
	int ok = 1;
	uint8_t magic[4];
	uint8_t ver, flags, map_id, sflags, health, maxhealth, weapon;
	uint16_t itemcount, moncount, entcount, k2n, k5n, crc, check;
	char spawnpoint[VMU_SPAWNPOINT_LEN + 1];
	int i, nonzero = 0, maxv = 0;
	float ox, oy, oz, pitch, yaw;
	uint8_t pflags;

	magic[0] = vmu_get_u8(buf, &pos, len, &ok);
	magic[1] = vmu_get_u8(buf, &pos, len, &ok);
	magic[2] = vmu_get_u8(buf, &pos, len, &ok);
	magic[3] = vmu_get_u8(buf, &pos, len, &ok);
	ver = vmu_get_u8(buf, &pos, len, &ok);
	crc = vmu_get_u16(buf, &pos, len, &ok);
	flags = vmu_get_u8(buf, &pos, len, &ok);
	map_id = vmu_get_u8(buf, &pos, len, &ok);
	sflags = vmu_get_u8(buf, &pos, len, &ok);
	health = vmu_get_u8(buf, &pos, len, &ok);
	maxhealth = vmu_get_u8(buf, &pos, len, &ok);
	weapon = vmu_get_u8(buf, &pos, len, &ok);
	itemcount = vmu_get_u16(buf, &pos, len, &ok);

	memset(spawnpoint, 0, sizeof(spawnpoint));

	for (i = 0; i < VMU_SPAWNPOINT_LEN; i++)
	{
		spawnpoint[i] = (char)vmu_get_u8(buf, &pos, len, &ok);
	}

	if (!ok || (pos + itemcount * 2 > len))
	{
		Com_Printf("vmusim: truncated header\n");
		return;
	}

	for (i = 0; i < itemcount; i++)
	{
		size_t p = pos + (size_t)i * 2;
		int v = buf[p] | (buf[p + 1] << 8);

		if (v)
		{
			nonzero++;
		}

		if (v > maxv)
		{
			maxv = v;
		}
	}

	pos += (size_t)itemcount * 2;
	moncount = vmu_get_u16(buf, &pos, len, &ok);

	if (ok && (pos + (size_t)moncount * VMU_MONREC_SIZE <= len))
	{
		pos += (size_t)moncount * VMU_MONREC_SIZE;
	}

	entcount = vmu_get_u16(buf, &pos, len, &ok);

	if (ok && (pos + (entcount + 7) / 8 <= len))
	{
		pos += (entcount + 7) / 8;
	}

	k2n = vmu_get_u16(buf, &pos, len, &ok);

	if (ok && (pos + (size_t)k2n * VMU_K2REC_SIZE <= len))
	{
		pos += (size_t)k2n * VMU_K2REC_SIZE;
	}

	k5n = vmu_get_u16(buf, &pos, len, &ok);

	if (ok && (pos + (size_t)k5n * VMU_K5REC_SIZE <= len))
	{
		pos += (size_t)k5n * VMU_K5REC_SIZE;
	}

	ox = vmu_get_f32(buf, &pos, len, &ok);
	oy = vmu_get_f32(buf, &pos, len, &ok);
	oz = vmu_get_f32(buf, &pos, len, &ok);
	pitch = vmu_get_f32(buf, &pos, len, &ok);
	yaw = vmu_get_f32(buf, &pos, len, &ok);
	pflags = vmu_get_u8(buf, &pos, len, &ok);

	check = vmu_fletcher16(buf + 7, len - 7);

	Com_Printf("vmusim: magic %c%c%c%c ver %d len %u crc %s\n",
		magic[0], magic[1], magic[2], magic[3], ver, len,
		(check == crc) ? "OK" : "MISMATCH");
	Com_Printf("  map %s skill %d serverflags 0x%02x health %d/%d weapon %d svtime %.1fs\n",
		(map_id < VMU_MAP_COUNT) ? vmu_map_names[map_id] : "?",
		flags & 3, sflags, health, maxhealth, weapon,
		(double)sv.time / 1000.0);
	Com_Printf("  spawn '%s' items %d nonzero, max %d\n",
		spawnpoint, nonzero, maxv);
	Com_Printf("  monsters %d maskents %d k2 %d k5 %d\n",
		moncount, entcount, k2n, k5n);
	Com_Printf("  player (%.0f %.0f %.0f) view (%.0f %.0f) flags 0x%02x\n",
		ox, oy, oz, pitch, yaw, pflags);

	if (!ok || (pos != len))
	{
		int padok = ok ? 1 : 0;
		size_t q;

		/* trailing zeros are the 512-block padding, not data */
		for (q = pos; q < len; q++)
		{
			if (buf[q] != 0)
			{
				padok = 0;
				break;
			}
		}

		if (!padok)
		{
			Com_Printf("vmusim: WARNING: parsed %d of %u bytes\n",
				(int)pos, len);
		}
	}
}

#ifndef PLATFORM_DC
/* ========================================================== */
/* MKV1 PC simulation (plan step 0): build + dump + sidecar    */
/*                                                             */
/* vmusim dumps the payload for the live map; vmu_simulatesave */
/* writes a small MKQ2 sidecar next to every classic save so    */
/* the whole unit can be captured by playing normally.         */
/* ========================================================== */

static cvar_t *vmu_simulatesave = NULL;
static qboolean vmu_auto_pending = false;
static int vmu_auto_frames = 0;

static void
SV_VMUEnsureSimCvar(void)
{
	if (!vmu_simulatesave)
	{
		vmu_simulatesave = Cvar_Get("vmu_simulatesave", "0", 0);
	}
}

/* Arm the transition autosave: it fires from SV_Frame once the new
   map is live (client spawned), because right after SV_Map the
   player edict isn't connected yet. */
void
SV_VMUAutoArm(void)
{
	SV_VMUEnsureSimCvar();

	if (!vmu_simulatesave || !vmu_simulatesave->value)
	{
		return;
	}

	vmu_auto_pending = true;
	vmu_auto_frames = 300;
}

/* Per-frame tick (called at the end of SV_Frame, PC only) */
void
SV_VMUAutoTick(void)
{
	client_t *cl;

	if (!vmu_auto_pending)
	{
		return;
	}

	SV_VMUEnsureSimCvar();

	if (!vmu_simulatesave || !vmu_simulatesave->value ||
		(maxclients && maxclients->value != 1))
	{
		vmu_auto_pending = false;
		return;
	}

	if (sv.state != ss_game)
	{
		return;
	}

	cl = &svs.clients[0];

	if ((cl->state != cs_spawned) || !CLNUM_EDICT(0)->inuse)
	{
		if (--vmu_auto_frames <= 0)
		{
			vmu_auto_pending = false;
		}

		return;
	}

	SV_WriteVMUSidecar("current");
	vmu_auto_pending = false;
}

void
SV_WriteVMUSidecar(const char *subdir)
{
	char path[MAX_OSPATH];
	FILE *f;
	unsigned char *buf;
	unsigned outlen = 0;
	char err[128];

	SV_VMUEnsureSimCvar();

	if (!vmu_simulatesave || !vmu_simulatesave->value)
	{
		return;
	}

	buf = Z_TagMalloc(VMU_MAX_PAYLOAD, TAG_SAVEGAME);

	if (!buf)
	{
		return;
	}

	if (!G_BuildVMUSave(buf, VMU_MAX_PAYLOAD, &outlen, err, sizeof(err)))
	{
		Com_Printf("vmu sidecar: %s\n", err);
		Z_Free(buf);
		return;
	}

	Com_sprintf(path, sizeof(path), "%s/save/%s/MKQ2", FS_Gamedir(),
		subdir);
	f = Q_fopen(path, "wb");

	if (!f)
	{
		Com_Printf("vmu sidecar: couldn't write %s\n", path);
		Z_Free(buf);
		return;
	}

	fwrite(buf, 1, outlen, f);
	fclose(f);
	Z_Free(buf);

	Com_Printf("vmu sidecar: %s (%u bytes)\n", path, outlen);
}

void
SV_Vmusim_f(void)
{
	unsigned char *buf;
	unsigned outlen = 0;
	char err[128];
	char path[MAX_OSPATH];
	FILE *f;
	int frames = 0;
	int i;

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a game to use vmusim.\n");
		return;
	}

	if (maxclients->value != 1)
	{
		Com_Printf("vmusim is single-player only.\n");
		return;
	}

	/* Optional frame count: let the world run so the snapshot
	   captures live state (falling, groundentity, AI) instead
	   of the pristine spawn frame. Runs server frames only;
	   safe here (not nested: console commands execute outside
	   SV_Frame). */
	if (Cmd_Argc() >= 2)
	{
		frames = atoi(Cmd_Argv(1));

		if (frames < 0)
		{
			frames = 0;
		}

		if (frames > 3600)
		{
			frames = 3600;
		}
	}

	for (i = 0; i < frames; i++)
	{
		SV_Frame(100000);
	}

	buf = Z_TagMalloc(VMU_MAX_PAYLOAD, TAG_SAVEGAME);

	if (!buf)
	{
		Com_Printf("vmusim: out of memory\n");
		return;
	}

	if (!G_BuildVMUSave(buf, VMU_MAX_PAYLOAD, &outlen, err, sizeof(err)))
	{
		Com_Printf("vmusim: %s\n", err);
		Z_Free(buf);
		return;
	}

	SV_VmuDump(buf, outlen);

	Com_sprintf(path, sizeof(path), "%s/vmu_sim", FS_Gamedir());
	Sys_Mkdir(path);
	Com_sprintf(path, sizeof(path), "%s/vmu_sim/MKQ2_TEST", FS_Gamedir());
	f = Q_fopen(path, "wb");

	if (!f)
	{
		Com_Printf("vmusim: couldn't write %s\n", path);
		Z_Free(buf);
		return;
	}

	fwrite(buf, 1, outlen, f);
	fclose(f);
	Z_Free(buf);

	Com_Printf("vmusim: wrote %s (%u bytes)\n", path, outlen);
}
#endif /* !PLATFORM_DC */

/* ========================================================== */
/* MKV1 load path + unit stash (step 2: restore)               */
/*                                                             */
/* loadvmu N reads a VMU slot (DC) or a sidecar (PC sim),
   spawns the map fresh and applies the payload at the
   CheckForSavegame point. The stash keeps per-map payloads
   of the live unit for backtracking without files.            */
/* ========================================================== */

#define VMU_MAX_FILESIZE 8192

static unsigned char *vmu_pending = NULL;
static unsigned vmu_pending_len = 0;
static int vmu_pending_full = 1;

static void
SV_VMUForget(void)
{
	if (vmu_pending)
	{
		Z_Free(vmu_pending);
		vmu_pending = NULL;
	}

	vmu_pending_len = 0;
}

#ifdef PLATFORM_DC
static struct
{
	int map_id;
	unsigned char *buf;
	unsigned len;
} vmu_stash[8];
static int vmu_stash_ready = 0;

static void
SV_VMUStashInit(void)
{
	int i;

	if (vmu_stash_ready)
	{
		return;
	}

	for (i = 0; i < 8; i++)
	{
		vmu_stash[i].map_id = -1;
		vmu_stash[i].buf = NULL;
		vmu_stash[i].len = 0;
	}

	vmu_stash_ready = 1;
}

void
SV_VMUStashWipe(void)
{
	int i;

	SV_VMUStashInit();

	for (i = 0; i < 8; i++)
	{
		if (vmu_stash[i].buf)
		{
			Z_Free(vmu_stash[i].buf);
			vmu_stash[i].buf = NULL;
		}

		vmu_stash[i].map_id = -1;
		vmu_stash[i].len = 0;
	}
}

/* Snapshot the live map into the unit stash (call before SV_Map) */
void
SV_VMUStashStore(void)
{
	unsigned char *buf;
	unsigned outlen = 0;
	char err[128];
	int id, i, slot;

	if (sv.state != ss_game)
	{
		return;
	}

	SV_VMUStashInit();
	id = vmu_map_id(sv.name);

	if (id < 0)
	{
		return;
	}

	buf = Z_TagMalloc(VMU_MAX_PAYLOAD, TAG_SAVEGAME);

	if (!buf)
	{
		return;
	}

	if (!G_BuildVMUSave(buf, VMU_MAX_PAYLOAD, &outlen, err, sizeof(err)))
	{
		Com_DPrintf("vmu stash: %s\n", err);
		Z_Free(buf);
		return;
	}

	/* same map: replace. else: first free, else evict oldest */
	slot = -1;

	for (i = 0; i < 8; i++)
	{
		if (vmu_stash[i].map_id == id)
		{
			slot = i;
			break;
		}
	}

	if (slot < 0)
	{
		for (i = 0; i < 8; i++)
		{
			if (vmu_stash[i].map_id < 0)
			{
				slot = i;
				break;
			}
		}
	}

	if (slot < 0)
	{
		Z_Free(vmu_stash[0].buf);
		memmove(&vmu_stash[0], &vmu_stash[1], sizeof(vmu_stash[0]) * 7);
		slot = 7;
	}
	else if (vmu_stash[slot].buf)
	{
		Z_Free(vmu_stash[slot].buf);
	}

	vmu_stash[slot].map_id = id;
	vmu_stash[slot].buf = buf;
	vmu_stash[slot].len = outlen;

	Com_DPrintf("vmu stash: %s (%u bytes)\n", sv.name, outlen);
}

/* Apply a stashed payload for the freshly spawned map (backtrack) */
static qboolean
SV_VMUStashApply(void)
{
	int id, i;
	char err[128];

	SV_VMUStashInit();
	id = vmu_map_id(sv.name);

	if (id < 0)
	{
		return false;
	}

	for (i = 0; i < 8; i++)
	{
		if ((vmu_stash[i].map_id == id) && vmu_stash[i].buf)
		{
			if (G_ApplyVMUSave(vmu_stash[i].buf, vmu_stash[i].len,
					0, err, sizeof(err)))
			{
				Com_Printf("Restored %s state.\n", sv.name);
				return true;
			}

			Com_Printf("VMU stash: %s\n", err);
			return true;
		}
	}

	return false;
}
#endif /* PLATFORM_DC */

/* Read a whole file into a zone buffer (caller frees on failure).
   PC sidecars are raw MKV1; on DC the VMU container is read through
   vmufs directly (see SV_VMUVmuRead), never through newlib. */
#ifndef PLATFORM_DC
static qboolean
SV_VMULoadFile(const char *path, unsigned char **outbuf, unsigned *outlen,
	char *err, size_t errlen)
{
	FILE *f;
	long size;
	unsigned char *buf;

	f = Q_fopen(path, "rb");

	if (!f)
	{
		Com_sprintf(err, errlen, "couldn't open %s", path);
		return false;
	}

	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);

	if ((size <= 0) || (size > VMU_MAX_FILESIZE))
	{
		fclose(f);
		Com_sprintf(err, errlen, "bad size %ld", size);
		return false;
	}

	buf = Z_TagMalloc((size_t)size, TAG_SAVEGAME);

	if (!buf)
	{
		fclose(f);
		Com_sprintf(err, errlen, "out of memory");
		return false;
	}

	if (fread(buf, 1, (size_t)size, f) != (size_t)size)
	{
		fclose(f);
		Z_Free(buf);
		Com_sprintf(err, errlen, "read error");
		return false;
	}

	fclose(f);
	*outbuf = buf;
	*outlen = (unsigned)size;
	return true;
}
#endif /* !PLATFORM_DC */

#ifdef PLATFORM_DC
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

/*
 * Read a VMU file straight through vmufs (bypassing the fs layer:
 * vmu_open() transparently skips the VMS header and reports padded
 * sizes, which makes newlib fread/ftell unusable for exact reads).
 * Validates the container, then hands back the raw MKV1 payload.
 */
static qboolean
SV_VMUVmuRead(const char *slotname, unsigned char **outbuf,
	unsigned *outlen, char *err, size_t errlen)
{
	cvar_t *port, *unit;
	int p, u;
	maple_device_t *dev;
	void *raw = NULL;
	int rawlen = 0;
	uint8_t *file;
	uint16_t icons, eye, vcrc, calc;
	uint32_t dlen, hoff;
	unsigned char *payload;

	port = Cvar_Get("vmu_port", "0", CVAR_ARCHIVE);
	unit = Cvar_Get("vmu_unit", "1", CVAR_ARCHIVE);
	p = (int)port->value;
	u = (int)unit->value;

	if ((p < 0) || (p > 3))
	{
		p = 0;
	}

	if ((u < 1) || (u > 2))
	{
		u = 1;
	}

	dev = maple_enum_dev(p, u);

	if (!dev)
	{
		Com_sprintf(err, errlen, "no VMU in %c%d (vmu_info?)",
			'a' + p, u);
		return false;
	}

	if (!(dev->info.functions & MAPLE_FUNC_MEMCARD))
	{
		Com_sprintf(err, errlen, "%c%d is not a memory card", 'a' + p, u);
		return false;
	}

	if (vmufs_read(dev, slotname, &raw, &rawlen) != 0)
	{
		Com_sprintf(err, errlen, "can't read %s from %c%d", slotname,
			'a' + p, u);
		return false;
	}

	file = raw;

	if (rawlen < 128)
	{
		Com_sprintf(err, errlen, "file too small (%d)", rawlen);
		free(raw);
		return false;
	}

	icons = (uint16_t)file[64] | ((uint16_t)file[65] << 8);
	eye = (uint16_t)file[68] | ((uint16_t)file[69] << 8);

	if ((icons != 1) || (eye != VMUPKG_EC_NONE))
	{
		Com_sprintf(err, errlen, "unexpected package (icons %d eye %d)",
			icons, eye);
		free(raw);
		return false;
	}

	vcrc = (uint16_t)file[70] | ((uint16_t)file[71] << 8);
	dlen = (uint32_t)file[72] | ((uint32_t)file[73] << 8) |
		((uint32_t)file[74] << 16) | ((uint32_t)file[75] << 24);
	hoff = 128 + (uint32_t)512 * icons;

	if ((dlen == 0) || (dlen > VMU_MAX_PAYLOAD) ||
		(hoff + dlen > (uint32_t)rawlen))
	{
		Com_sprintf(err, errlen, "bad payload size %u", dlen);
		free(raw);
		return false;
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
		return false;
	}

	payload = Z_TagMalloc(dlen, TAG_SAVEGAME);

	if (!payload)
	{
		Com_sprintf(err, errlen, "out of memory");
		free(raw);
		return false;
	}

	memcpy(payload, file + hoff, dlen);
	free(raw);

	*outbuf = payload;
	*outlen = dlen;
	return true;
}
#endif /* PLATFORM_DC */

static void
SV_LoadVMUFrom(qboolean from_vmu)
{
	char path[MAX_OSPATH];
	char mapcmd[MAX_QPATH + 64];
	unsigned char *buf = NULL;
	unsigned len = 0;
	char err[128];
	size_t pos = 0;
	int ok = 1;
	uint8_t ver, flags, map_id, sflags;
	char spawnpoint[VMU_SPAWNPOINT_LEN];
	int i;

	if ((Cmd_Argc() != 2) && (Cmd_Argc() != 3))
	{
		Com_Printf(from_vmu ? "USAGE: loadvmu <0-9>\n" :
			"USAGE: loadvmu_sim <slot> [world]\n");
		return;
	}

	vmu_pending_full = 1;

	if ((Cmd_Argc() == 3) && (strcmp(Cmd_Argv(2), "world") == 0))
	{
		/* backtrack path: world only, player stays live */
		vmu_pending_full = 0;
	}

	if (from_vmu)
	{
#ifdef PLATFORM_DC
		cvar_t *port, *unit;
		const char *s = Cmd_Argv(1);
		int p, u;

		if ((strlen(s) != 1) || (s[0] < '0') || (s[0] > '9'))
		{
			Com_Printf("Bad VMU slot (0-9).\n");
			return;
		}

		/* sim cvar is PC-only (DC registers vmu_port/unit in SV_Init) */
#ifndef PLATFORM_DC
		SV_VMUEnsureSimCvar();
#endif
		port = Cvar_Get("vmu_port", "0", CVAR_ARCHIVE);
		unit = Cvar_Get("vmu_unit", "1", CVAR_ARCHIVE);
		p = (int)port->value;
		u = (int)unit->value;

		if ((p < 0) || (p > 3))
		{
			p = 0;
		}

		if ((u < 1) || (u > 2))
		{
			u = 1;
		}

		Com_sprintf(path, sizeof(path), "/vmu/%c%d/MKQ2_S%s",
			'a' + p, u, s);
#else
		Com_Printf("loadvmu is Dreamcast-only (use loadvmu_sim on PC).\n");
		return;
#endif
	}
	else
	{
#ifdef PLATFORM_DC
		Com_Printf("loadvmu_sim is PC-only.\n");
		return;
#else
		const char *slot = Cmd_Argv(1);

		if (strstr(slot, "..") || strchr(slot, '/') || strchr(slot, '\\'))
		{
			Com_Printf("Bad savedir.\n");
			return;
		}

		Com_sprintf(path, sizeof(path), "%s/save/%s/MKQ2",
			FS_Gamedir(), slot);
#endif
	}

	Com_Printf("Loading VMU game...\n");

#ifdef PLATFORM_DC
	if (from_vmu)
	{
		/* straight through vmufs: exact bytes, own header parse.
		   (vmu_open() transparently skips the VMS header while
		   reporting padded sizes, so newlib reads can't be used
		   for exact payload extraction.) */
		const char *fn = strrchr(path, '/');

		fn = fn ? fn + 1 : path;

		if (!SV_VMUVmuRead(fn, &buf, &len, err, sizeof(err)))
		{
			Com_Printf("VMU load: %s\n", err);
			return;
		}
	}
	else
	{
		Com_Printf("loadvmu_sim is PC-only.\n");
		return;
	}
#else
	if (!SV_VMULoadFile(path, &buf, &len, err, sizeof(err)))
	{
		Com_Printf("VMU load: %s\n", err);
		return;
	}
#endif

	/* light header parse for routing (full check in game) */
	pos = 0;

	if ((len < VMU_BASE_SIZE) || memcmp(buf, "MKV1", 4) != 0)
	{
		Com_Printf("VMU load: not a MKV1 file\n");
		Z_Free(buf);
		return;
	}

	pos = 4;
	ver = vmu_get_u8(buf, &pos, len, &ok);

	if (!ok || (ver != VMU_VERSION))
	{
		Com_Printf("VMU load: unsupported version\n");
		Z_Free(buf);
		return;
	}

	pos = 7;
	flags = vmu_get_u8(buf, &pos, len, &ok);
	map_id = vmu_get_u8(buf, &pos, len, &ok);
	sflags = vmu_get_u8(buf, &pos, len, &ok);

	if (!ok || (map_id >= VMU_MAP_COUNT))
	{
		Com_Printf("VMU load: bad map id\n");
		Z_Free(buf);
		return;
	}

	for (i = 0; i < VMU_SPAWNPOINT_LEN; i++)
	{
		spawnpoint[i] = (char)buf[15 + i];
	}

	spawnpoint[VMU_SPAWNPOINT_LEN - 1] = 0;

	if (!memchr(spawnpoint, 0, VMU_SPAWNPOINT_LEN))
	{
		Com_Printf("VMU load: bad spawnpoint\n");
		Z_Free(buf);
		return;
	}

	/* latched skill applies on map restart */
	Cvar_ForceSet("skill", va("%d", flags & 3));

	/* fresh server+game init, exactly like classic load
	   (SV_ReadServerFile calls SV_InitGame unconditionally).
	   Without this, a cold-boot loadvmu never allocates the
	   client slots and the reconnect finds "server is full". */
	SV_InitGame();

#ifdef PLATFORM_DC
	/* a load starts a new live context: drop stale unit stash */
	SV_VMUStashWipe();
#endif

	/* cross-level state before SpawnEntities (like a classic load) */
	G_VMUPreSpawn(sflags);

	/* arm payload, then spawn fresh (CheckForSavegame applies it) */
	SV_VMUForget();
	vmu_pending = buf;
	vmu_pending_len = len;

	if (spawnpoint[0])
	{
		Com_sprintf(mapcmd, sizeof(mapcmd), "%s$%s",
			vmu_map_names[map_id], spawnpoint);
	}
	else
	{
		Q_strlcpy(mapcmd, vmu_map_names[map_id], sizeof(mapcmd));
	}

	sv.state = ss_dead; /* don't archive current level when changing */
	SV_Map(false, mapcmd, true, false);
}

void
SV_LoadVMU_f(void)
{
	SV_LoadVMUFrom(true);
}

void
SV_LoadVMUSim_f(void)
{
	SV_LoadVMUFrom(false);
}

/* Validate a save without loading it (parse + dump only).
   On DC this exercises file I/O + container parsing;
   on PC it checks sidecars. Safe to run anywhere. */
void
SV_VmuCheck_f(void)
{
	unsigned char *buf = NULL;
	unsigned len = 0;
	char err[128];

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: vmu_check <0-9|slot>\n");
		return;
	}

#ifdef PLATFORM_DC
	{
		char slotname[16];
		const char *s = Cmd_Argv(1);

		if ((strlen(s) != 1) || (s[0] < '0') || (s[0] > '9'))
		{
			Com_Printf("Bad VMU slot (0-9).\n");
			return;
		}

		Com_sprintf(slotname, sizeof(slotname), "MKQ2_S%s", s);

		if (!SV_VMUVmuRead(slotname, &buf, &len, err, sizeof(err)))
		{
			Com_Printf("vmu_check: %s\n", err);
			return;
		}
	}
#else
	{
		const char *slot = Cmd_Argv(1);
		char path[MAX_OSPATH];

		if (strstr(slot, "..") || strchr(slot, '/') || strchr(slot, '\\'))
		{
			Com_Printf("Bad savedir.\n");
			return;
		}

		Com_sprintf(path, sizeof(path), "%s/save/%s/MKQ2",
			FS_Gamedir(), slot);

		if (!SV_VMULoadFile(path, &buf, &len, err, sizeof(err)))
		{
			Com_Printf("vmu_check: %s\n", err);
			return;
		}
	}
#endif

	SV_VmuDump(buf, len);
	Z_Free(buf);
}

/* Called at the top of SV_CheckForSavegame: explicit load wins,
   then unit stash (DC backtrack), then the classic files. */
qboolean
SV_VMUCheckApply(void)
{
	if (vmu_pending)
	{
		unsigned char *buf = vmu_pending;
		unsigned len = vmu_pending_len;
		char err[128];

		vmu_pending = NULL;
		vmu_pending_len = 0;

		if (G_ApplyVMUSave(buf, len, vmu_pending_full, err, sizeof(err)))
		{
			Com_Printf("VMU game restored.\n");
		}
		else
		{
			Com_Printf("VMU load: %s\n", err);
		}

		Z_Free(buf);

		/* re-baseline against the restored state (cleaner deltas
		   than the classic path, which keeps pre-load baselines) */
		SV_CreateBaseline();
		return true;
	}

#ifdef PLATFORM_DC
	return SV_VMUStashApply();
#else
	return false;
#endif
}

/* Save the live map as a VMU slot (DC: /vmu/a1/MKQ2_Sn,
   PC sim: vmu_sim/MKQ2_Sn). Single-map snapshot. */
void
SV_SaveVMU_f(void)
{
	unsigned char *buf;
	unsigned outlen = 0;
	char err[128];
	const char *s;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: savevmu <0-9>\n");
		return;
	}

	s = Cmd_Argv(1);

	if ((strlen(s) != 1) || (s[0] < '0') || (s[0] > '9'))
	{
		Com_Printf("Bad VMU slot (0-9).\n");
		return;
	}

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a game to use savevmu.\n");
		return;
	}

	buf = Z_TagMalloc(VMU_MAX_PAYLOAD, TAG_SAVEGAME);

	if (!buf)
	{
		Com_Printf("savevmu: out of memory\n");
		return;
	}

	if (!G_BuildVMUSave(buf, VMU_MAX_PAYLOAD, &outlen, err, sizeof(err)))
	{
		Com_Printf("savevmu: %s\n", err);
		Z_Free(buf);
		return;
	}

#ifdef PLATFORM_DC
	{
		char path[MAX_OSPATH];
		cvar_t *port, *unit;
		maple_device_t *dev;
		file_t fd;
		vmu_pkg_t pkg;
		unsigned written = 0;
		int p, u, need, free;
		static uint16_t vmu_icon_pal[16] = {0};
		static uint8_t vmu_icon[512] = {0};
		static const char *vmu_app = "MAKRONCAST_Q2";
		char desc[36];

		port = Cvar_Get("vmu_port", "0", CVAR_ARCHIVE);
		unit = Cvar_Get("vmu_unit", "1", CVAR_ARCHIVE);
		p = (int)port->value;
		u = (int)unit->value;

		if ((p < 0) || (p > 3))
		{
			p = 0;
		}

		if ((u < 1) || (u > 2))
		{
			u = 1;
		}

		dev = maple_enum_dev(p, u);

		if (!dev || !(dev->info.functions & MAPLE_FUNC_MEMCARD))
		{
			Com_Printf("savevmu: no VMU in %c%d (check card).\n",
				'a' + p, u);
			Z_Free(buf);
			return;
		}

		need = (640 + (int)outlen + 511) / 512;
		free = vmufs_free_blocks(dev);

		if (free < need)
		{
			Com_Printf("savevmu: need %d blocks, only %d free.\n",
				need, free);
			Z_Free(buf);
			return;
		}

		Com_sprintf(path, sizeof(path), "/vmu/%c%d/MKQ2_S%c",
			'a' + p, u, s[0]);
		fd = fs_open(path, O_WRONLY | O_CREAT | O_TRUNC);

		if (fd == FILEHND_INVALID)
		{
			Com_Printf("savevmu: couldn't open %s\n", path);
			Z_Free(buf);
			return;
		}

		memset(&pkg, 0, sizeof(pkg));
		Com_sprintf(desc, sizeof(desc), "MKV1 SLOT %c", s[0]);
		Q_strlcpy(pkg.desc_short, "MAKRONCAST Q2", sizeof(pkg.desc_short));
		Q_strlcpy(pkg.desc_long, desc, sizeof(pkg.desc_long));
		Q_strlcpy(pkg.app_id, vmu_app, sizeof(pkg.app_id));
		pkg.icon_cnt = 1;
		pkg.icon_anim_speed = 0;
		pkg.eyecatch_type = VMUPKG_EC_NONE;
		pkg.data_len = outlen;
		pkg.data = buf;
		memcpy(pkg.icon_pal, vmu_icon_pal, sizeof(pkg.icon_pal));
		pkg.icon_data = vmu_icon;

		if (fs_vmu_set_header(fd, &pkg) < 0)
		{
			Com_Printf("savevmu: couldn't set VMS header\n");
			fs_close(fd);
			Z_Free(buf);
			return;
		}

		while (written < outlen)
		{
			long n = (long)fs_write(fd, buf + written, outlen - written);

			if (n <= 0)
			{
				Com_Printf("savevmu: write failed at %u/%u\n",
					written, outlen);
				fs_close(fd);
				Z_Free(buf);
				return;
			}

			written += (unsigned)n;
		}

		fs_close(fd);
		Com_Printf("savevmu: %s (%u bytes payload, ~%d blocks)\n",
			path, outlen, need);
	}
#else
	{
		char path[MAX_OSPATH];
		FILE *f;

		Com_sprintf(path, sizeof(path), "%s/vmu_sim/MKQ2_S%c",
			FS_Gamedir(), s[0]);
		Sys_Mkdir(va("%s/vmu_sim", FS_Gamedir()));
		f = Q_fopen(path, "wb");

		if (!f)
		{
			Com_Printf("savevmu: couldn't write %s\n", path);
			Z_Free(buf);
			return;
		}

		fwrite(buf, 1, outlen, f);
		fclose(f);
		Com_Printf("savevmu: %s (%u bytes)\n", path, outlen);
	}
#endif

	Z_Free(buf);
}

/* VMU card census for testing (DC only): ports a-d x units 1-2 */
void
SV_VmuInfo_f(void)
{
#ifndef PLATFORM_DC
	Com_Printf("vmu_info is Dreamcast-only.\n");
#else
	int p;
	cvar_t *port, *unit;

	port = Cvar_Get("vmu_port", "0", CVAR_ARCHIVE);
	unit = Cvar_Get("vmu_unit", "1", CVAR_ARCHIVE);

	Com_Printf("VMU slots (selected: %c%d):\n",
		'a' + (int)port->value, (int)unit->value);

	for (p = 0; p < 4; p++)
	{
		int u;

		for (u = 1; u <= 2; u++)
		{
			maple_device_t *dev = maple_enum_dev(p, u);
			int freeb;

			if (!dev)
			{
				Com_Printf("  %c%d: no device\n", 'a' + p, u);
				continue;
			}

			if (!(dev->info.functions & MAPLE_FUNC_MEMCARD))
			{
				Com_Printf("  %c%d: not a memory card (funcs 0x%08x)\n",
					'a' + p, u, (unsigned)dev->info.functions);
				continue;
			}

			freeb = vmufs_free_blocks(dev);

			if (freeb < 0)
			{
				Com_Printf("  %c%d: VMU present, can't read FAT (unformatted?)\n",
					'a' + p, u);
				continue;
			}

			Com_Printf("  %c%d: VMU OK, %d blocks free\n", 'a' + p, u, freeb);
		}
	}
#endif
}

/* Live-state census for debugging restores (safe anywhere, no files).
   Implementation lives in game code (full access to clients/itemlist);
   this is just the console entry point. */
void
SV_VmuStat_f(void)
{
	G_VmuStat();
}
