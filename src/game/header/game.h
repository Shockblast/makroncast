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

/* VMU checkpoint saves (savegame_vmu*.c): formato MKVL/MKLU, sin
   ficheros (el server transporta). Devuelven bytes o false. */
size_t G_BuildVMUSave(uint8_t *buf, size_t cap);
qboolean G_ApplyVMUSave(const uint8_t *buf, size_t len, int world_only,
	char *err, size_t errlen);
void G_VMU_OnFreshMap(void);
void G_VMU_PreSpawn(int serverflags);	/* continuing session */
void G_VMU_SetAutosaved(qboolean v);
int G_VMU_ServerFlags(void);
qboolean G_VMU_CanBuild(void);	/* hay jugador vivo para guardar */
const char *G_VMU_LumpClass(int lumpidx);	/* classname del lump */
void G_VMU_Stat(void);
int G_VMU_Audit(void);	/* que perderia un save ahora mismo (0 = limpio) */
/* selftest (vmu_selftest): monta drops/toggles/estilos, devuelve el artefacto. */
int G_VMU_TestSetup(float *qorg, int *timer_lump, int *speaker_lump,
	int *style_idx, char *style_text, int *k5n, int *k10n, int *k11n);
int G_VMU_TestVerify(const float *qorg, int timer_lump, int speaker_lump,
	int style_idx, const char *style_text, char *msg, size_t msglen);
qboolean VMU_SpawnReady(void);
int VMU_SpawnLumpCount(void);
qboolean ClientConnect(edict_t *ent, char *userinfo);
void ClientBegin(edict_t *ent);
void ClientUserinfoChanged(edict_t *ent, char *userinfo);
void ClientDisconnect(edict_t *ent);
void ClientCommand(edict_t *ent);
void ClientThink(edict_t *ent, usercmd_t *cmd);
void G_RunFrame(void);
void G_RefreshViewGunindex(void);
void ServerCommand(void);

/* global variables shared between the game and the server */

/* The edict array is allocated in the game so it can vary in size.
   The size is fixed when InitGame() is called.
   Server and game see different edict_s layouts (server-visible prefix vs
   full game struct); with LTO the two declarations must not claim the same
   struct type or the compiler reports a type mismatch. Keep the server's
   view opaque; game code gets edict_t * through GAME_INCLUDE below. */
#ifdef GAME_INCLUDE
extern edict_t *g_edicts;
#else
extern void *g_edicts;
#endif
extern int edict_size;
extern int num_edicts;          /* current number, <= max_edicts */
extern int max_edicts;
