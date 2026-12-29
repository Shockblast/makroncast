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
 * Main header file for the client
 *
 * =======================================================================
 */

#ifndef SV_SERVER_H
#define SV_SERVER_H

#include "../../common/header/common.h"
#include "../../game/header/game.h"

#define MAX_MASTERS 8
#define LATENCY_COUNTS 16
#define RATE_MESSAGES 10

#ifdef PLATFORM_DC
/* The server only accepts a handful of clients on Dreamcast; 64 entries
   keep challenge tracking small (44 B each) instead of 45 KB of BSS. */
#define MAX_CHALLENGES 64
#else
#define MAX_CHALLENGES 1024
#endif

#define MAX_SAVE_TOKEN_CHARS 128

#define SV_OUTPUTBUF_LENGTH (MAX_MSGLEN - 16)
#define EDICT_NUM(n) ((edict_t *)((byte *)g_edicts + edict_size * (n)))
#define CL_EDICT(cl) EDICT_NUM(1 + ((cl) - svs.clients))
#define CLNUM_EDICT(i) EDICT_NUM(i + 1)

/* Fast path for the common case (s.number already matches the slot).
   The integer division by the runtime edict_size compiles to a
   __sdivsi3 library call on SH-4, and this runs for every GAME_(c|center)printf,
   GAME_Unicast and SV_StartSound. Verify the cached number against the
   pointer and fall back to the exact division when it is stale. */
static inline int
SV_NumForEdict(const edict_t *e)
{
	int n;

	if (!e || !g_edicts || (edict_size <= 0))
	{
		return 0;
	}

	n = e->s.number;

	if ((n >= 0) && (n < max_edicts) &&
		(((const byte *)g_edicts + (size_t)edict_size * (size_t)n) ==
		 (const byte *)e))
	{
		return n;
	}

	return (int)(((const byte *)e - (const byte *)g_edicts) / edict_size);
}
#define NUM_FOR_EDICT(e) SV_NumForEdict(e)

typedef enum
{
	ss_dead,
	ss_loading,
	ss_game,
	ss_cinematic,
	ss_demo,
	ss_pic
} server_state_t;

typedef struct
{
	server_state_t state;
	qboolean attractloop;
	qboolean loadgame;
	unsigned time;
	int framenum;
	char name[MAX_QPATH];
	struct cmodel_s *models[MAX_MODELS];
	stringlist_t configstrings_overflow;
	char configstrings[MAX_CONFIGSTRINGS][MAX_QPATH];
	entity_state_t *baselines;
	int numbaselines;
	sizebuf_t multicast;
	byte multicast_buf[MAX_MSGLEN];
	fileHandle_t demofile;
	int demofile_left;
	qboolean timedemo;
	qboolean events_cleared; /* true if SV_BuildClientFrame cleared events */
} server_t;

typedef enum
{
	cs_free,
	cs_zombie,
	cs_connected,
	cs_spawned
} client_state_t;

typedef struct
{
	int areabytes;
	byte areabits[MAX_MAP_AREAS / 8];
	player_state_t ps;
	int num_entities;
	int first_entity;
	int senttime;
} client_frame_t;

typedef struct client_s
{
	client_state_t state;
	char userinfo[MAX_INFO_STRING];
	int lastframe;
	usercmd_t lastcmd;
	int commandMsec;
	int frame_latency[LATENCY_COUNTS];
	int ping;
	int message_size[RATE_MESSAGES];
	int rate;
	int surpressCount;
	char name[32];
	sizebuf_t datagram;
	byte datagram_buf[MAX_MSGLEN];
	client_frame_t frames[UPDATE_BACKUP];
	byte *download;
	int downloadsize;
	int downloadcount;
	int lastmessage;
	int lastconnect;
	int challenge;
	netchan_t netchan;
	vec3_t cached_origin;
	int cached_leafnum;
	int cached_area;
	int cached_cluster;
	int cached_framenum;
} client_t;

typedef struct
{
	netadr_t adr;
	int challenge;
	int time;
} challenge_t;

typedef struct
{
	qboolean initialized;
	int realtime;
	char mapcmd[MAX_SAVE_TOKEN_CHARS];
	int spawncount;
	client_t *clients;
	int num_client_entities;
	int next_client_entities;
	entity_state_t *client_entities;
	int last_heartbeat;
	challenge_t challenges[MAX_CHALLENGES];
	FILE *demofile;
	sizebuf_t demo_multicast;
	byte demo_multicast_buf[MAX_MSGLEN];
	int gamemode;
} server_static_t;

#define GAMEMODE_SP 1
#define GAMEMODE_COOP 2
#define GAMEMODE_DM 3

extern netadr_t net_from;
extern sizebuf_t net_message;
extern netadr_t master_adr[MAX_MASTERS];
extern server_static_t svs;
extern server_t sv;
extern cvar_t *sv_paused;
extern cvar_t *maxclients;
extern cvar_t *sv_noreload;
extern cvar_t *sv_airaccelerate;
extern cvar_t *sv_enforcetime;
extern cvar_t *sv_downloadserver;
extern client_t *sv_client;
extern edict_t *sv_player;

void SV_FinalMessage(char *message, qboolean reconnect);
void SV_DropClient(client_t *drop);
int SV_ModelIndex(const char *name);
int SV_SoundIndex(const char *name);
int SV_ImageIndex(const char *name);
void SV_WriteClientdataToMessage(client_t *client, sizebuf_t *msg);
void SV_ExecuteUserCommand(char *s);
void SV_InitOperatorCommands(void);
void SV_SendServerinfo(client_t *client);
void SV_UserinfoChanged(client_t *cl);
void Master_Heartbeat(void);
void Master_Packet(void);
void SV_InitGame(void);
void SV_Map(qboolean attractloop, char *levelstring, qboolean loadgame, qboolean isautosave);
void SV_PrepWorldFrame(void);

typedef enum {RD_NONE, RD_CLIENT, RD_PACKET} redirect_t;
extern char sv_outputbuf[SV_OUTPUTBUF_LENGTH];
void SV_FlushRedirect(int sv_redirected, char *outputbuf);
void SV_SendClientMessages(void);
void SV_SendPrepClientMessages(void);
void SV_Multicast(const vec3_t origin, multicast_t to);
void SV_StartSound(const vec3_t origin, const edict_t *entity, int channel,
		int soundindex, float volume, float attenuation, float timeofs);
void SV_ClientPrintf(client_t *cl, int level, const char *fmt, ...);
void SV_ClientPrintfStr(client_t *cl, int level, const char *string);
void SV_BroadcastPrintf(int level, const char *fmt, ...);
void SV_BroadcastCommand(const char *fmt, ...);
void SV_Nextserver(void);
void SV_ExecuteClientMessage(client_t *cl);
void SV_ReadLevelFile(void);
void SV_WriteFrameToClient(client_t *client, sizebuf_t *msg);
void SV_RecordDemoMessage(void);
void SV_BuildClientFrame(client_t *client);
void SV_InitGameProgs(void);
void SV_ShutdownGameProgs(void);
qboolean SV_GameIsLoaded(void);
void SV_InitEdict(edict_t *e);
void SV_WipeSavegame(char *savename);
void SV_CopySaveGame(char *src, char *dst);
void SV_WriteLevelFile(void);
void SV_WriteServerFile(qboolean autosave);
void SV_Loadgame_f(void);
void SV_Savegame_f(void);
/* VMU checkpoint saves (sv_savevmu.c). */
void SV_SaveVMU_f(void);
void SV_LoadVMU_f(void);
void SV_CheckVMU_f(void);
void SV_StatVMU_f(void);
void SV_AuditVMU_f(void);
void SV_SelfTestVMU_f(void);
void SV_VMURefresh_f(void);
void SV_VMUDir_f(void);
void SV_VMUContinue_f(void);
void SV_FinishVMU_f(void);
void SV_DelVMU_f(void);
void SV_VMU_StashWipe(void);
void SV_VMU_OnGameMap(const char *map);
void SV_VMU_OnFreshMap(void);
qboolean SV_VMU_PostSpawn(void);
void SV_VMU_Frame(void);
void SV_VMU_PollWrites(void);
void SV_VMU_ResetLive(void);
void SV_ClearWorld(void);
void SV_UnlinkEdict(edict_t *ent);
void SV_LinkEdict(edict_t *ent);
int SV_AreaEdicts(const vec3_t mins, const vec3_t maxs, edict_t **list,
		int maxcount, int areatype);
int SV_PointContents(const vec3_t p);
trace_t SV_Trace(const vec3_t start, const vec3_t mins, const vec3_t maxs,
		const vec3_t end, const edict_t *passedict, int contentmask);
qboolean SV_WorldReady(void);
int SV_Optimizations(void);

#define OPTIMIZE_MSGUTIL 1
#define OPTIMIZE_SENDRATE 2
#define OPTIMIZE_RECONNECT 4
#define OPTIMIZE_HUDSEND 8
#define OPTIMIZE_CSBASE 16
#define OPTIMIZE_MASK_ALL 31

#endif
