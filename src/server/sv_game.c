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
 * Interface between the server and the game module.
 *
 * The game module is compiled into the same binary as the server, so the
 * game calls the engine directly. The GAME_* functions below are the
 * server side of that direct link.
 *
 * =======================================================================
 */

#include "header/server.h"
#include <limits.h>

/*
 * Sends the contents of the mutlicast buffer to a single client
 */
void
GAME_Unicast(const edict_t *ent, qboolean reliable)
{
	int p;
	client_t *client;

	if (!ent)
	{
		return;
	}

	p = NUM_FOR_EDICT(ent);

	if ((p < 1) || (p > maxclients->value))
	{
		return;
	}

	client = svs.clients + (p - 1);

	if (reliable)
	{
		SZ_Write(&client->netchan.message, sv.multicast.data,
				sv.multicast.cursize);
	}
	else
	{
		SZ_Write(&client->datagram, sv.multicast.data, sv.multicast.cursize);
	}

	SZ_Clear(&sv.multicast);
}

/*
 * Print to a single client
 */
void
GAME_cprintf(const edict_t *ent, int level, const char *fmt, ...)
{
	char msg[1024];
	va_list argptr;
	int n;

	n = 0;

	if (ent)
	{
		n = NUM_FOR_EDICT(ent);

		if ((n < 1) || (n > maxclients->value))
		{
			Com_Error(ERR_DROP, "cprintf to a non-client");
		}
	}

	va_start(argptr, fmt);
	vsnprintf(msg, sizeof(msg), fmt, argptr);
	va_end(argptr);

	if (ent)
	{
		SV_ClientPrintfStr(svs.clients + (n - 1), level, msg);
	}
	else
	{
		Com_Printf("%s", msg);
	}
}

/*
 * centerprint to a single client
 */
void
GAME_Centerprintf(const edict_t *ent, const char *fmt, ...)
{
	char msg[1024];
	va_list argptr;
	int n;

	n = NUM_FOR_EDICT(ent);

	if ((n < 1) || (n > maxclients->value))
	{
		return;
	}

	va_start(argptr, fmt);
	vsnprintf(msg, sizeof(msg), fmt, argptr);
	va_end(argptr);

	MSG_WriteByte(&sv.multicast, svc_centerprint);
	MSG_WriteString(&sv.multicast, msg);
	GAME_Unicast(ent, true);
}

/*
 * Abort the server with a game error
 */
YQ2_ATTR_NORETURN void
GAME_Error(const char *fmt, ...)
{
	char msg[1024];
	va_list argptr;

	va_start(argptr, fmt);
	vsnprintf(msg, sizeof(msg), fmt, argptr);
	va_end(argptr);

	Com_Error(ERR_DROP, "Game Error: %s", msg);
}

/*
 * Also sets mins and maxs for inline bmodels
 */
void
GAME_setmodel(edict_t *ent, const char *name)
{
	int i;

	if (!name)
	{
		Com_Error(ERR_DROP, "PF_setmodel: NULL");
	}

	i = SV_ModelIndex(name);

	ent->s.modelindex = i;

	/* if it is an inline model, get
	   the size information for it */
	if (name[0] == '*')
	{
		cmodel_t *mod;

		mod = CM_InlineModel(name);
		VectorCopy(mod->mins, ent->mins);
		VectorCopy(mod->maxs, ent->maxs);
		SV_LinkEdict(ent);
	}
}

void
GAME_Configstring(int index, const char *val)
{
	size_t len, space;
	char *cs;

	if ((index < 0) || (index >= MAX_CONFIGSTRINGS))
	{
		Com_Printf("%s: bad index %i\n", __func__, index);
		return;
	}

	if (!val)
	{
		val = "";
	}

	len = strlen(val);
	cs = sv.configstrings[index];

	/* statusbar code covers several configstring indices */
	if ((index >= CS_STATUSBAR) && (index < CS_STATUSBAR_END))
	{
		space = CS_STATUSBAR_SPACE(index);

		if (len >= space)
		{
			Com_Printf("%s: statusbar code too big: " YQ2_COM_PRIdS " > " YQ2_COM_PRIdS "\n",
				__func__, len, space - 1);
			return;
		}

		CPU_Memcpy32(cs, val, len + 1);
	}
	else
	{
		space = sizeof(sv.configstrings[index]);

		if (len >= space)
		{
			Com_Printf("%s; value too big: " YQ2_COM_PRIdS " > " YQ2_COM_PRIdS "\n",
				__func__, len, space - 1);
			return;
		}

		Q_strlcpy(cs, val, space);
	}

	if (sv.state != ss_loading)
	{
		/* send the update to everyone */
		SZ_Clear(&sv.multicast);
		MSG_WriteChar(&sv.multicast, svc_configstring);
		MSG_WriteConfigString(&sv.multicast, index, val);

		SV_Multicast(vec3_origin, MULTICAST_ALL_R);
	}
}

void
GAME_WriteChar(int c)
{
	MSG_WriteChar(&sv.multicast, c);
}

void
GAME_WriteByte(int c)
{
	MSG_WriteByte(&sv.multicast, c);
}

void
GAME_WriteShort(int c)
{
	MSG_WriteShort(&sv.multicast, c);
}

void
GAME_WriteLong(int c)
{
	MSG_WriteLong(&sv.multicast, c);
}

void
GAME_WriteFloat(float f)
{
	MSG_WriteFloat(&sv.multicast, f);
}

void
GAME_WriteString(const char *s)
{
	MSG_WriteString(&sv.multicast, s);
}

void
GAME_WritePos(const vec3_t pos)
{
	MSG_WritePos(&sv.multicast, pos);
}

void
GAME_WriteDir(const vec3_t dir)
{
	MSG_WriteDir(&sv.multicast, dir);
}

void
GAME_WriteAngle(float f)
{
	MSG_WriteAngle(&sv.multicast, f);
}

/*
 * Also checks portalareas so that doors block sight
 */
qboolean
GAME_inPVS(vec3_t p1, vec3_t p2)
{
	int leafnum;
	int cluster;
	int area1, area2;
	byte *mask;

	leafnum = CM_PointLeafnum(p1);
	cluster = CM_LeafCluster(leafnum);
	area1 = CM_LeafArea(leafnum);
	mask = CM_ClusterPVS(cluster);

	leafnum = CM_PointLeafnum(p2);
	cluster = CM_LeafCluster(leafnum);
	area2 = CM_LeafArea(leafnum);

	// cluster -1 means "not in a visible leaf" or something like that (void?)
	// so p1 and p2 probably don't "see" each other.
	// either way, we must avoid using a negative index into mask[]!
	if (cluster < 0 || (!(mask[cluster >> 3] & (1 << (cluster & 7)))))
	{
		return false;
	}

	if (!CM_AreasConnected(area1, area2))
	{
		return false; /* a door blocks sight */
	}

	return true;
}

/*
 * Also checks portalareas so that doors block sound
 */
qboolean
GAME_inPHS(vec3_t p1, vec3_t p2)
{
	int leafnum;
	int cluster;
	int area1, area2;
	byte *mask;

	leafnum = CM_PointLeafnum(p1);
	cluster = CM_LeafCluster(leafnum);
	area1 = CM_LeafArea(leafnum);
	mask = CM_ClusterPHS(cluster);

	leafnum = CM_PointLeafnum(p2);
	cluster = CM_LeafCluster(leafnum);
	area2 = CM_LeafArea(leafnum);

	// cluster -1 means "not in a visible leaf" or something like that (void?)
	// so p1 and p2 probably don't "hear" each other.
	// either way, we must avoid using a negative index into mask[]!
	if (cluster < 0 || (!(mask[cluster >> 3] & (1 << (cluster & 7)))))
	{
		return false; /* more than one bounce away */
	}

	if (!CM_AreasConnected(area1, area2))
	{
		return false; /* a door blocks hearing */
	}

	return true;
}

void
GAME_StartSound(const edict_t *entity, int channel, int sound_num,
		float volume, float attenuation, float timeofs)
{
	if (!entity)
	{
		return;
	}

	SV_StartSound(NULL, entity, channel, sound_num,
			volume, attenuation, timeofs);
}

/*
 * Called when either the entire server is being killed, or
 * it is changing to a different game directory.
 */
static qboolean game_initialized;

qboolean
SV_GameIsLoaded(void)
{
	return game_initialized;
}

void
SV_ShutdownGameProgs(void)
{
	if (!game_initialized)
	{
		return;
	}

	ShutdownGame();
	game_initialized = false;
}

/*
 * Init the game subsystem for a new map
 */
/*
 * Per-map string arena (TAG_LEVEL).
 *
 * Entity spawn strings are tiny (mostly 4-20 bytes). The managed heap
 * charges a 32-byte header + 32-byte minimum payload per block, so power2's
 * ~2600 entity strings cost ~163 KiB instead of ~24 KiB of real bytes.
 * Carve them from 4 KiB TAG_LEVEL chunks instead; GAME_FreeTags(TAG_LEVEL)
 * resets the arena and frees every chunk wholesale at map change.
 * Individual Z_Free() users (ai_data/move_data/VMU temp) keep using
 * GAME_TagMalloc so they remain ordinary freeable blocks.
 */
#define LEVEL_STRING_CHUNK		4096u
#define LEVEL_STRING_MAX_CHUNKS	64

static int level_string_chunks;
static byte *level_string_cur;
static size_t level_string_left;

static void
GAME_LevelStringsReset(void)
{
	level_string_chunks = 0;
	level_string_cur = NULL;
	level_string_left = 0;
}

void *
GAME_LevelStringAlloc(size_t size)
{
	size_t need;
	byte *p;

	if (size == 0)
	{
		return NULL;
	}

	need = (size + 3u) & ~(size_t)3u;

	/* Oversized string: rare; let the regular tag allocator own it. */
	if (need > LEVEL_STRING_CHUNK)
	{
		return Z_TagMalloc(size, TAG_LEVEL);
	}

	if (!level_string_cur || level_string_left < need)
	{
		if (level_string_chunks >= LEVEL_STRING_MAX_CHUNKS)
		{
			return NULL;
		}

		p = Z_TagMalloc(LEVEL_STRING_CHUNK, TAG_LEVEL);
		if (!p)
		{
			return NULL;
		}

		level_string_chunks++;
		level_string_cur = p;
		level_string_left = LEVEL_STRING_CHUNK;
	}

	p = level_string_cur;
	level_string_cur += need;
	level_string_left -= need;
	return p;
}

void *
GAME_TagMalloc(int size, int tag)
{
	if (size < 0)
	{
		Com_Error(ERR_FATAL, "%s: size < 0: %i\n",
			__func__, size);
		return NULL;
	}

	if ((tag > USHRT_MAX) || (tag < 0))
	{
		Com_Printf("%s: tag outside [0, 65535]: %i\n",
			__func__, tag);

		tag = 0;
	}

	return Z_TagMalloc(size, (unsigned short)tag);
}

void
GAME_FreeTags(int tag)
{
	if ((tag > USHRT_MAX) || (tag <= 0))
	{
		Com_Printf("%s: tag outside [1, 65535]: %i\n",
			__func__, tag);

		return;
	}

	if (tag == TAG_LEVEL)
	{
		GAME_LevelStringsReset();
	}

	Z_FreeTags((unsigned short)tag);
}

void
SV_InitGameProgs(void)
{
	/* unload anything we have now */
	if (game_initialized)
	{
		SV_ShutdownGameProgs();
	}

	Com_Printf("-------- game initialization -------\n");

	InitGame();
	game_initialized = true;

	Com_Printf("------------------------------------\n\n");
}
