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
 * Server startup.
 *
 * =======================================================================
 */

#include "header/server.h"
#include "../game/header/game_links.h"
#include <limits.h>

#ifndef DEDICATED_ONLY
extern void CL_InvalidateClipModels(void);
extern void CL_InvalidateDrawModels(void);
#endif

/* initialize the entities array to at least this many entities */
#define ALLOC_ENTITIES_MIN 32

/* Same fixed-step growth as the client's CL_AllocEntity: caps slack at
   STEP-1 baseline slots instead of nearly 50% with power-of-two doubling. */
#define SV_BASELINE_ALLOC_STEP 64
#define MAX_SV_ENTNUM SHRT_MAX

void SV_ClearBaselines(void);

server_static_t svs; /* persistant server info */
server_t sv; /* local server */

static entity_state_t *
SV_AllocBaseline(int entnum)
{
	int cap;
	entity_state_t *nb;

	if ((entnum < 0) || (entnum > MAX_SV_ENTNUM))
	{
		return NULL;
	}

	if (entnum >= sv.numbaselines)
	{
		int need = entnum + 1;
		int old = sv.numbaselines;

		if (need <= ALLOC_ENTITIES_MIN)
		{
			cap = ALLOC_ENTITIES_MIN;
		}
		else
		{
			cap = ((need + SV_BASELINE_ALLOC_STEP - 1) / SV_BASELINE_ALLOC_STEP) * SV_BASELINE_ALLOC_STEP;
		}

		nb = Z_Realloc(sv.baselines, cap * sizeof(entity_state_t));
		if (!nb)
		{
			/* Growth failed (fragmented zone after a prior map):
			 * keep the old block and capacity. Entities at or
			 * past the old cap get no baseline (SV_EmitPacketEntities
			 * falls back to a NULL base); assigning NULL here made
			 * capture/send operate on NULL+i*84 -- garbage slots,
			 * garbage entnums, illegible client stream. */
			if (entnum < sv.numbaselines && sv.baselines)
				return &sv.baselines[entnum];
			return NULL;
		}
		sv.baselines = nb;

		/* Zero the fresh tail: slots never assigned by SV_CreateBaseline
		   (gaps free at level start, edicts spawned mid-game) must read
		   as a zero baseline, matching the client's zeroed baseline and
		   the NULL-base path in SV_EmitPacketEntities. Unzeroed heap
		   here makes the server send diffs against garbage, which the
		   client then merges onto its own (different) garbage.
		   memset, not Mem_Zero: the SQ zero path (shz_memset8) leaves
		   stale D-cache lines on this slot range after a restart, so
		   uncaptured slots read back the previous occupant's floats
		   (garbage entnums -> illegible baselines on map restart). */
		memset(&sv.baselines[old], 0, (cap - old) * sizeof(entity_state_t));
		sv.numbaselines = cap;
	}

	return &sv.baselines[entnum];
}

static int
SV_FindIndex(const char *name, int start, int max, qboolean create)
{
	size_t len, space;
	int i;

	if (!name || !name[0])
	{
		return 0;
	}

	for (i = 1; i < max && sv.configstrings[start + i][0]; i++)
	{
		if (!strcmp(sv.configstrings[start + i], name))
		{
			return i;
		}
	}

	if (!create)
	{
		return 0;
	}

	if (i == max)
	{
		if (!StringList_IsInList(&sv.configstrings_overflow, name))
		{
			if (sv.state != ss_loading)
			{
				Com_Printf("Failed to load %s: configstrings overflowed\n", name);
			}

			StringList_Add(&sv.configstrings_overflow, name);
		}

		return 0;
	}

	space = sizeof(sv.configstrings[start + i]);
	len = Q_strlcpy(sv.configstrings[start + i], name, space);

	if (len >= space)
	{
		sv.configstrings[start + i][0] = '\0';

		if (!StringList_IsInList(&sv.configstrings_overflow, name))
		{
			if (sv.state != ss_loading)
			{
				Com_Printf("Failed to load %s: configstring too long: " YQ2_COM_PRIdS " > " YQ2_COM_PRIdS "\n",
					name, len, space - 1);
			}

			StringList_Add(&sv.configstrings_overflow, name);
		}

		return 0;
	}

	if (sv.state != ss_loading)
	{
		/* send the update to everyone */
		MSG_WriteChar(&sv.multicast, svc_configstring);
		MSG_WriteConfigString(&sv.multicast, start + i, name);
		SV_Multicast(vec3_origin, MULTICAST_ALL_R);
	}

	return i;
}

int
SV_ModelIndex(const char *name)
{
	return SV_FindIndex(name, CS_MODELS, MAX_MODELS, true);
}

int
SV_SoundIndex(const char *name)
{
	return SV_FindIndex(name, CS_SOUNDS, MAX_SOUNDS, true);
}

int
SV_ImageIndex(const char *name)
{
	return SV_FindIndex(name, CS_IMAGES, MAX_IMAGES, true);
}

/*
 * Entity baselines are used to compress the update messages
 * to the clients -- only the fields that differ from the
 * baseline will be transmitted
 */
static void
SV_CreateBaseline(void)
{
	entity_state_t *es;
	edict_t *svent;
	int entnum;
	int last = 0;

	/* Find the highest slot that will get a baseline, then reserve the
	   range in a single allocation. Growing per entity reallocated and
	   re-zeroed the array every 64 slots during map load, which is slow
	   and fragments the tight managed heap. */
	for (entnum = 1; entnum < num_edicts; entnum++)
	{
		svent = EDICT_NUM(entnum);

		if (!svent->inuse)
		{
			continue;
		}

		if (!svent->s.modelindex && !svent->s.sound &&
			!svent->s.effects)
		{
			continue;
		}

		last = entnum;
	}

	if (last > 0)
	{
		SV_AllocBaseline(last);
	}

	for (entnum = 1; entnum < num_edicts; entnum++)
	{
		svent = EDICT_NUM(entnum);

		if (!svent->inuse)
		{
			continue;
		}

		if (!svent->s.modelindex && !svent->s.sound && !svent->s.effects)
		{
			continue;
		}

		svent->s.number = entnum;

		/* take current state as baseline */
		VectorCopy(svent->s.origin, svent->s.old_origin);

		es = SV_AllocBaseline(entnum);
		if (es)
		{
			*es = svent->s;
		}
	}
}

static void
SV_CheckForSavegame(qboolean isautosave)
{
#ifdef USE_CLASSIC_SAVES
	char name[MAX_OSPATH];
	FILE *f;
	int i;
#endif

	if (sv_noreload->value)
	{
		return;
	}

	if (Cvar_VariableValue("deathmatch"))
	{
		return;
	}

	/* VMU: aplica pendiente/backtrack y refresca el AUTO.
	   Goes before the classic .sav (which returns when there is no .sav).
	   Si la VMU reclamó el spawn, la vía clásica se salta: su
	   ClearWorld borraría el mundo recién restaurado. */
	if (SV_VMU_PostSpawn())
	{
		return;
	}

#ifdef USE_CLASSIC_SAVES

	Com_sprintf(name, sizeof(name), "%s/save/current/%s.sav",
			FS_Gamedir(), sv.name);
	f = Q_fopen(name, "rb");

	if (!f)
	{
		return; /* no savegame */
	}

	fclose(f);

	SV_ClearWorld();

	/* get configstrings and areaportals */
	SV_ReadLevelFile();

	if (!sv.loadgame || (sv.loadgame && isautosave))
	{
		/* coming back to a level after being in a different
		   level, so run it for ten seconds */
		server_state_t previousState;

		previousState = sv.state;
		sv.state = ss_loading;

		for (i = 0; i < 100; i++)
		{
			G_RunFrame();
		}

		sv.state = previousState;
	}
#endif

	/* A classic restore carries a raw ps.gunindex from the file; if the
	   model table precached in a different order than at save time, the
	   index points at another model (e.g. armor rendered as the view
	   weapon). Recompute it from pers like PutClientInServer does.
	   Idempotent + null-safe: also fine (no-op) on VMU/fresh paths. */
	G_RefreshViewGunindex();
}

/*
 * Change the server to a new map, taking all connected
 * clients along with it.
 */
static void
SV_SpawnServer(char *server, char *spawnpoint, server_state_t serverstate,
		qboolean attractloop, qboolean loadgame, qboolean isautosave)
{
	int i;
	unsigned checksum;

	if (attractloop)
	{
		Cvar_Set("paused", "0");
	}

	Com_Printf("------- server initialization ------\n");
	Com_DPrintf("SpawnServer: %s\n", server);

	if (sv.demofile)
	{
		FS_FCloseFile(sv.demofile);
	}

	svs.spawncount++; /* any partially connected client will be restarted */
	sv.state = ss_dead;
	Com_SetServerState(sv.state);

	/* wipe the entire per-level structure */
	StringList_Free(&sv.configstrings_overflow);
	SV_ClearBaselines();
	Mem_Zero(&sv, sizeof(sv));
	svs.realtime = 0;
	sv.loadgame = loadgame;
	sv.attractloop = attractloop;

	/* save name for levels that don't set message */
	strcpy(sv.configstrings[CS_NAME], server);

	if (Cvar_VariableValue("deathmatch"))
	{
		sprintf(sv.configstrings[CS_AIRACCEL], "%g", sv_airaccelerate->value);
		pm_airaccelerate = sv_airaccelerate->value;
	}
	else
	{
		strcpy(sv.configstrings[CS_AIRACCEL], "0");
		pm_airaccelerate = 0;
	}

	SZ_Init(&sv.multicast, sv.multicast_buf, sizeof(sv.multicast_buf));

	strcpy(sv.name, server);

	/* leave slots at start for clients only */
	for (i = 0; i < maxclients->value; i++)
	{
		/* needs to reconnect */
		if (svs.clients[i].state > cs_connected)
		{
			svs.clients[i].state = cs_connected;
		}

		svs.clients[i].lastframe = -1;
		svs.clients[i].cached_framenum = -1;
	}

	sv.time = 1000;

	strcpy(sv.name, server);
	strcpy(sv.configstrings[CS_NAME], server);

#ifndef DEDICATED_ONLY
	/* The listen client shares our hunk island: CM_LoadMap below clears
	   it, invalidating the client's cached model_clip pointers. Drop them
	   before the island is cleared so prediction skips brush models. */
	CL_InvalidateClipModels();
	/* Same hazard for the renderer: model_draw entries become dangling
	   when the island is cleared. Drop them too so transition frames
	   never draw a stale model_t with dangling extradata. */
	CL_InvalidateDrawModels();
#endif

	if (serverstate != ss_game)
	{
		/* Cinematic / pic / demo server: no real map spawns here, so the game
		   level data of the map being exited (ai_data, move_data, spawn
		   strings, TAG_LEVEL) would otherwise stay in the zone until the NEXT
		   real map's SpawnEntities frees it - right through the cinematic
		   playback. Free it now so the cinematic's ~2 MB of frames/decode
		   buffers have the reclaimed space (frees ~50-200 KB). */
		GAME_FreeTags(TAG_LEVEL);
		sv.models[1] = CM_LoadMap("", false, &checksum); /* no real map */
	}
	else
	{
		Com_sprintf(sv.configstrings[CS_MODELS + 1],
				sizeof(sv.configstrings[CS_MODELS + 1]), "maps/%s.bsp", server);
		sv.models[1] = CM_LoadMap(sv.configstrings[CS_MODELS + 1],
				false, &checksum);
	}

#ifndef DEDICATED_ONLY
	Frz_StatusReport("collision_done", server);
#endif

	Com_sprintf(sv.configstrings[CS_MAPCHECKSUM],
			sizeof(sv.configstrings[CS_MAPCHECKSUM]),
			"%i", checksum);

	/* clear physics interaction links */
	SV_ClearWorld();

	if (CM_NumInlineModels() > MAX_MODELS)
	{
		Com_Printf("SV_SpawnServer: map has %i inline models, only %i supported\n",
				CM_NumInlineModels(), MAX_MODELS);
	}

	for (i = 1; i < CM_NumInlineModels() && i < MAX_MODELS - 1; i++)
	{
		Com_sprintf(sv.configstrings[CS_MODELS + 1 + i],
				sizeof(sv.configstrings[CS_MODELS + 1 + i]),
				"*%i", i);
		sv.models[i + 1] = CM_InlineModel(sv.configstrings[CS_MODELS + 1 + i]);
	}

#ifndef DEDICATED_ONLY
	Frz_StatusReport("clear_done", server);
#endif

	/* spawn the rest of the entities on the map */
	sv.state = ss_loading;
	Com_SetServerState(sv.state);

	/* load and spawn all other entities */
	SpawnEntities(sv.name, CM_EntityString(), spawnpoint);

#ifndef DEDICATED_ONLY
	Frz_StatusReport("spawn_done", server);
#endif

	/* run two frames to allow everything to settle */
	G_RunFrame();
	G_RunFrame();

	/* verify game didn't clobber important stuff */
	if ((int)checksum !=
		(int)strtol(sv.configstrings[CS_MAPCHECKSUM], (char **)NULL, 10))
	{
		Com_Error(ERR_DROP, "Game DLL corrupted server configstrings");
	}

	/* all precaches are complete */
	sv.state = serverstate;
	Com_SetServerState(sv.state);

	/* create a baseline for more efficient communications */
	SV_CreateBaseline();

	/* check for a savegame */
	SV_CheckForSavegame(isautosave);

	/* set serverinfo variable */
	Cvar_FullSet("mapname", sv.name, CVAR_SERVERINFO | CVAR_NOSET);

	/* Map fully spawned (runs on the game thread): sample the
	   game-stack high-water and the KOS sbrk peak at the deepest
	   load point of the session. */
	MEM_GameStackNote();
	MEM_KOSSbrkHighWater();

	Com_Printf("------------------------------------\n\n");
}

/*
 * A brand new game has been started
 */
static void
SV_ClearGamemodeCvar(char *name, char *msg, int flags)
{
	Cvar_FullSet(name, "0", flags);

	strcat(msg, name);
	strcat(msg, " ");
}

static int
SV_ChooseGamemode(void)
{
	char msg[32], *choice;
	int gamemode;

	*msg = 0;

	if (Cvar_VariableValue("deathmatch"))
	{
		if (Cvar_VariableValue("coop"))
		{
			SV_ClearGamemodeCvar("coop", msg, CVAR_SERVERINFO | CVAR_LATCH);
		}

		if (Cvar_VariableValue("singleplayer"))
		{
			SV_ClearGamemodeCvar("singleplayer", msg, 0);
		}

		choice = "deathmatch";
		gamemode = GAMEMODE_DM;
	}
	else if (Cvar_VariableValue("coop"))
	{
		if (Cvar_VariableValue("singleplayer"))
		{
			SV_ClearGamemodeCvar("singleplayer", msg, 0);
		}

		choice = "coop";
		gamemode = GAMEMODE_COOP;
	}
	else
	{
		if (dedicated->value && !Cvar_VariableValue("singleplayer"))
		{
			Cvar_FullSet("deathmatch", "1", CVAR_SERVERINFO | CVAR_LATCH);

			choice = "deathmatch";
			gamemode = GAMEMODE_DM;
		}
		else
		{
			Cvar_FullSet("singleplayer", "1", CVAR_SERVERINFO | CVAR_LATCH);

			choice = "singleplayer";
			gamemode = GAMEMODE_SP;
		}
	}

	if (*msg)
	{
		Com_Printf("Gamemode ambiguity: Chose: %s, ignored: %s\n", choice, msg);
	}

	return gamemode;
}

void
SV_InitGame(void)
{
	int i, gamemode;
	char idmaster[32];

	if (svs.initialized)
	{
		/* cause any connected clients to reconnect */
		SV_Shutdown("Server restarted\n", true);
	}

#ifndef DEDICATED_ONLY
	else
	{
		/* make sure the client is down */
		CL_Drop();
		SCR_BeginLoadingPlaque();
	}
#endif

	/* get any latched variable changes (maxclients, etc) */
	Cvar_GetLatchedVars();

	svs.initialized = true;

	gamemode = SV_ChooseGamemode();

	/* init clients */
	if (gamemode == GAMEMODE_DM)
	{
		if (maxclients->value <= 1)
		{
			Cvar_FullSet("maxclients", "8", CVAR_SERVERINFO | CVAR_LATCH);
		}

		/* Always clamp after the default above: on Dreamcast
		 * MAX_CLIENTS is 4, so a SP->DM start must not stay at 8
		 * (svs.clients/client_entities and client arrays are sized
		 * for MAX_CLIENTS). */
		if (maxclients->value > MAX_CLIENTS)
		{
			Cvar_FullSet("maxclients", va("%i", MAX_CLIENTS), CVAR_SERVERINFO | CVAR_LATCH);
		}
	}
	else if (gamemode == GAMEMODE_COOP)
	{
		if ((maxclients->value <= 1) || (maxclients->value > 4))
		{
			Cvar_FullSet("maxclients", "4", CVAR_SERVERINFO | CVAR_LATCH);
		}
	}
	else /* non-deathmatch, non-coop is one player */
	{
		Cvar_FullSet("maxclients", "1", CVAR_SERVERINFO | CVAR_LATCH);
	}

	/* maxclients is a float cvar: reject fractional values so the
	   allocation size and all int loop bounds agree. */
	if (maxclients->value != (float)(int)maxclients->value)
	{
		Cvar_FullSet("maxclients", va("%i", (int)maxclients->value),
			CVAR_SERVERINFO | CVAR_LATCH);
	}

	svs.gamemode = gamemode;
	svs.spawncount = randk();
	svs.clients = Z_TagMalloc(sizeof(client_t) * (int)maxclients->value, TAG_CLIENT);
	svs.num_client_entities = (int)(maxclients->value * UPDATE_BACKUP * 64);
	svs.client_entities = Z_TagMalloc(sizeof(entity_state_t) * svs.num_client_entities, TAG_CLIENT);

	if (!svs.clients || !svs.client_entities)
	{
		Com_Error(ERR_FATAL, "%s: out of memory for server state", __func__);
	}

	/* memset, not MEM_Zero: the SQ zero path can leave stale D-cache
	 * lines on reused slot ranges after a server/map restart. */
	memset(svs.clients, 0, sizeof(client_t) * (int)maxclients->value);

	/* Same stale-D-cache hazard as sv.baselines (SV_AllocBaseline):
	 * garbage entity_state_t numbers here desync the client's
	 * packet-entity stream (CL_ParsePacketEntities: bad entity). */
	memset(svs.client_entities, 0, sizeof(entity_state_t) * svs.num_client_entities);
	svs.next_client_entities = 0;

	/* init network stuff */
	if (dedicated->value)
	{
		if (gamemode == GAMEMODE_SP)
		{
			NET_Config(true);
		}
		else
		{
			NET_Config((maxclients->value > 1));
		}
	}
	else
	{
		NET_Config((maxclients->value > 1));
	}

	/* heartbeats will always be sent to the id master */
	svs.last_heartbeat = -99999; /* send immediately */
	Com_sprintf(idmaster, sizeof(idmaster), "192.246.40.37:%i", PORT_MASTER);
	NET_StringToAdr(idmaster, &master_adr[0]);

	/* init game */
	SV_InitGameProgs();

	for (i = 0; i < maxclients->value; i++)
	{
		CLNUM_EDICT(i)->s.number = i + 1;
		svs.clients[i].cached_framenum = -1;
		Mem_Zero(&svs.clients[i].lastcmd, sizeof(svs.clients[i].lastcmd));
	}
}

/*
 * the full syntax is:
 *
 * map [*]<map>$<startspot>+<nextserver>
 *
 * command from the console or progs.
 * Map can also be a.cin, .pcx, or .dm2 file
 * Nextserver is used to allow a cinematic to play, then proceed to
 * another level:
 *
 *  map tram.cin+jail_e3
 */
void
SV_Map(qboolean attractloop, char *levelstring, qboolean loadgame, qboolean isautosave)
{
	char level[MAX_QPATH];
	char *ch;
	size_t l;
	char spawnpoint[MAX_QPATH];
	const char *ext;

	sv.loadgame = loadgame;
	sv.attractloop = attractloop;

	if ((sv.state == ss_dead) && !sv.loadgame)
	{
		SV_InitGame(); /* the game is just starting */
	}

	if (!levelstring || (strlen(levelstring) >= sizeof(level)))
	{
		Com_Printf("%s: map name too long\n", __func__);
		return;
	}

	Q_strlcpy(level, levelstring, sizeof(level));

	/* if there is a + in the map, set nextserver to the remainder */
	ch = strstr(level, "+");

	if (ch)
	{
		*ch = 0;
		Cvar_Set("nextserver", va("gamemap \"%s\"", ch + 1));
	}
	else
	{
		// use next demo command if list of map commands as empty
		Cvar_Set("nextserver", (char*)Cvar_VariableString("nextdemo"));
		// and cleanup nextdemo
		Cvar_Set("nextdemo", "");
	}

	/* hack for end game screen in coop mode */
	if (Cvar_VariableValue("coop") && !Q_stricmp(level, "victory.pcx"))
	{
		Cvar_Set("nextserver", "gamemap \"*base1\"");
	}

	/* if there is a $, use the remainder as a spawnpoint */
	ch = strstr(level, "$");

	if (ch)
	{
		*ch = 0;
		Q_strlcpy(spawnpoint, ch + 1, sizeof(spawnpoint));
	}
	else
	{
		spawnpoint[0] = 0;
	}

	/* skip the end-of-unit flag if necessary */
	l = strlen(level);

	if (level[0] == '*')
	{
		Mem_Move(level, level + 1, l);
		--l;
	}

	ext = (l <= 4) ? NULL : level + l - 4;

#ifndef DEDICATED_ONLY
	Frz_StatusReport("load_start", level);
#endif

	if (ext && !strcmp(ext, ".cin"))
	{
#ifndef DEDICATED_ONLY
		SCR_BeginLoadingPlaque(); /* for local system */
#endif
		SV_BroadcastCommand("changing\n");
		SV_SpawnServer(level, spawnpoint, ss_cinematic, attractloop, loadgame, isautosave);
	}
	else if (ext && !strcmp(ext, ".dm2"))
	{
#ifndef DEDICATED_ONLY
		SCR_BeginLoadingPlaque(); /* for local system */
#endif
		SV_BroadcastCommand("changing\n");
		SV_SpawnServer(level, spawnpoint, ss_demo, attractloop, loadgame, isautosave);
	}
	else if (ext && (!strcmp(ext, ".pcx") ||
					!strcmp(ext, ".jpg") ||
					!strcmp(ext, ".png")))
	{
#ifndef DEDICATED_ONLY
		SCR_BeginLoadingPlaque(); /* for local system */
#endif
		SV_BroadcastCommand("changing\n");
		SV_SpawnServer(level, spawnpoint, ss_pic, attractloop, loadgame, isautosave);
	}
	else
	{
#ifndef DEDICATED_ONLY
		SCR_BeginLoadingPlaque(); /* for local system */
#endif
		SV_BroadcastCommand("changing\n");

		/* for some reason calling send messages here causes a lengthy reconnect delay */
		if (!(SV_Optimizations() & OPTIMIZE_RECONNECT))
		{
			SV_SendClientMessages();
			SV_SendPrepClientMessages();
		}

		SV_SpawnServer(level, spawnpoint, ss_game, attractloop, loadgame, isautosave);
		Cbuf_CopyToDefer();
	}

#ifndef DEDICATED_ONLY
	Frz_StatusReport("load_end", level);
#endif

	SV_BroadcastCommand("reconnect\n");
}

