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
 * Here are the client, server and game are tied together.
 *
 * =======================================================================
 */

/*
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 *
 * THIS FILE IS _VERY_ FRAGILE AND THERE'S NOTHING IN IT THAT CAN OR
 * MUST BE CHANGED. IT'S MOST LIKELY A VERY GOOD IDEA TO CLOSE THE
 * EDITOR NOW AND NEVER LOOK BACK. OTHERWISE YOU MAY SCREW UP EVERYTHING!
 *
 * !!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!
 */

#define SVF_NOCLIENT 0x00000001 /* don't send entity to clients, even if it has effects */
#define SVF_DEADMONSTER 0x00000002 /* treat as CONTENTS_DEADMONSTER for collision */
#define SVF_MONSTER 0x00000004 /* treat as CONTENTS_MONSTER for collision */

#define MAX_ENT_CLUSTERS 8

typedef enum
{
	SOLID_NOT, /* no interaction with other objects */
	SOLID_TRIGGER, /* only touch when inside, after moving */
	SOLID_BBOX, /* touch on edge */
	SOLID_BSP /* bsp clip, touch on edge */
} solid_t;

/* =============================================================== */

/* link_t is only used for entity area links now */
typedef struct link_s
{
	struct link_s *prev, *next;
} link_t;


typedef struct edict_s edict_t;
typedef struct gclient_s gclient_t;

#ifndef GAME_INCLUDE

struct gclient_s
{
	player_state_t ps;      /* communicated by server to clients */
	int ping;
	/* the game dll can add anything it wants
	   after this point in the structure */
};

struct edict_s
{
	entity_state_t s;
	struct gclient_s *client;
	qboolean inuse;
	int linkcount;

	link_t area;                    /* linked to a division node or leaf */

	int num_clusters;               /* if -1, use headnode instead */
	int clusternums[MAX_ENT_CLUSTERS];
	int headnode;                   /* unused if num_clusters != -1 */
	int areanum, areanum2;

	int svflags;                    /* SVF_NOCLIENT, SVF_DEADMONSTER, SVF_MONSTER, etc */
	vec3_t mins, maxs;
	vec3_t absmin, absmax, size;
	solid_t solid;
	int clipmask;
	edict_t *owner;

	/* the game dll can add anything it wants
	   after this point in the structure */
};

#endif /* GAME_INCLUDE */

/* =============================================================== */

/* the game module and the server are compiled together, so there
   is no import/export interface between them anymore: the server
   calls the game functions below directly and reads the shared
   variables declared at the end of this file */

/* functions exported by the game subsystem */
void InitGame(void);
void ShutdownGame(void);
void SpawnEntities(const char *mapname, char *entstring, const char *spawnpoint);
void WriteGame(const char *filename, qboolean autosave);
void ReadGame(const char *filename);
void WriteLevel(const char *filename);
void ReadLevel(const char *filename);
/* MKV1 VMU checkpoint builder (savegame.c): fills buf (cap bytes),
   sets outlen, returns true; on failure returns false + message.
   Plain types on purpose: this header has no includes. */
qboolean G_BuildVMUSave(unsigned char *buf, unsigned cap, unsigned *outlen,
	char *err, unsigned errlen);
/* MKV1 restore (savegame.c): full != 0 restores the player too
   (explicit load); 0 restores only the world (unit backtrack). */
qboolean G_ApplyVMUSave(const unsigned char *buf, unsigned len, int full,
	char *err, unsigned errlen);
/* Pre-spawn latch for VMU loads (call before SV_Map). */
void G_VMUPreSpawn(unsigned serverflags);
/* Session-continue flag (see ClientConnect): 1 keeps a live loadout
   across reconnects, 0 wipes to defaults on fresh connects. */
void G_SetAutosaved(int autosaved);
/* Live-state census for debugging restores (safe anywhere, no files). */
void G_VmuStat(void);
qboolean ClientConnect(edict_t *ent, char *userinfo);
void ClientBegin(edict_t *ent);
void ClientUserinfoChanged(edict_t *ent, char *userinfo);
void ClientDisconnect(edict_t *ent);
void ClientCommand(edict_t *ent);
void ClientThink(edict_t *ent, usercmd_t *cmd);
void G_RunFrame(void);
void ServerCommand(void);

/* global variables shared between the game and the server */

/* The edict array is allocated in the game so it can vary in size.
   The size is fixed when InitGame() is called. */
extern struct edict_s *g_edicts;
extern int edict_size;
extern int num_edicts;          /* current number, <= max_edicts */
extern int max_edicts;
