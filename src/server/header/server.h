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

#define MAX_CHALLENGES 1024

#define MAX_SAVE_TOKEN_CHARS 128

#define SV_OUTPUTBUF_LENGTH (MAX_MSGLEN - 16)
#define EDICT_NUM(n) ((edict_t *)((byte *)g_edicts + edict_size * (n)))
#define CL_EDICT(cl) EDICT_NUM(1 + ((cl) - svs.clients))
#define CLNUM_EDICT(i) EDICT_NUM(i + 1)
#define NUM_FOR_EDICT(e) (((byte *)(e) - (byte *)g_edicts) / edict_size)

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
	qboolean timedemo;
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
#ifndef PLATFORM_DC
void SV_Frame(int usec);
void SV_Vmusim_f(void);
void SV_WriteVMUSidecar(const char *subdir);
void SV_VMUAutoArm(void);
void SV_VMUAutoTick(void);
#endif
void SV_LoadVMU_f(void);
void SV_LoadVMUSim_f(void);
void SV_SaveVMU_f(void);
void SV_VMUPortUnit(int *port, int *unit);
void SV_VmuCheck_f(void);
void SV_VmuStat_f(void);
void SV_VmuInfo_f(void);
void SV_VmuDel_f(void);
void SV_VmuCopy_f(void);
int SV_VMURequiredBlocks(void);
qboolean SV_VMUCheckApply(void);
void SV_CreateBaseline(void);
void SV_VMUStashStore(void);
void SV_VMUStashWipe(void);
void SV_VMUAutoSpill(void);
void SV_VMUContinue_f(void);
void SV_VMUTransitFinished(void);
void SV_VMUSysClear(void);
void SV_VMUSysRefresh(void);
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
