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
 * Server commands received by clients. There are only two ways on which
 * those can be received. Typed via stdin into the server console or via
 * a network / internal communication datagram.
 *
 * =======================================================================
 */

#include "header/server.h"

/*
 * Specify a list of master servers
 */
static void
SV_SetMaster_f(void)
{
	int i, slot;

	/* only dedicated servers send heartbeats */
	if (!dedicated->value)
	{
		Com_Printf("Only dedicated servers use masters.\n");
		return;
	}

	/* make sure the server is listed public */
	Cvar_Set("public", "1");

	for (i = 1; i < MAX_MASTERS; i++)
	{
		Mem_Zero(&master_adr[i], sizeof(master_adr[i]));
	}

	slot = 1; /* slot 0 will always contain the id master */

	for (i = 1; i < Cmd_Argc(); i++)
	{
		if (slot == MAX_MASTERS)
		{
			break;
		}

		if (!NET_StringToAdr(Cmd_Argv(i), &master_adr[slot]))
		{
			Com_Printf("Bad address: %s\n", Cmd_Argv(i));
			continue;
		}

		if (master_adr[slot].port == 0)
		{
			master_adr[slot].port = BigShort(PORT_MASTER);
		}

		Com_Printf("Master server at %s\n", NET_AdrToString(master_adr[slot]));

		Com_Printf("Sending a ping.\n");

		Netchan_OutOfBandPrint(NS_SERVER, master_adr[slot], "ping");

		slot++;
	}

	svs.last_heartbeat = -9999999;
}

/*
 * Sets sv_client and sv_player to the player with idnum Cmd_Argv(1)
 */
static qboolean
SV_SetPlayer(void)
{
	client_t *cl;
	int i;
	int idnum;
	char *s;

	if (Cmd_Argc() < 2)
	{
		return false;
	}

	s = Cmd_Argv(1);

	/* numeric values are just slot numbers */
	if ((s[0] >= '0') && (s[0] <= '9'))
	{
		idnum = (int)strtol(Cmd_Argv(1), (char **)NULL, 10);

		if ((idnum < 0) || (idnum >= maxclients->value))
		{
			Com_Printf("Bad client slot: %i\n", idnum);
			return false;
		}

		sv_client = &svs.clients[idnum];
		sv_player = CL_EDICT(sv_client);

		if (!sv_client->state)
		{
			Com_Printf("Client %i is not active\n", idnum);
			return false;
		}

		return true;
	}

	/* check for a name match */
	for (i = 0, cl = svs.clients; i < maxclients->value; i++, cl++)
	{
		if (!cl->state)
		{
			continue;
		}

		if (!strcmp(cl->name, s))
		{
			sv_client = cl;
			sv_player = CL_EDICT(cl);
			return true;
		}
	}

	Com_Printf("Userid %s is not on the server\n", s);
	return false;
}

/*
 * Puts the server in demo mode on a specific map/cinematic
 */
static void
SV_DemoMap_f(void)
{
	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: demomap <demoname.dm2>\n");
		return;
	}

	SV_Map(true, Cmd_Argv(1), false, false);
}

/*
 * Saves the state of the map just being exited and goes to a new map.
 *
 * If the initial character of the map string is '*', the next map is
 * in a new unit, so the current savegame directory is cleared of
 * map files.
 *
 * Example:
 *   inter.cin+jail
 *
 * Clears the archived maps, plays the inter.cin cinematic, then
 * goes to map jail.bsp.
 */
static void
SV_GameMap_f(void)
{
	char *map, mapvalue[MAX_QPATH];
	char mapPath[MAX_QPATH];
	fileHandle_t f = -1;
	const char *realMapPath;
	char *dot, *slash;
	qboolean haveStar;
	qboolean gotName = false;
	int opened = -1;
#ifdef USE_CLASSIC_SAVES
	int i;
	edict_t *clent;
#endif

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: gamemap <map>\n");
		return;
	}

	if (strlen(Cmd_Argv(1)) >= sizeof(mapvalue))
	{
		Com_Printf("gamemap is too long\n");
		return;
	}

	Com_DPrintf("%s(%s)\n", __func__, Cmd_Argv(1));

	/* mapvalue must be set before any use (OnGameMap reads it) */
	Q_strlcpy(mapvalue, Cmd_Argv(1), sizeof(mapvalue));

#ifdef USE_CLASSIC_SAVES
	FS_CreatePath(va("%s/save/current/", FS_Gamedir()));
#endif

	/* VMU: stash on same unit, wipe on new one */
	SV_VMU_OnGameMap(mapvalue);

	/* check for clearing the current savegame */
	map = mapvalue;

	if (map[0] == '*')
	{
#ifdef USE_CLASSIC_SAVES
		/* wipe all the *.sav files */
		SV_WipeSavegame("current");
#endif
	}
	else
	{
#ifdef USE_CLASSIC_SAVES
		/* save the map just exited (classic .sav snapshot;
		   compiled out on VMU-only builds) */
		if (sv.state == ss_game)
		{
			bitlist_t savedInuse[BITLIST_SIZE(MAX_CLIENTS)];

			/* clear all the client inuse flags before saving so that
			   when the level is re-entered, the clients will spawn
			   at spawn points instead of occupying body shells */
			Mem_Zero(savedInuse, sizeof(savedInuse));

			for (i = 0; i < maxclients->value; i++)
			{
				clent = CLNUM_EDICT(i);

				if (clent->inuse)
				{
					BITLIST_SET(savedInuse, i);
				}

				clent->inuse = false;
			}

			SV_WriteLevelFile();

			/* we must restore these for clients to transfer over correctly */
			for (i = 0; i < maxclients->value; i++)
			{
				CLNUM_EDICT(i)->inuse =
					BITLIST_ISSET(savedInuse, i) ? true : false;
			}
		}
#endif
	}

	// it's possible to start a map with the wrong case, e.g. "/map BASE1"
	// (even though the mapfile is maps/base1.bsp)
	// however, that will screw up the corresponding savegame (for going back to last map)
	// which will then be called baseq2/save/bla/BASE1.sav - because when going back to the
	// map from base2 it will look for .../base1.sav
	// so try to fix the mapname here
	// NOTE: does not properly handle all variations like base2$base1 and whatever else we forgot
	//       but so far we haven't run into problems with that anyway
	haveStar = (map[0] == '*');
	Com_sprintf(mapPath, sizeof(mapPath), "maps/%s.bsp",
		haveStar ? map + 1 : map);

	if (FS_FOpenFile(mapPath, &f, false) >= 0)
	{
		opened = 0;
	}
	else
	{
		/* Dreamcast ships maps only as MCBSP containers. */
		Com_sprintf(mapPath, sizeof(mapPath), "maps/%s.mcbsp",
			haveStar ? map + 1 : map);
		if (FS_FOpenFile(mapPath, &f, false) >= 0)
		{
			opened = 1;
		}
	}

	if (opened >= 0)
	{
		realMapPath = FS_GetFilenameForHandle(f);

		if (realMapPath)
		{
			Q_strlcpy(mapPath, realMapPath, sizeof(mapPath));
			gotName = true;
		}

		FS_FCloseFile(f);

		if (gotName)
		{
			dot = strrchr(mapPath, '.');
			if (dot)
			{
				*dot = '\0';
			}

			slash = strrchr(mapPath, '/');
			if (slash)
			{
				if (haveStar)
				{
					*slash = '*'; /* replace '/' by '*' */
					map = slash;
				}
				else
				{
					map = slash + 1;
				}
			}
		}
	}

	/* start up the next map */
	SV_Map(false, map, false, false);

	/* archive server state */
	Q_strlcpy(svs.mapcmd, map, sizeof(svs.mapcmd));

#ifdef USE_CLASSIC_SAVES
	/* copy off the level to the autosave slot */
	if (!dedicated->value)
	{
		SV_WriteServerFile(true);
		SV_CopySaveGame("current", "save0");
	}
#endif
}

/*
 * Goes directly to a given map without any savegame archiving.
 * For development work
 */
static void
SV_Map_f(void)
{
	char *map;
	char expanded[MAX_QPATH];

	if (Cmd_Argc() != 2)
	{
		Com_Printf("USAGE: map <mapname>\n");
		return;
	}

	/* if not a pcx, demo, or cinematic, check to make sure the level exists */
	map = Cmd_Argv(1);

	if (strlen(map) >= MAX_QPATH)
	{
		Com_Printf("Map name too long.\n");
		return;
	}

	if (!strstr(map, ".") && !strstr(map, "$") && (*map != '*'))
	{
		Com_sprintf(expanded, sizeof(expanded), "maps/%s.bsp", map);

		if (FS_LoadFile(expanded, NULL) == -1)
		{
			Com_Printf("Can't find %s\n", expanded);
			return;
		}
	}

	sv.state = ss_dead; /* don't save current level when changing */
#ifdef USE_CLASSIC_SAVES
	SV_WipeSavegame("current");
#endif
	SV_VMU_OnFreshMap();
	SV_GameMap_f();
}

static void
SV_ListMapPattern(const char *pattern)
{
	char **userMapNames;
	int nUserMaps = 0;
	int i;
	char *mapName, *lastsep;

	userMapNames = FS_ListFiles2(pattern, &nUserMaps, 0, 0);

	if (!userMapNames)
	{
		return;
	}

	for (i = 0; i < nUserMaps - 1; i++)
	{
		if ((lastsep = strrchr(userMapNames[i], '/')))
		{
			mapName = lastsep + 1;
		}
		else
		{
			mapName = userMapNames[i];
		}

		mapName = strtok(mapName, ".");

		Com_Printf("%s\n", mapName);
	}

	FS_FreeList(userMapNames, nUserMaps);
}

/*
 * Lists available maps for user to load.
 */
static void
SV_ListMaps_f(void)
{
	Com_Printf("\n");
	SV_ListMapPattern("maps/*.bsp");
	SV_ListMapPattern("maps/*.mcbsp");
}

/*
 * Kick a user off of the server
 */
static void
SV_Kick_f(void)
{
	if (!svs.initialized)
	{
		Com_Printf("No server running.\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: kick <userid>\n");
		return;
	}

	if (!SV_SetPlayer())
	{
		return;
	}

	if ((sv_client->state == cs_spawned) && *sv_client->name)
	{
		SV_BroadcastPrintf(PRINT_HIGH, "%s was kicked\n", sv_client->name);
	}

	/* print directly, because the dropped client
	   won't get the SV_BroadcastPrintf message */
	SV_ClientPrintf(sv_client, PRINT_HIGH, "You were kicked from the game\n");
	SV_DropClient(sv_client);
	sv_client->lastmessage = svs.realtime; /* min case there is a funny zombie */
}

static void
SV_Status_f(void)
{
	int i, j;
	int l;
	client_t *cl;
	char *s;
	int ping;

	if (!svs.clients)
	{
		Com_Printf("No server running.\n");
		return;
	}

	Com_Printf("map              : %s\n", sv.name);

	Com_Printf("num score ping name            lastmsg address               qport \n");
	Com_Printf("--- ----- ---- --------------- ------- --------------------- ------\n");

	for (i = 0, cl = svs.clients; i < maxclients->value; i++, cl++)
	{
		if (!cl->state)
		{
			continue;
		}

		Com_Printf("%2i ", i);
		Com_Printf("%5i ", CL_EDICT(cl)->client->ps.stats[STAT_FRAGS]);

		if (cl->state == cs_connected)
		{
			Com_Printf("CNCT ");
		}
		else if (cl->state == cs_zombie)
		{
			Com_Printf("ZMBI ");
		}
		else
		{
			ping = cl->ping < 9999 ? cl->ping : 9999;
			Com_Printf("%4i ", ping);
		}

		Com_Printf("%s", cl->name);
		l = 16 - (int)strlen(cl->name);

		for (j = 0; j < l; j++)
		{
			Com_Printf(" ");
		}

		Com_Printf("%7i ", svs.realtime - cl->lastmessage);

		s = NET_AdrToString(cl->netchan.remote_address);
		Com_Printf("%s", s);
		l = 22 - (int)strlen(s);

		for (j = 0; j < l; j++)
		{
			Com_Printf(" ");
		}

		Com_Printf("%5i", cl->netchan.qport);

		Com_Printf("\n");
	}

	Com_Printf("\n");
}

static void
SV_ConSay_f(void)
{
	client_t *client;
	int j;
	char *p;
	char text[1024];

	if (Cmd_Argc() < 2)
	{
		return;
	}

	if (!svs.initialized)
	{
		Com_Printf("No server running.\n");
		return;
	}

	Q_strlcpy(text, "console: ", sizeof(text));
	p = Cmd_Args();

	if (*p == '"')
	{
		p++;
		p[strlen(p) - 1] = 0;
	}

	Q_strlcat(text, p, sizeof(text));

	for (j = 0, client = svs.clients; j < maxclients->value; j++, client++)
	{
		if (client->state != cs_spawned)
		{
			continue;
		}

		SV_ClientPrintf(client, PRINT_CHAT, "%s\n", text);
	}
}

static void
SV_Heartbeat_f(void)
{
	svs.last_heartbeat = -9999999;
}

/*
 * Examine or change the serverinfo string
 */
static void
SV_Serverinfo_f(void)
{
	Com_Printf("Server info settings:\n");
	Info_Print(Cvar_Serverinfo());
}

/*
 * Examine all a users info strings
 */
static void
SV_DumpUser_f(void)
{
	if (!svs.initialized)
	{
		Com_Printf("No server running.\n");
		return;
	}

	if (Cmd_Argc() != 2)
	{
		Com_Printf("Usage: dumpuser <userid>\n");
		return;
	}

	if (!SV_SetPlayer())
	{
		return;
	}

	Com_Printf("userinfo\n");
	Com_Printf("--------\n");
	Info_Print(sv_client->userinfo);
}

/*
 * Begins server demo recording.  Every entity and every message will be
 * recorded, but no playerinfo will be stored.  Primarily for demo merging.
 */
static void
SV_ServerRecord_f(void)
{
	char name[MAX_OSPATH];
	static mem_buffer_t rec_hdr_buf_handle = NULL;
	byte *buf_data;
	sizebuf_t buf;
	int len;
	int i;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("serverrecord <demoname>\n");
		return;
	}

	if (svs.demofile)
	{
		Com_Printf("Already recording.\n");
		return;
	}

	if (sv.state != ss_game)
	{
		Com_Printf("You must be in a level to record.\n");
		return;
	}

	if (strstr(Cmd_Argv(1), "..") ||
		strstr(Cmd_Argv(1), "/") ||
		strstr(Cmd_Argv(1), "\\"))
	{
		Com_Printf("Illegal filename.\n");
		return;
	}

	/* open the demo file */
	Com_sprintf(name, sizeof(name), "%s/demos/%s.dm2", FS_Gamedir(), Cmd_Argv(1));

	Com_Printf("recording to %s.\n", name);
	FS_CreatePath(name);
	svs.demofile = IO_FOpen(name, "wb");

	if (!svs.demofile)
	{
		Com_Printf("ERROR: couldn't open.\n");
		return;
	}

	/* setup a buffer to catch all multicasts */
	SZ_Init(&svs.demo_multicast, svs.demo_multicast_buf,
			sizeof(svs.demo_multicast_buf));

	if (!rec_hdr_buf_handle)
		rec_hdr_buf_handle = Mem_BufferCreateDynamic("sv_rec_hdr", 32768, 0, TAG_TEMP);
	buf_data = Mem_BufferData(rec_hdr_buf_handle);

	/* write a single giant fake message with all the startup info */
	SZ_Init(&buf, buf_data, 32768);

	/* serverdata needs to go over for all types of servers
	   to make sure the protocol is right, and to set the gamedir */
	MSG_WriteByte(&buf, svc_serverdata);
	MSG_WriteLong(&buf, PROTOCOL_VERSION);
	MSG_WriteLong(&buf, svs.spawncount);

	/* 2 means server demo */
	MSG_WriteByte(&buf, 2);   /* demos are always attract loops */
	MSG_WriteString(&buf, (char *)Cvar_VariableString("gamedir"));
	MSG_WriteShort(&buf, -1);

	/* send full levelname */
	MSG_WriteString(&buf, sv.configstrings[CS_NAME]);

	for (i = 0; i < MAX_CONFIGSTRINGS; i++)
	{
		if (sv.configstrings[i][0])
		{
			MSG_WriteByte(&buf, svc_configstring);
			MSG_WriteConfigString(&buf, i, sv.configstrings[i]);

			if (buf.cursize + 67 >= buf.maxsize)
			{
				Com_Printf("not enough buffer space available.\n");
				IO_FClose(svs.demofile);
				svs.demofile = NULL;
				return;
			}
		}
	}

	/* write it to the demo file */
	Com_DPrintf("signon message length: %i\n", buf.cursize);
	len = LittleLong(buf.cursize);
	IO_FWrite(&len, 4, 1, svs.demofile);
	IO_FWrite(buf.data, buf.cursize, 1, svs.demofile);
}

/*
 * Ends server demo recording
 */
static void
SV_ServerStop_f(void)
{
	if (!svs.demofile)
	{
		Com_Printf("Not doing a serverrecord.\n");
		return;
	}

	IO_FClose(svs.demofile);
	svs.demofile = NULL;
	Com_Printf("Recording completed.\n");
}

/*
 * Kick everyone off, possibly in preparation for a new game
 */
static void
SV_KillServer_f(void)
{
	if (!svs.initialized)
	{
		return;
	}

	SV_Shutdown("Server was killed.\n", false);
	NET_Config(false);   /* close network sockets */
}

/*
 * Fallback when a dedicated server boots with no + commands
 * (frame.c). No map was requested, so there is nothing to start:
 * say so instead of "Unknown command".
 */
static void
SV_DedicatedStart_f(void)
{
	Com_Printf("Dedicated server running, use 'map <mapname>' to start.\n");
}

/*
 * Let the game dll handle a command
 */
static void
SV_ServerCommand_f(void)
{
	if (!SV_GameIsLoaded())
	{
		Com_Printf("No game loaded.\n");
		return;
	}

	ServerCommand();
}

static void
SV_Gamemode_f(void)
{
	int none;
	char *arg;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("gamemode dm, coop or sp\ngamemode ? to print current info\n");
		return;
	}

	arg = Cmd_Argv(1);

	if (*arg == '?')
	{
		none = 1;

		if (Cvar_VariableValue("deathmatch"))
		{
			Com_Printf("dm ");
			none = 0;
		}

		if (Cvar_VariableValue("coop"))
		{
			Com_Printf("coop ");
			none = 0;
		}

		if (Cvar_VariableValue("singleplayer"))
		{
			Com_Printf("sp ");
			none = 0;
		}

		if (none)
		{
			Com_Printf("none\n");
		}
		else
		{
			Com_Printf("\n");
		}

		return;
	}

	if (strcmp(arg, "dm") == 0)
	{
		Cvar_Set("deathmatch", "1");
		Cvar_Set("coop", "0");
		Cvar_Set("singleplayer", "0");
	}
	else if (strcmp(arg, "coop") == 0)
	{
		Cvar_Set("deathmatch", "0");
		Cvar_Set("coop", "1");
		Cvar_Set("singleplayer", "0");
	}
	else if (strcmp(arg, "sp") == 0)
	{
		Cvar_Set("deathmatch", "0");
		Cvar_Set("coop", "0");
		Cvar_Set("singleplayer", "1");
	}
	else
	{
		Com_Printf("unknown gamemode: '%s'\nspecify dm, coop or sp\n", arg);
	}
}

/*
 * Dev-only entity inspector: dumps the server-side state of one edict.
 * Pair with the client-side "dumpcent <n>" to compare both ends of the
 * same entity (origin/model/frames server vs client). Zero impact on
 * release (plain console command).
 */
static void
SV_DumpEdict_f(void)
{
	int n;
	edict_t *e;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("usage: dumpent <edictnum>\n");
		return;
	}

	n = (int)strtol(Cmd_Argv(1), NULL, 10);

	if ((n < 0) || (n >= num_edicts))
	{
		Com_Printf("dumpent: %d out of range (0..%d)\n", n, num_edicts - 1);
		return;
	}

	e = EDICT_NUM(n);
	Com_Printf("edict %d: inuse=%d modelindex=%d frame=%d "
		"effects=0x%x solid=%d svflags=0x%x linkcount=%d\n",
		n, e->inuse,
		e->s.modelindex, e->s.frame, e->s.effects,
		e->solid, e->svflags, e->linkcount);
	Com_Printf("    origin (%.0f %.0f %.0f) angles (%.0f %.0f %.0f) "
		"mins (%.0f %.0f %.0f) maxs (%.0f %.0f %.0f)\n",
		e->s.origin[0], e->s.origin[1], e->s.origin[2],
		e->s.angles[0], e->s.angles[1], e->s.angles[2],
		e->mins[0], e->mins[1], e->mins[2],
		e->maxs[0], e->maxs[1], e->maxs[2]);
}

/* Read-only server-edict sanity sweep. The client already warns about
 * garbage frame at draw time (R_CullAliasModel "no such frame"); this
 * tells whether the garbage originates in the server edicts (hunk,
 * no canaries: invisible to mem_check) or downstream in client
 * parse/merge. Only server-visible fields are touched (the game-side
 * tail of edict_t is opaque here). Legit frames are small ints;
 * abs() > 100000 (or modelindex outside MAX_MODELS) is corruption. */
static void
SV_CheckEdicts_f(void)
{
	int n, bad = 0, shown = 0;
	edict_t *e;

	for (n = 0; n < num_edicts; n++)
	{
		int badframe, badmodel, badorg;
		e = EDICT_NUM(n);
		if (!e->inuse)
			continue;
		badframe = (e->s.frame < 0 || e->s.frame > 100000);
		badmodel = (e->s.modelindex < 0 || e->s.modelindex >= MAX_MODELS);
		badorg = (fabsf(e->s.origin[0]) > 65536.0f ||
			fabsf(e->s.origin[1]) > 65536.0f ||
			fabsf(e->s.origin[2]) > 65536.0f);
		if (!(badframe || badmodel || badorg))
			continue;
		bad++;
		if (shown < 10)
		{
			shown++;
			Com_Printf("edict %d: modelindex=%d frame=%d "
				"origin=(%.0f %.0f %.0f)\n",
				n, e->s.modelindex, e->s.frame,
				e->s.origin[0], e->s.origin[1], e->s.origin[2]);
		}
	}

	Com_Printf("sv_check_edicts: %d bad edict(s) of %d\n", bad, num_edicts);
}

void
SV_InitOperatorCommands(void)
{
	/* VMU card selector (ports A-D, expansion units 1-2; the menus
	   offer the same set, default A1). Archived: it survives restarts. */
	Cvar_Get("vmu_port", "a1", CVAR_ARCHIVE);

	Cmd_AddCommand("gamemode", SV_Gamemode_f);
	Cmd_AddCommand("dumpent", SV_DumpEdict_f);
	Cmd_AddCommand("sv_check_edicts", SV_CheckEdicts_f);

	Cmd_AddCommand("heartbeat", SV_Heartbeat_f);
	Cmd_AddCommand("kick", SV_Kick_f);
	Cmd_AddCommand("status", SV_Status_f);
	Cmd_AddCommand("serverinfo", SV_Serverinfo_f);
	Cmd_AddCommand("dumpuser", SV_DumpUser_f);

	Cmd_AddCommand("map", SV_Map_f);
	Cmd_AddCommand("listmaps", SV_ListMaps_f);
	Cmd_AddCommand("demomap", SV_DemoMap_f);
	Cmd_AddCommand("gamemap", SV_GameMap_f);
	Cmd_AddCommand("setmaster", SV_SetMaster_f);

	if (dedicated->value)
	{
		Cmd_AddCommand("say", SV_ConSay_f);
	}

	Cmd_AddCommand("serverrecord", SV_ServerRecord_f);
	Cmd_AddCommand("serverstop", SV_ServerStop_f);

	Cmd_AddCommand("save", SV_Savegame_f);
	Cmd_AddCommand("load", SV_Loadgame_f);
	Cmd_AddCommand("savevmu", SV_SaveVMU_f);
	Cmd_AddCommand("loadvmu", SV_LoadVMU_f);
	Cmd_AddCommand("vmu_check", SV_CheckVMU_f);
	Cmd_AddCommand("vmu_stat", SV_StatVMU_f);
	Cmd_AddCommand("vmu_audit", SV_AuditVMU_f);
	Cmd_AddCommand("vmu_selftest", SV_SelfTestVMU_f);
	Cmd_AddCommand("menu_vmu_refresh", SV_VMURefresh_f);
	Cmd_AddCommand("vmu_dir", SV_VMUDir_f);
	Cmd_AddCommand("vmu_continue", SV_VMUContinue_f);
	Cmd_AddCommand("vmu_finished", SV_FinishVMU_f);
	Cmd_AddCommand("vmu_del", SV_DelVMU_f);

	Cmd_AddCommand("killserver", SV_KillServer_f);

	Cmd_AddCommand("dedicated_start", SV_DedicatedStart_f);

	Cmd_AddCommand("sv", SV_ServerCommand_f);
}

