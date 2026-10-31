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
#include "../backends/hal_fs.h"

/* v7 unit container helpers (defined below, used by dump/apply) */
static qboolean SV_VMUTrailParse(const unsigned char *buf, unsigned total,
	unsigned *v6len, unsigned *tcount, unsigned *tbody);
static void SV_VMUTrailToStash(const unsigned char *buf, unsigned total);
static qboolean SV_VMUAssembleUnit(unsigned char *out, unsigned cap,
	unsigned *outlen, char *err, size_t errlen);
static void SV_VMUSysWrite(int finished);

/* Resolve the selected card (vmu_port/vmu_unit) with clamping. */
void
SV_VMUPortUnit(int *port, int *unit)
{
	cvar_t *pc = Cvar_Get("vmu_port", "0", CVAR_ARCHIVE);
	cvar_t *uc = Cvar_Get("vmu_unit", "1", CVAR_ARCHIVE);

	*port = (int)pc->value;
	*unit = (int)uc->value;

	if ((*port < 0) || (*port > 3))
	{
		*port = 0;
	}

	if ((*unit < 1) || (*unit > 2))
	{
		*unit = 1;
	}
}

/* Blocks a fresh save would need (for menu headers). Builds the
   payload into a temp buffer without touching the VMU. Returns
   -1 when there is no live game to measure. */
int
SV_VMURequiredBlocks(void)
{
	unsigned char *buf;
	unsigned outlen = 0;
	char err[128];

	if (sv.state != ss_game)
	{
		return -1;
	}

	buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

	if (!buf)
	{
		return -1;
	}

	if (!SV_VMUAssembleUnit(buf, VMU_UNIT_MAX, &outlen, err,
		sizeof(err)))
	{
		Z_Free(buf);
		return -1;
	}

	Z_Free(buf);
	return (int)(((128 + 512 * VMU_ICON_FRAMES) + outlen + 511) / 512);
}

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

	if (ok && (ver >= 3))
	{
		uint16_t maxes[6];
		uint16_t fsec;
		int cn2;

		vmu_get_u16v(buf, &pos, len, maxes, 6, &ok);
		fsec = vmu_get_u16(buf, &pos, len, &ok);
		cn2 = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (ok && (pos + (size_t)cn2 * 4 <= len))
		{
			pos += (size_t)cn2 * 4;
		}

		Com_Printf("  caps %d/%d/%d/%d/%d/%d secrets %d counters %d\n",
			maxes[0], maxes[1], maxes[2],
			maxes[3], maxes[4], maxes[5], fsec, cn2);
	}

	if (ok && (ver >= 4))
	{
		uint16_t tail[5];

		vmu_get_u16v(buf, &pos, len, tail, 5, &ok);

		Com_Printf("  cubes %d quad %ds invuln %ds breath %ds enviro %ds\n",
			tail[0], tail[1] / 10, tail[2] / 10,
			tail[3] / 10, tail[4] / 10);
	}

	if (ok && (ver >= 5))
	{
		int xn, tn;

		xn = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (ok && (pos + (size_t)xn * 2 <= len))
		{
			pos += (size_t)xn * 2;
		}

		tn = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (ok && (pos + (size_t)tn * VMU_TRAINREC_SIZE <= len))
		{
			pos += (size_t)tn * VMU_TRAINREC_SIZE;
		}

		Com_Printf("  spawned explosives %d moved trains %d\n", xn, tn);
	}

	if (ok && (ver >= 6))
	{
		int ln, fgoals, mn;

		ln = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (ok && (pos + (size_t)ln * VMU_LASERREC_SIZE <= len))
		{
			pos += (size_t)ln * VMU_LASERREC_SIZE;
		}

		fgoals = (int)vmu_get_u16(buf, &pos, len, &ok);
		mn = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (ok && (pos + (size_t)mn * VMU_MOVREC_SIZE <= len))
		{
			pos += (size_t)mn * VMU_MOVREC_SIZE;
		}

		Com_Printf("  lasers %d found_goals %d moving movers %d\n",
			ln, fgoals, mn);
	}

	if (!ok || (pos != len))
	{
		/* v7 unit file: print the carried trail, then account all
		   bytes (the v6 core parse stops at pos == v6len) */
		if (ok && (len >= 8) && (buf[4] == 7) && (pos < len))
		{
			unsigned v6len = 0, tcount = 0, tbody = 0;
			unsigned ti, tp;

			if (SV_VMUTrailParse(buf, len, &v6len, &tcount,
				&tbody) && (pos <= v6len))
			{
				tp = tbody;
				Com_Printf("  trail %u map(s):", tcount);

				for (ti = 0; ti < tcount; ti++)
				{
					unsigned mid, elen;

					if (tp + 3 > len - 4)
					{
						break;
					}

					mid = buf[tp];
					elen = (unsigned)buf[tp + 1] |
						((unsigned)buf[tp + 2] << 8);
					tp += 3;

					if ((tp + elen > len - 4) ||
						(mid >= VMU_MAP_COUNT))
					{
						break;
					}

					Com_Printf(" %s", vmu_map_names[mid]);
					tp += elen;
				}

				Com_Printf("\n");
				pos = len;
			}
		}
	}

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

	buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

	if (!buf)
	{
		return;
	}

	if (!SV_VMUAssembleUnit(buf, VMU_UNIT_MAX, &outlen, err,
		sizeof(err)))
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

#define VMU_MAX_FILESIZE 20480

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

/* live-unit stash: per-map payloads for backtracking (RAM only;
   persisted to per-map auto files by savevmu, see below) */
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

/* v7 trail section: appended after the 512-padded v6 payload:
   [trailcount u8][entries: map_id u8, len u16 LE, payload bytes]
   [footer "UT" + v6len u16 LE]. The footer sits at the fixed end of
   the file, so readers locate the trail without re-parsing v6. */
static qboolean
SV_VMUTrailParse(const unsigned char *buf, unsigned total,
	unsigned *v6len, unsigned *tcount, unsigned *tbody)
{
	unsigned n, pos;

	if (!buf || (total < VMU_BASE_SIZE + 5))
	{
		return false;
	}

	if ((buf[total - 4] != VMU_TRAIL_MAGIC_0) ||
		(buf[total - 3] != VMU_TRAIL_MAGIC_1))
	{
		return false;
	}

	*v6len = (unsigned)buf[total - 2] |
		((unsigned)buf[total - 1] << 8);

	if ((*v6len < VMU_BASE_SIZE) || (*v6len > total - 4))
	{
		return false;
	}

	pos = *v6len;

	if (pos + 1 > total - 4)
	{
		return false;
	}

	n = buf[pos++];

	if (n > VMU_TRAIL_MAX)
	{
		return false;
	}

	*tcount = n;
	*tbody = pos;
	return true;
}

/* Restore the backtrack history carried inside a unit file: wipe
   the live stash and insert each trail entry (bit-exact v6 payload
   with its own map id). Malformed trail = ignore it, the current
   map still applies. */
static void
SV_VMUTrailToStash(const unsigned char *buf, unsigned total)
{
	unsigned v6len = 0, tcount = 0, tbody = 0;
	unsigned pos, i;

	if (!SV_VMUTrailParse(buf, total, &v6len, &tcount, &tbody))
	{
		return;
	}

	SV_VMUStashInit();

	for (i = 0; i < 8; i++)
	{
		vmu_stash[i].map_id = -1;
		vmu_stash[i].buf = NULL;
		vmu_stash[i].len = 0;
	}

	pos = tbody;

	for (i = 0; i < tcount; i++)
	{
		unsigned mid, elen;
		unsigned char *ebuf;

		if (pos + 3 > total - 4)
		{
			break;
		}

		mid = buf[pos];
		elen = (unsigned)buf[pos + 1] |
			((unsigned)buf[pos + 2] << 8);
		pos += 3;

		if ((elen < VMU_BASE_SIZE) || (elen > VMU_MAX_PAYLOAD) ||
			(pos + elen > total - 4))
		{
			break;
		}

		ebuf = Z_TagMalloc(elen, TAG_SAVEGAME);

		if (!ebuf)
		{
			break;
		}

		memcpy(ebuf, buf + pos, elen);
		pos += elen;
		vmu_stash[i].map_id = (int)mid;
		vmu_stash[i].buf = ebuf;
		vmu_stash[i].len = elen;
	}
}

/* Assemble the single-file unit save: current map payload (v6 core)
   plus up to VMU_TRAIL_MAX newest stash entries (own unit, current
   map excluded), plus the locating footer. Single pass: reserve the
   count byte, emit entries newest-first, back-patch the count. */
static qboolean
SV_VMUAssembleUnit(unsigned char *out, unsigned cap, unsigned *outlen,
	char *err, size_t errlen)
{
	unsigned cur = 0;
	unsigned countpos;
	unsigned char n = 0;
	int mid, i;

	if (!out || (cap < VMU_UNIT_MAX) || !outlen)
	{
		if (err)
		{
			Q_strlcpy(err, "bad unit buffer", errlen);
		}
		return false;
	}

	if (!G_BuildVMUSave(out, cap, &cur, err, errlen))
	{
		return false;
	}

	mid = vmu_map_id(sv.name);
	countpos = cur;
	out[cur++] = 0;

	/* newest first: stash slot 7 is the latest stored */
	for (i = 7; (i >= 0) && (n < VMU_TRAIL_MAX); i--)
	{
		if ((vmu_stash[i].map_id < 0) || !vmu_stash[i].buf ||
			(vmu_stash[i].map_id == mid))
		{
			continue;
		}

		if (cur + 1 + 2 + vmu_stash[i].len + 4 > cap)
		{
			break;
		}

		out[cur++] = (unsigned char)vmu_stash[i].map_id;
		out[cur++] = (unsigned char)(vmu_stash[i].len & 0xFF);
		out[cur++] = (unsigned char)((vmu_stash[i].len >> 8) & 0xFF);
		memcpy(out + cur, vmu_stash[i].buf, vmu_stash[i].len);
		cur += vmu_stash[i].len;
		n++;
	}

	out[countpos] = n;

	/* footer: fixed end marker + v6 length for O(1) location.
	   countpos doubles as the v6 length (count sits right after). */
	out[cur++] = VMU_TRAIL_MAGIC_0;
	out[cur++] = VMU_TRAIL_MAGIC_1;
	out[cur++] = (unsigned char)(countpos & 0xFF);
	out[cur++] = (unsigned char)((countpos >> 8) & 0xFF);

	*outlen = cur;
	return true;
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
		Com_Printf("vmu stash failed: %s\n", err);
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

	Com_Printf("vmu stash: %s (%u bytes)\n", sv.name, outlen);
}

/* finished tracks the last gameplay departure: leaving boss2
   completes the campaign, any other departure reopens it. Written
   only on change, so normal transitions cost zero VMU I/O. */
void
SV_VMUTransitFinished(void)
{
	int fin;

	if (vmu_map_id(sv.name) == vmu_map_id("boss2"))
	{
		fin = 1;
	}
	else
	{
		fin = 0;
	}

	if (fin != (int)Cvar_VariableValue("vmu_finished"))
	{
		SV_VMUSysWrite(fin);
	}
}

/* Checkpoint the live unit into the single MKQ2_AUTO file on every
   gameplay transition (called from SV_GameMap_f, both unit-change
   and mid-unit exits). One self-contained file, overwritten in place:
   the menu Continue entry resumes exactly here, history included.
   WipeAutos already covers AUTO on new game, and a `map` command
   never reaches this (ss_game + vmu_transit gates). */
void
SV_VMUAutoSpill(void)
{
	unsigned char *buf;
	unsigned outlen = 0;
	char err[128];
	int p, u;

	if (sv.state != ss_game)
	{
		return;
	}

	buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

	if (!buf)
	{
		return;
	}

	if (!SV_VMUAssembleUnit(buf, VMU_UNIT_MAX, &outlen, err,
		sizeof(err)))
	{
		Com_Printf("vmu auto: %s\n", err);
		Z_Free(buf);
		return;
	}

	SV_VMUPortUnit(&p, &u);

	if (FS_VMUWrite(p, u, FS_Gamedir(), "AUTO", buf, outlen,
		NULL, err, sizeof(err)) != 0)
	{
		Com_Printf("vmu auto: %s\n", err);
	}
	else
	{
		Com_Printf("vmu auto: %s (%u bytes)\n", sv.name, outlen);
	}

	Z_Free(buf);
}

/* MKQ2_SYS: global campaign file. Only the finished bit exists so
   far (set on gameplay exit from boss2 = campaign completed).
   Exposed as the plain (non-archived) cvar vmu_finished. */
#define VMU_SYS_LEN 8

void
SV_VMUSysRefresh(void)
{
	unsigned char buf[VMU_SYS_LEN];
	unsigned len = 0;
	char err[128];
	int p, u;

	SV_VMUPortUnit(&p, &u);

	if (FS_VMURead(p, u, FS_Gamedir(), "SYS", buf, sizeof(buf),
		&len, err, sizeof(err)) != 0)
	{
		Cvar_Set("vmu_finished", "0");
		return;
	}

	if ((len != VMU_SYS_LEN) || (buf[0] != 'M') || (buf[1] != 'K') ||
		(buf[2] != 'S') || (buf[3] != '1') || (buf[4] != 1))
	{
		Cvar_Set("vmu_finished", "0");
		return;
	}

	Cvar_Set("vmu_finished", (buf[5] & 1) ? "1" : "0");
}

static void
SV_VMUSysWrite(int finished)
{
	unsigned char buf[VMU_SYS_LEN];
	char err[128];
	int p, u;

	memset(buf, 0, sizeof(buf));
	buf[0] = 'M';
	buf[1] = 'K';
	buf[2] = 'S';
	buf[3] = '1';
	buf[4] = 1;
	buf[5] = finished ? 1 : 0;

	SV_VMUPortUnit(&p, &u);

	if (FS_VMUWrite(p, u, FS_Gamedir(), "SYS", buf, sizeof(buf),
		NULL, err, sizeof(err)) != 0)
	{
		Com_Printf("vmu sys: %s\n", err);
		return;
	}

	SV_VMUSysRefresh();
}

/* Drop the SYS file (new game / unit reset): campaign no longer
   finished. Quiet when missing. */
void
SV_VMUSysClear(void)
{
	char err[128];
	int p, u;

	SV_VMUPortUnit(&p, &u);
	FS_VMUDelete(p, u, FS_Gamedir(), "SYS", err, sizeof(err));
	SV_VMUSysRefresh();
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
				Com_Printf("Restored %s state (stash).\n", sv.name);
				return true;
			}

			Com_Printf("VMU stash: %s\n", err);
			return true;
		}
	}

	return false;
}

/* Read a whole file into a zone buffer (caller frees on failure).
   PC sidecars are raw MKV1; on DC the VMU container goes through the
   slot backend (FS_VMURead), never through newlib. */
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

 /* PLATFORM_DC */

/* Shared load tail (defined below): takes ownership of buf. */
static void SV_VMULoadBuffered(unsigned char *buf, unsigned len);

static void
SV_LoadVMUFrom(qboolean from_vmu)
{
#ifndef PLATFORM_DC
	char path[MAX_OSPATH];
#endif
	unsigned char *buf = NULL;
	unsigned len = 0;
	char err[128];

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
		const char *s = Cmd_Argv(1);

		if ((strlen(s) != 1) || (s[0] < '0') || (s[0] > '9'))
		{
			Com_Printf("Bad VMU slot (0-9).\n");
			return;
		}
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
		/* slot backend: exact payload bytes in the caller buffer */
		const char *s = Cmd_Argv(1);
		int p, u;

		SV_VMUPortUnit(&p, &u);

		buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

		if (!buf)
		{
			Com_Printf("VMU load: out of memory\n");
			return;
		}

		{
			char slotname[8];

			Com_sprintf(slotname, sizeof(slotname), "S%c", s[0]);

			if (FS_VMURead(p, u, FS_Gamedir(), slotname, buf,
				VMU_UNIT_MAX, &len, err, sizeof(err)) != 0)
			{
				Com_Printf("VMU load: %s\n", err);
				Z_Free(buf);
				return;
			}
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

	/* resuming a slot is mid-campaign by definition */
	if (Cvar_VariableValue("vmu_finished") > 0)
	{
		SV_VMUSysWrite(0);
	}

	SV_VMULoadBuffered(buf, len);
}

/* Shared load tail: header parse + arm pending + fresh spawn.
   Takes ownership of buf (pending on success, freed on failure).
   vmu_pending_full is set by the caller (full slot vs world). */
static void
SV_VMULoadBuffered(unsigned char *buf, unsigned len)
{
	char mapcmd[MAX_QPATH + 64];
	size_t pos = 0;
	int ok = 1;
	uint8_t ver, flags, map_id, sflags;
	char spawnpoint[VMU_SPAWNPOINT_LEN];
	int i;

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

	/* a load starts a new live context: drop stale unit stash,
	   then restore the backtrack history carried in the file */
	SV_VMUStashWipe();
	SV_VMUTrailToStash(buf, len);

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

/* Resume the campaign checkpoint (MKQ2_AUTO, written on every
   transition). Same path as loadvmu, full snapshot. */
void
SV_VMUContinue_f(void)
{
	unsigned char *buf;
	unsigned len = 0;
	char err[128];
	int p, u;

	/* a finished campaign has no "where I left off": the AUTO
	   checkpoint is the final exit, looping it is not resuming */
	if (Cvar_VariableValue("vmu_finished") > 0)
	{
		Com_Printf("vmu continue: campaign completed (new game to replay)\n");
		return;
	}

	SV_VMUPortUnit(&p, &u);
	buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

	if (!buf)
	{
		Com_Printf("vmu continue: out of memory\n");
		return;
	}

	if (FS_VMURead(p, u, FS_Gamedir(), "AUTO", buf,
		VMU_UNIT_MAX, &len, err, sizeof(err)) != 0)
	{
		Com_Printf("vmu continue: no checkpoint yet (%s)\n", err);
		Z_Free(buf);
		return;
	}

	vmu_pending_full = 1;
	SV_VMULoadBuffered(buf, len);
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
		const char *s = Cmd_Argv(1);
		int p, u;
		char slotname[8];

		if ((strlen(s) == 1) && (s[0] >= '0') && (s[0] <= '9'))
		{
			Com_sprintf(slotname, sizeof(slotname), "S%c", s[0]);
		}
		else if ((strlen(s) == 3) && (s[0] == 'A') &&
			(s[1] >= '0') && (s[1] <= '9') &&
			(s[2] >= '0') && (s[2] <= '9'))
		{
			Com_sprintf(slotname, sizeof(slotname), "%.3s", s);
		}
		else if (!Q_strcasecmp(s, "auto"))
		{
			Com_sprintf(slotname, sizeof(slotname), "AUTO");
		}
		else
		{
			Com_Printf("Bad VMU slot (0-9, Ann or AUTO).\n");
			return;
		}

		SV_VMUPortUnit(&p, &u);

		buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

		if (!buf)
		{
			Com_Printf("vmu_check: out of memory\n");
			return;
		}

		{
			if (FS_VMURead(p, u, FS_Gamedir(), slotname, buf,
				VMU_UNIT_MAX, &len, err, sizeof(err)) != 0)
			{
				Com_Printf("vmu_check: %s\n", err);
				Z_Free(buf);
				return;
			}
		}
	}
#else
	{
		const char *slot = Cmd_Argv(1);
		char path[MAX_OSPATH];

		if (((strlen(slot) == 3) && (slot[0] == 'A') &&
			(slot[1] >= '0') && (slot[1] <= '9') &&
			(slot[2] >= '0') && (slot[2] <= '9')) ||
			((strlen(slot) == 1) && (slot[0] >= '0') &&
			(slot[0] <= '9')) ||
			!Q_strcasecmp(slot, "auto"))
		{
			char slotname[8];

			if (!Q_strcasecmp(slot, "auto"))
			{
				Com_sprintf(slotname, sizeof(slotname),
					"AUTO");
			}
			else if (slot[0] == 'A')
			{
				Com_sprintf(slotname, sizeof(slotname),
					"%.3s", slot);
			}
			else
			{
				Com_sprintf(slotname, sizeof(slotname),
					"S%c", slot[0]);
			}

			/* VMU slot file first, classic save dir second */
			Com_sprintf(path, sizeof(path), "%s/vmu_sim/MKQ2_%s",
				FS_Gamedir(), slotname);

			if (!SV_VMULoadFile(path, &buf, &len, err,
				sizeof(err)))
			{
				/* AUTO lives only in vmu_sim, never classic */
				if (!Q_strcasecmp(slot, "auto"))
				{
					Com_Printf("vmu_check: %s\n", err);
					return;
				}

				Com_sprintf(path, sizeof(path),
					"%s/save/%s/MKQ2",
					FS_Gamedir(), slot);
			}
			else
			{
				goto havefile;
			}
		}
		else
		{
			if (strstr(slot, "..") || strchr(slot, '/') ||
				strchr(slot, '\\'))
			{
				Com_Printf("Bad savedir.\n");
				return;
			}

			Com_sprintf(path, sizeof(path), "%s/save/%s/MKQ2",
				FS_Gamedir(), slot);
		}

		if (!SV_VMULoadFile(path, &buf, &len, err, sizeof(err)))
		{
			Com_Printf("vmu_check: %s\n", err);
			return;
		}

havefile:;
	}
#endif

	SV_VmuDump(buf, len);

	if ((len >= 8) && (buf[4] != VMU_VERSION))
	{
		Com_Printf("vmu_check: version %d, expected %d (re-save)\n",
			buf[4], VMU_VERSION);
	}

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

	return SV_VMUStashApply();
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

	buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

	if (!buf)
	{
		Com_Printf("savevmu: out of memory\n");
		return;
	}

	/* single self-contained file: current map + live-unit trail */
	if (!SV_VMUAssembleUnit(buf, VMU_UNIT_MAX, &outlen, err,
		sizeof(err)))
	{
		Com_Printf("savevmu: %s\n", err);
		Z_Free(buf);
		return;
	}

	/* slot I/O is a backend detail (real card on DC, files on PC) */
	{
		int p, u, blocks = 0;
		char slotname[8];

		SV_VMUPortUnit(&p, &u);

		Com_sprintf(slotname, sizeof(slotname), "S%c", s[0]);

		if (FS_VMUWrite(p, u, FS_Gamedir(), slotname, buf, outlen,
			&blocks, err, sizeof(err)) != 0)
		{
			Com_Printf("savevmu: %s\n", err);
		}
		else
		{
			Com_Printf("savevmu: slot %c (%u bytes, ~%d blocks)\n",
				s[0], outlen, blocks);
		}
	}

	Z_Free(buf);
}

/* VMU card census for testing (DC only): ports a-d x units 1-2 */
void
SV_VmuInfo_f(void)
{
#ifndef PLATFORM_DC
	Com_Printf("vmu_info is Dreamcast-only.\n");
#else
	int p, u;

	SV_VMUPortUnit(&p, &u);

	Com_Printf("VMU slots (selected: %c%d):\n", 'a' + p, u);

	for (p = 0; p < 4; p++)
	{
		for (u = 1; u <= 2; u++)
		{
			int freeb = 0;
			int st = FS_VMUCardStatus(p, u, &freeb);

			if (st == IO_VMU_NODEV)
			{
				Com_Printf("  %c%d: no device\n", 'a' + p, u);
			}
			else if (st == IO_VMU_NOTCARD)
			{
				Com_Printf("  %c%d: not a memory card\n",
					'a' + p, u);
			}
			else if (st == IO_VMU_FATERR)
			{
				Com_Printf("  %c%d: VMU present, can't read FAT (unformatted?)\n",
					'a' + p, u);
			}
			else
			{
				Com_Printf("  %c%d: VMU OK, %d blocks free\n",
					'a' + p, u, freeb);
			}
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

/* Resolve a card+slot argument pair: "0"-"9" (manual) or "Ann"
   (trail auto). Returns false with usage on bad input. */
static qboolean
SV_VMUSlotName(const char *s, char *slotname, size_t slotlen)
{
	if (!s || !slotname)
	{
		return false;
	}

	if ((strlen(s) == 1) && (s[0] >= '0') && (s[0] <= '9'))
	{
		Com_sprintf(slotname, slotlen, "S%c", s[0]);
		return true;
	}

	if ((strlen(s) == 3) && (s[0] == 'A') &&
		(s[1] >= '0') && (s[1] <= '9') &&
		(s[2] >= '0') && (s[2] <= '9'))
	{
		Com_sprintf(slotname, slotlen, "%.3s", s);
		return true;
	}

	/* campaign checkpoint (vmu_continue target) */
	if (!Q_strcasecmp(s, "auto"))
	{
		Com_sprintf(slotname, slotlen, "AUTO");
		return true;
	}

	return false;
}

/* Delete one VMU slot file. Quiet when missing (the menu lists
   first, so absence means nothing to do). */
void
SV_VmuDel_f(void)
{
	char slotname[8];
	char err[128];
	int p, u;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: vmu_del <0-9|Ann|AUTO>\n");
		return;
	}

	if (!SV_VMUSlotName(Cmd_Argv(1), slotname, sizeof(slotname)))
	{
		Com_Printf("Bad VMU slot (0-9, Ann or AUTO).\n");
		return;
	}

	SV_VMUPortUnit(&p, &u);

	if (FS_VMUDelete(p, u, FS_Gamedir(), slotname,
		err, sizeof(err)) != 0)
	{
		Com_Printf("vmu_del: %s\n", err);
		return;
	}

	Com_Printf("vmu_del: %s gone.\n", slotname);
}

/* Copy one VMU slot to another (same or other card). Reads the
   whole payload into a zone buffer, so even cross-card copies
   never touch the VMU twice at once. */
void
SV_VmuCopy_f(void)
{
	char srcname[8], dstname[8];
	char err[128];
	unsigned char *buf;
	unsigned len = 0;
	int p, u, dp, du;
	int blocks = 0;

	if ((Cmd_Argc() != 3) && (Cmd_Argc() != 5))
	{
		Com_Printf("USAGE: vmu_copy <src> <dst> [dstport dstunit]\n");
		return;
	}

	if (!SV_VMUSlotName(Cmd_Argv(1), srcname, sizeof(srcname)) ||
		!SV_VMUSlotName(Cmd_Argv(2), dstname, sizeof(dstname)))
	{
		Com_Printf("Bad VMU slot (0-9, Ann or AUTO).\n");
		return;
	}

	SV_VMUPortUnit(&p, &u);
	dp = p;
	du = u;

	if (Cmd_Argc() == 5)
	{
		dp = (int)strtol(Cmd_Argv(3), NULL, 10);
		du = (int)strtol(Cmd_Argv(4), NULL, 10);

		if ((dp < 0) || (dp > 3) || (du < 1) || (du > 2))
		{
			Com_Printf("Bad card (port 0-3 unit 1-2).\n");
			return;
		}
	}

	buf = Z_TagMalloc(VMU_UNIT_MAX, TAG_SAVEGAME);

	if (!buf)
	{
		Com_Printf("vmu_copy: out of memory\n");
		return;
	}

	if (FS_VMURead(p, u, FS_Gamedir(), srcname, buf,
		VMU_UNIT_MAX, &len, err, sizeof(err)) != 0)
	{
		Com_Printf("vmu_copy: %s\n", err);
		Z_Free(buf);
		return;
	}

	if (FS_VMUWrite(dp, du, FS_Gamedir(), dstname, buf, len,
		&blocks, err, sizeof(err)) != 0)
	{
		Com_Printf("vmu_copy: %s\n", err);
		Z_Free(buf);
		return;
	}

	Z_Free(buf);
	Com_Printf("vmu_copy: %s -> %s (~%d blocks)\n",
		srcname, dstname, blocks);
}
