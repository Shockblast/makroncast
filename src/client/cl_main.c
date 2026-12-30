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
 * This is the clients main loop as well as some miscelangelous utility
 * and support functions
 *
 * =======================================================================
 */

#include <errno.h>
#include "header/client.h"
#include "../backends/metrics/metrics_load.h"
#include "menu/header/local.h"
#include "input/header/input.h"

void CL_ForwardToServer_f(void);
void CL_Changing_f(void);
void CL_Reconnect_f(void);
void CL_Connect_f(void);
void CL_Rcon_f(void);
void CL_Packet_f(void);
void CL_CheckForResend(void);

client_static_t cls;
client_state_t cl;

centity_t *cl_entities;
int cl_numentities;

entity_state_t *cl_parse_entities;
static mem_buffer_t cl_parse_entities_buf = NULL;

/* Re-created lazily on each map (CL_ClearState). Lives in the managed heap
   (NOT the hunk): the hunk is Mem_ClearIsland'd per map, and cl_parse_entities
   is read every frame by the sound system (S_BuildSoundList) and the entity
   parser even across a live map transition - a stale pointer into reclaimed
   hunk memory crashed AL_AddLoopSounds on the 3rd map change. A heap buffer
   is never reclaimed, so the pointer stays valid for the whole session. */
static void
CL_EnsureParseEntitiesBuffer(void)
{
	if (!cl_parse_entities_buf) {
		size_t sz = MAX_PARSE_ENTITIES * sizeof(entity_state_t);
		cl_parse_entities_buf = Mem_BufferCreateDynamic(
									"cls_parse_entities",
									sz, sz,
									TAG_CLIENT
								);

		cl_parse_entities = Mem_BufferData(cl_parse_entities_buf);
		Mem_Zero(cl_parse_entities, sz);
	}
}

/*Evil hack against too many power screen and power
  shield impact sounds. For example if the player
  fires his shotgun onto a Brain. */
int num_power_sounds;

/* Used to communicate if we entered paused mode
   during server connect or if we were already in
   it. */
qboolean paused_at_load;

extern cvar_t *allow_download;
extern cvar_t *allow_download_players;
extern cvar_t *allow_download_models;
extern cvar_t *allow_download_sounds;
extern cvar_t *allow_download_maps;
extern cvar_t *s_updaterate;
extern cvar_t *timescale;

/* Session-lifetime entity table (managed heap, never reallocated).
   The old step-growth (Z_Realloc 704 -> 768 = ~215 KB contiguous) cannot be
   served by a fragmented 2.5 MB Dreamcast heap late-map: security spawns
   past edict 700 in the supertank event and the realloc returned NULL,
   installing garbage that read back as stable garbage prev.frame while the
   parse ring stayed sane. A single MAX_EDICTS table (1024 x 280 B = 280 KB)
   allocated once while the heap is fresh removes mid-map growth entirely;
   the server caps num_edicts at MAX_EDICTS so a compliant server can never
   overflow it. Out-of-range entnums take the existing dummy path. */
static mem_buffer_t cl_entities_buf = NULL;

static void
CL_EnsureEntitiesBuffer(void)
{
	if (!cl_entities_buf) {
		size_t sz = MAX_EDICTS * sizeof(centity_t);
		cl_entities_buf = Mem_BufferCreateDynamic(
									"cls_entities",
									sz, sz,
									TAG_CLIENT
								);

		cl_entities = Mem_BufferData(cl_entities_buf);
		Mem_Zero(cl_entities, sz);
	}
}

void
CL_ClearEntities(void)
{
	CL_EnsureEntitiesBuffer();

	if (cl_entities_buf)
	{
		Mem_Zero(cl_entities, MAX_EDICTS * sizeof(centity_t));
	}
	else
	{
		cl_entities = NULL;
	}

	cl_numentities = 0;
}

centity_t *
CL_AllocEntity(int entnum)
{
	CL_EnsureEntitiesBuffer();

	if (!cl_entities_buf || (entnum < 0) || (entnum >= MAX_EDICTS))
	{
		return NULL;
	}

	/* High-water mark only: storage is pre-zeroed, so unseen slots
	   already read as zero baselines (matching the server's zero/NULL
	   baseline for slots without SV_CreateBaseline data). */
	if (entnum >= cl_numentities)
	{
		cl_numentities = entnum + 1;
	}

	return &cl_entities[entnum];
}

/*
 * Returns max clients in the current session
 * Returns 1 if the value is bad (<= 0) or the configstring is blank
 */
int
CL_MaxClients(void)
{
	int i = 0;

	sscanf(cl.configstrings[CS_MAXCLIENTS], " %i ", &i);

	if (i > MAX_CLIENTS)
	{
		return MAX_CLIENTS;
	}

	return i <= 0 ? 1 : i;
}

/*
 * Dumps the current net message, prefixed by the length
 */
void
CL_WriteDemoMessage(void)
{
	int len, swlen;

	/* the first eight bytes are just packet sequencing stuff */
	len = net_message.cursize - 8;
	swlen = LittleLong(len);
	IO_FWrite(&swlen, 4, 1, cls.demofile);
	IO_FWrite(net_message.data + 8, len, 1, cls.demofile);
}

/*
 * stop recording a demo
 */
void
CL_Stop_f(void)
{
	int len;

	if (!cls.demorecording)
	{
		Com_Printf("Not recording a demo.\n");
		return;
	}

	len = -1;

	IO_FWrite(&len, 4, 1, cls.demofile);
	IO_FClose(cls.demofile);
	cls.demofile = NULL;
	cls.demorecording = false;
	Com_Printf("Stopped demo.\n");
}

/*
 * record <demoname>
 * Begins recording a demo from the current position
 */
static void
CL_Record_f(void)
{
	char name[MAX_OSPATH];
	byte buf_data[MAX_MSGLEN];
	sizebuf_t buf;
	int i;
	int len;
	entity_state_t *ent;

	if (Cmd_Argc() != 2)
	{
		Com_Printf("record <demoname>\n");
		return;
	}

	if (cls.demorecording)
	{
		Com_Printf("Already recording.\n");
		return;
	}

	if (cls.state != ca_active)
	{
		Com_Printf("You must be in a level to record.\n");
		return;
	}

	Com_sprintf(name, sizeof(name), "%s/demos/%s.dm2", FS_Gamedir(), Cmd_Argv(1));

	Com_Printf("recording to %s.\n", name);
	FS_CreatePath(name);
	cls.demofile = IO_FOpen(name, "wb");

	if (!cls.demofile)
	{
		Com_Printf("ERROR: couldn't open.\n");
		return;
	}

	cls.demorecording = true;

	/* don't start saving messages until a non-delta compressed message is received */
	cls.demowaiting = true;

	/* write out messages to hold the startup information */
	SZ_Init(&buf, buf_data, sizeof(buf_data));

	/* send the serverdata */
	MSG_WriteByte(&buf, svc_serverdata);
	MSG_WriteLong(&buf, PROTOCOL_VERSION);
	MSG_WriteLong(&buf, 0x10000 + cl.servercount);
	MSG_WriteByte(&buf, 1);  /* demos are always attract loops */
	MSG_WriteString(&buf, cl.gamedir);
	MSG_WriteShort(&buf, cl.playernum);

	MSG_WriteString(&buf, cl.configstrings[CS_NAME]);

	/* configstrings */
	for (i = 0; i < MAX_CONFIGSTRINGS; i++)
	{
		if (cl.configstrings[i][0])
		{
			if (buf.cursize + strlen(cl.configstrings[i]) + 32 > buf.maxsize)
			{
				len = LittleLong(buf.cursize);
				IO_FWrite(&len, 4, 1, cls.demofile);
				IO_FWrite(buf.data, buf.cursize, 1, cls.demofile);
				buf.cursize = 0;
			}

			MSG_WriteByte(&buf, svc_configstring);
			MSG_WriteConfigString(&buf, i, cl.configstrings[i]);
		}
	}

	/* baselines */
	for (i = 0; i < cl_numentities; i++)
	{
		ent = &cl_entities[i].baseline;

		if (!ent->modelindex)
		{
			continue;
		}

		if (buf.cursize + 64 > buf.maxsize)
		{
			len = LittleLong(buf.cursize);
			IO_FWrite(&len, 4, 1, cls.demofile);
			IO_FWrite(buf.data, buf.cursize, 1, cls.demofile);
			buf.cursize = 0;
		}

		MSG_WriteByte(&buf, svc_spawnbaseline);

		MSG_WriteDeltaEntity(NULL, &cl_entities[i].baseline,
				&buf, true, true);
	}

	MSG_WriteByte(&buf, svc_stufftext);

	MSG_WriteString(&buf, "precache\n");

	/* write it to the demo file */
	len = LittleLong(buf.cursize);
	IO_FWrite(&len, 4, 1, cls.demofile);
	IO_FWrite(buf.data, buf.cursize, 1, cls.demofile);
}

static void
CL_Setenv_f(void)
{
	int argc = Cmd_Argc();

	if (argc > 2)
	{
		char value[1000];
		int i;

		value[0] = 0;
		for (i = 2; i < argc; i++)
		{
			Q_strlcat(value, Cmd_Argv(i), sizeof(value));
			Q_strlcat(value, " ", sizeof(value));
		}

		if (Sys_SetEnv(Cmd_Argv(1), value))
		{
			Com_Printf("%s: setenv failed: %s\n",
				__func__, strerror(errno));
		}
	}

	else if (argc == 2)
	{
		const char *env = Sys_GetEnv(Cmd_Argv(1));

		if (env)
		{
			Com_Printf("%s=%s\n", Cmd_Argv(1), env);
		}

		else
		{
			Com_Printf("%s undefined\n", Cmd_Argv(1));
		}
	}
}

static void
CL_Pause_f(void)
{
	/* never pause in multiplayer */
	if ((Cvar_VariableValue("maxclients") > 1) || !Com_ServerState())
	{
		Cvar_SetValue("paused", 0);
		return;
	}

	Cvar_SetValue("paused", !cl_paused->value);

	if (Cvar_VariableValue("s_music_pausewithgame") == 1 &&
	    Music_Status() == PAUSE && cl_paused->value == 0)			/* play music */
	{
	    Cbuf_AddText("music toggle\n");
	}
	else if (Cvar_VariableValue("s_music_pausewithgame") == 1 &&
	    Music_Status() == PLAY && cl_paused->value == 1)			/* pause music */
	{
	    Cbuf_AddText("music toggle\n");
	}
}

void
CL_Quit_f(void)
{
	CL_Disconnect();
	Com_Quit();
}

void
CL_ClearState(void)
{
	cl.refresh_prepped = false;

	CL_ClearEffects();
	CL_ClearTEnts();

	SCR_StopCinematic();
	S_StopAllSounds();
	S_FreeAllSounds();

	extern void R_ClearMapBuffers(void);
	extern void R_FreeAllImages(void);
	R_FreeAllImages();
	R_ClearMapBuffers();
	Mod_FreeAll();

	/* wipe the entire cl structure */
	Mem_Zero(&cl, sizeof(cl));
	CL_ClearEntities();

	/* cls_parse_entities lives in the managed heap; ensure it exists before
	   the new map's entity states arrive (first map / cold path). */
	CL_EnsureParseEntitiesBuffer();

	SZ_Clear(&cls.netchan.message);
}

/*
 * Handle a reply from a ping
 */
void
CL_ParseStatusMessage(void)
{
	char *s;

	s = MSG_ReadString(&net_message);

	Com_Printf("%s\n", s);
	M_AddToServerList(net_from, s);
}

/*
 * Load or download any custom player skins and models
 */
static void
CL_Skins_f(void)
{
	int i;

	for (i = 0; i < MAX_CLIENTS; i++)
	{
		if (!cl.configstrings[CS_PLAYERSKINS + i][0])
		{
			continue;
		}

		Com_Printf("client %i: %s\n", i, cl.configstrings[CS_PLAYERSKINS + i]);

		SCR_UpdateScreen();

		IN_Update();  /* pump message loop */

		CL_ParseClientinfo(i);
	}
}

/* This fixes some problems with wrong tagged models and skins */
void
CL_FixUpGender(void)
{
	char *p;
	char sk[80];

	if (gender_auto->value)
	{
		if (gender->modified)
		{
			/* was set directly, don't override the user */
			gender->modified = false;
			return;
		}

		Q_strlcpy(sk, skin->string, sizeof(sk));

		if ((p = strchr(sk, '/')) != NULL)
		{
			*p = 0;
		}

		if ((Q_stricmp(sk, "male") == 0) || (Q_stricmp(sk, "cyborg") == 0))
		{
			Cvar_Set("gender", "male");
		}
		else if ((Q_stricmp(sk, "female") == 0) || (Q_stricmp(sk, "crackhor") == 0))
		{
			Cvar_Set("gender", "female");
		}
		else
		{
			Cvar_Set("gender", "none");
		}

		gender->modified = false;
	}
}

static void
CL_Userinfo_f(void)
{
	Com_Printf("User info settings:\n");
	Info_Print(Cvar_Userinfo());
}

/*
 * Restart the sound subsystem so it can pick up
 * new parameters and flush all sounds
 */
void
CL_Snd_Restart_f(void)
{
	/* Hold the music stream paused across the whole teardown/init/rescan;
	 * Music_RecoverState restores the track and Music_Resume starts it at
	 * the current s_music_volume. */
	Music_Suspend();

	Music_SaveState();

	S_Shutdown();
	S_Init();   /* Music_Init() re-scans and enables the track list */

	CL_RegisterSounds();

	Music_RecoverState();
	Music_Resume();
}

int precache_check;
int precache_spawncount;
int precache_tex;
int precache_model_skin;
byte *precache_model;

void CL_ResetPrecacheCheck (void)
{
	precache_check = CS_MODELS;

	if (precache_model)
	{
		FS_FreeFile(precache_model);
		precache_model = NULL;
	}

	precache_model_skin = 0;
}

/*
 * Drop all cached clipmodel pointers.
 *
 * map_cmodels is allocated from the hunk island, which is cleared by
 * CM_LoadMap. In a listen server the server and client share the same
 * island, so when the server loads a new level the client's model_clip
 * entries become dangling pointers before it processes the "changing"
 * broadcast. Called from the server path (SV_SpawnServer) right before
 * the island is cleared, so prediction safely skips brush models.
 */
void
CL_InvalidateClipModels(void)
{
	Mem_Zero(cl.model_clip, sizeof(cl.model_clip));
}

/*
 * Drop all cached renderer model pointers.
 *
 * Renderer model data is allocated from the hunk island, which is cleared
 * by CM_LoadMap. In a listen server the server and client share the same
 * island, so when the server loads a new level the client's model_draw
 * entries become dangling pointers before it processes the "changing"
 * broadcast. Drawing an entity with such a model_t (intact type, stale
 * extradata) can read garbage alias/brush headers and crash. Called from
 * the server path (SV_SpawnServer) right before the island is cleared,
 * so transition frames draw stale entities as NULL models instead.
 */
void
CL_InvalidateDrawModels(void)
{
	Mem_Zero(cl.model_draw, sizeof(cl.model_draw));
}

/*
 * The server will send this command right
 * before allowing the client into the server
 */
static void
CL_Precache_f(void)
{
#if ENABLE_METRICS
	/* Window start (single point: download resumes re-enter
	 * CL_RequestNextDownload directly and must NOT reset). Covers the
	 * skin-sniffing loop below, so phantom reads land in the table.
	 * MAP titular grows to include the precache loop itself. */
	MLOAD_Reset(cl.configstrings[CS_MODELS + 1]);
#endif
	/* Yet another hack to let old demos work */
	if (Cmd_Argc() < 2)
	{
		unsigned map_checksum;    /* for detecting cheater maps */

		/* Clear cached clipmodel pointers. CM_LoadMap allocates new
		   map_cmodels from the hunk island (Hunk_Alloc), which changes
		   address after Hunk_Clear(). Without this, model_clip entries
		   from the previous map become dangling pointers. */
		Mem_Zero(cl.model_clip, sizeof(cl.model_clip));
		CM_LoadMap(cl.configstrings[CS_MODELS + 1], true, &map_checksum);
		CL_RegisterSounds();
		CL_PrepRefresh();
		return;
	}

	precache_spawncount = (int)strtol(Cmd_Argv(1), (char **)NULL, 10);
	CL_ResetPrecacheCheck();

	CL_RequestNextDownload();
}

static void
CL_CurrentMap_f(void)
{
	Com_Printf("%s\n", cl.configstrings[CS_MODELS + 1]);
}

static void
CL_InitLocal(void)
{
	CL_EnsureParseEntitiesBuffer();

	cls.state = ca_disconnected;
	cls.realtime = Sys_Milliseconds();

	CL_InitInput();
	CL_Cvar_Init();

	/* register our commands */
	Cmd_AddCommand("cmd", CL_ForwardToServer_f);
	Cmd_AddCommand("pause", CL_Pause_f);
	Cmd_AddCommand("pingservers", CL_PingServers_f);
	Cmd_AddCommand("skins", CL_Skins_f);

	Cmd_AddCommand("userinfo", CL_Userinfo_f);
	Cmd_AddCommand("snd_restart", CL_Snd_Restart_f);

	Cmd_AddCommand("changing", CL_Changing_f);
	Cmd_AddCommand("disconnect", CL_Disconnect_f);
	Cmd_AddCommand("dumpcent", CL_DumpCent_f);
	Cmd_AddCommand("record", CL_Record_f);
	Cmd_AddCommand("stop", CL_Stop_f);

	Cmd_AddCommand("quit", CL_Quit_f);

	Cmd_AddCommand("connect", CL_Connect_f);
	Cmd_AddCommand("reconnect", CL_Reconnect_f);

	Cmd_AddCommand("rcon", CL_Rcon_f);
	Cmd_AddCommand("packet", CL_Packet_f);

	Cmd_AddCommand("setenv", CL_Setenv_f);

	Cmd_AddCommand("precache", CL_Precache_f);

	Cmd_AddCommand("download", CL_Download_f);

	Cmd_AddCommand("currentmap", CL_CurrentMap_f);

#if ENABLE_METRICS
	FrzReport_Init();
#endif

	/* forward to server commands
	 * the only thing this does is allow command completion
	 * to work -- all unknown commands are automatically
	 * forwarded to the server */
	Cmd_AddCommand("wave", NULL);
	Cmd_AddCommand("inven", NULL);
	Cmd_AddCommand("kill", NULL);
	Cmd_AddCommand("use", NULL);
	Cmd_AddCommand("drop", NULL);
	Cmd_AddCommand("say", NULL);
	Cmd_AddCommand("say_team", NULL);
	Cmd_AddCommand("info", NULL);
	Cmd_AddCommand("prog", NULL);
	Cmd_AddCommand("give", NULL);
	Cmd_AddCommand("god", NULL);
	Cmd_AddCommand("notarget", NULL);
	Cmd_AddCommand("noclip", NULL);
	Cmd_AddCommand("invuse", NULL);
	Cmd_AddCommand("invprev", NULL);
	Cmd_AddCommand("invnext", NULL);
	Cmd_AddCommand("invdrop", NULL);
	Cmd_AddCommand("weapnext", NULL);
	Cmd_AddCommand("weapprev", NULL);
	Cmd_AddCommand("listentities", NULL);
	Cmd_AddCommand("teleport", NULL);
	Cmd_AddCommand("spawnentity", NULL);
	Cmd_AddCommand("spawnonstart", NULL);
	Cmd_AddCommand("cycleweap", NULL);
}

/*
 * Writes key bindings and archived cvars to config.cfg
 */
void
CL_WriteConfiguration(void)
{
	FILE *f;
	char path[MAX_OSPATH];

	if (cls.state == ca_uninitialized)
	{
		return;
	}

	Com_sprintf(path, sizeof(path), "%s/config.cfg", FS_Gamedir());

	f = IO_FOpen(path, "w");

	if (!f)
	{
		Com_Printf("Couldn't write config.cfg.\n");
		return;
	}

	Q_FWritef(f, "// generated by quake, do not modify\n");

	Key_WriteBindings(f);

	IO_FFlush(f);
	IO_FClose(f);

	Cvar_WriteVariables(path);
}

typedef struct
{
	char *name;
	char *value;
	cvar_t *var;
} cheatvar_t;

cheatvar_t cheatvars[] = {
	{"timescale", "1"},
	{"timedemo", "0"},
	{"r_drawworld", "1"},
	{"cl_testlights", "0"},
	{"r_fullbright", "0"},
	{"gl_drawflat", "0"},
	{"paused", "0"},
	{"fixedtime", "0"},
	{"sw_draworder", "0"},
	{"r_lightmap", "0"},
	{"gl_saturatelighting", "0"},
	{"cl_kickangles", "1"},
	{"g_footsteps", "1"},
	{"g_step_wade", "1"},
	{"g_machinegun_norecoil", "0"},
	{"g_swap_speed", "1"},
	{NULL, NULL}
};

static int numcheatvars;
static unsigned int last_cheat_serial;
static char last_cheat_maxclients[16];

static void
CL_FixCvarCheats(void)
{
	int i;
	cheatvar_t *var;
	const char *maxclients;
	qboolean force;

	maxclients = cl.configstrings[CS_MAXCLIENTS];

	/* Fast path: exact "1" (how g_spawn writes single player) or blank. */
	if ((maxclients[0] == '1' && maxclients[1] == '\0') ||
		!maxclients[0])
	{
		/* Force a full pass if we later return to a multiplayer server. */
		last_cheat_maxclients[0] = '\0';
		return; /* single player can cheat  */
	}

	/* find all the cvars if we haven't done it yet */
	force = false;
	if (!numcheatvars)
	{
		while (cheatvars[numcheatvars].name)
		{
			cheatvars[numcheatvars].var = Cvar_Get(cheatvars[numcheatvars].name,
					cheatvars[numcheatvars].value, 0);
			numcheatvars++;
		}
		force = true;
	}

	/* No cvar or server-mode change since the last pass: nothing to do. */
	if (!force)
	{
		if (strncmp(maxclients, last_cheat_maxclients,
				sizeof(last_cheat_maxclients)) != 0)
		{
			force = true;
		}
		else if (cvar_change_serial == last_cheat_serial)
		{
			return;
		}
	}

	/* make sure they are all set to the proper values */
	for (i = 0, var = cheatvars; i < numcheatvars; i++, var++)
	{
		if (strcmp(var->var->string, var->value))
		{
			Cvar_Set(var->name, var->value);
		}
	}

	Q_strlcpy(last_cheat_maxclients, maxclients,
		sizeof(last_cheat_maxclients));
	last_cheat_serial = cvar_change_serial;
}

static void
CL_UpdateWindowedMouse(void)
{
	if (cls.disable_screen)
	{
		return;
	}

	if (cls.key_dest == key_menu || cls.key_dest == key_console ||
		(cls.key_dest == key_game && (cls.state != ca_active || !cl.refresh_prepped)))
	{
		if (windowed_mouse->value)
		{
			Cvar_SetValue("windowed_mouse", 0);
		}
	}
	else
	{
		if (!windowed_mouse->value)
		{
			Cvar_SetValue("windowed_mouse", 1);
		}
	}
}

void
CL_Frame(int packetdelta, int renderdelta, int timedelta, qboolean packetframe, qboolean renderframe)
{
	static int lasttimecalled;
	static int audio_acc = 0;
	float audio_rate;
	float ts;
#ifdef PLATFORM_DC
	qboolean vmu_lcd_session;
	qboolean vmu_lcd_show;
#endif

	// Dedicated?
	if (dedicated->value)
	{
		return;
	}

	if (renderframe) {
		for (int i = 0; i < 3; i++) {
			if (cl.viewangles[i] != cl.viewangles[i]) {
				cl.viewangles[i] = 0;
			}
		}
	}

	// Calculate simulation time. nframetime drives cmd->msec
	// (player movement integration), so it must follow the same
	// scaled clock as the server: packetdelta is real time, and
	// with timescale != 1 the world would otherwise outrun (or
	// underrun) the player while everything else speeds up.
	// yquake2 scales usec up front; here the split accumulators
	// keep packetdelta real, so scale here. The 0.5 s cap below
	// stays as hitch protection, now on scaled time.
	ts = (timescale && (timescale->value > 0.0f)) ?
		timescale->value : 1.0f;
	cls.nframetime = (packetdelta / 1000000.0f) * ts;
	cls.rframetime = renderdelta / 1000000.0f;
	cls.realtime = curtime;
	cl.time += timedelta / 1000;
	Metrics_Begin("CL_Frame");

	// Don't extrapolate too far ahead.
	if (cls.nframetime > 0.5f)
	{
		cls.nframetime = 0.5f;
	}

	if (cls.rframetime > 0.5f)
	{
		cls.rframetime = 0.5f;
	}

	// if in the debugger last frame, don't timeout.
	if (timedelta > 5000000)
	{
		cls.netchan.last_received = Sys_Milliseconds();
	}

	// Reset power shield / power screen sound counter.
	num_power_sounds = 0;

	if (!cl_timedemo->value)
	{
		// Don't throttle too much when connecting / loading.
		if ((cls.state == ca_connected) && (packetdelta > 100000))
		{
			packetframe = true;
		}
	}

	// Run HTTP downloads more often while connecting.
#ifdef USE_CURL
	if (cls.state == ca_connected)
	{
		CL_RunHTTPDownloads();
	}
#endif

	// Update input stuff.
	if (packetframe || renderframe)
	{
		CL_ReadPackets();
		CL_UpdateWindowedMouse();
		IN_Update();
		Cbuf_Execute();
		CL_FixCvarCheats();

		if (cls.state > ca_connecting)
		{
			CL_RefreshCmd();
		}
		else
		{
			CL_RefreshMove();
		}
	}

	if (cls.forcePacket || userinfo_modified)
	{
		packetframe = true;
		cls.forcePacket = false;
	}

	if (packetframe)
	{
		CL_SendCmd();
		CL_CheckForResend();

		// Run HTTP downloads during game.
#ifdef USE_CURL
		CL_RunHTTPDownloads();
#endif
	}

	if (renderframe)
	{
		VID_CheckChanges();
		CL_PredictMovement();

		if (!cl.refresh_prepped && (cls.state == ca_active))
		{
			CL_PrepRefresh();
		}

#ifdef DEBUG_BUILD
		Cvar_CheckIntegrity();
		Cmd_CheckIntegrity();
#endif

		/* update the screen */
		if (host_speeds->value)
		{
			time_before_ref = Sys_Milliseconds();
		}

		SCR_UpdateScreen();

#ifdef PLATFORM_DC
		/* VMU LCD: animated m_cursor frames during gameplay/demos; the
		 * default idle scrolling Quake II wordmark plays whenever no
		 * gameplay screen is active (menus, console, loading, other
		 * cinematics). Assets are loaded on demand, never embedded. */
		vmu_lcd_session = (cls.state == ca_active) &&
			cl.refresh_prepped &&
			(cl.cinematictime <= 0) &&
			!SCR_RoqPlaying();
		vmu_lcd_show = vmu_lcd_session &&
			(cls.key_dest == key_game) &&
			!cls.disable_screen;
		FS_VMU_LCDUpdate(vmu_lcd_session, vmu_lcd_show, cls.realtime);
#endif

#ifdef DEBUG_BUILD
		Cvar_CheckIntegrity();
		Cmd_CheckIntegrity();
#endif

		if (host_speeds->value)
		{
			time_after_ref = Sys_Milliseconds();
		}

		/* update audio (rate-capped: per-update AL traffic scales
		   with the render rate, but the AICA command drain does not.
		   s_updaterate bounds S_Update calls per second; 0 or
		   negative means every renderframe, like before) */
		audio_rate = (s_updaterate && s_updaterate->value > 0.0f) ?
			s_updaterate->value : 0.0f;
		audio_acc += renderdelta;

		if (audio_rate <= 0.0f || audio_acc >= (int)(1000000.0f / audio_rate))
		{
			Metrics_Begin("S_Update");
			S_Update(cl.refdef.vieworg, cl.v_forward, cl.v_right, cl.v_up);
			Metrics_End();   /* S_Update */
			audio_acc = 0;
		}

		/* advance local effects for next frame */
		CL_RunDLights();
		CL_RunLightStyles();
		SCR_RunCinematic();

#ifdef DEBUG_BUILD
		Cvar_CheckIntegrity();
		Cmd_CheckIntegrity();
		Mem_CheckAllGuards();
#endif

		SCR_RunConsole();

		/* Update framecounter */
		cls.framecount++;

		if (log_stats->value)
		{
			if (cls.state == ca_active)
			{
				if (!lasttimecalled)
				{
					lasttimecalled = Sys_Milliseconds();

					if (log_stats_file)
					{
						Q_FWritef(log_stats_file, "0\n");
					}
				}

				else
				{
					int now = Sys_Milliseconds();

					if (log_stats_file)
					{
						Q_FWritef(log_stats_file, "%d\n", now - lasttimecalled);
					}

					lasttimecalled = now;
		}
	}
	}
	}
	Metrics_End();
}

void
CL_Init(void)
{
	if (dedicated->value)
	{
		return; /* nothing running on the client */
	}

	/* all archived variables will now be loaded */
	Con_Init();

	S_Init();

	SCR_Init();

	VID_Init();

	IN_Init();

	V_Init();

	net_message.data = net_message_buffer;

	net_message.maxsize = sizeof(net_message_buffer);

	M_Init();

#ifdef USE_CURL
	CL_InitHTTPDownloads();
#endif

	cls.disable_screen = true; /* don't draw yet */

	CL_InitLocal();

	Cbuf_Execute();

	Key_ReadConsoleHistory();
}

void
CL_Shutdown(void)
{
	static qboolean isdown = false;

	if (isdown)
	{
		printf("recursive shutdown\n");
		return;
	}

	isdown = true;

#ifdef USE_CURL
	CL_HTTP_Cleanup(true);
#endif

	UI_Shutdown();

	CL_WriteConfiguration();

	Key_WriteConsoleHistory();

	Music_Stop();

	S_Shutdown();
	IN_Shutdown();
	VID_Shutdown();

	CL_ClearEntities();
	Mods_NamesFinish();
}
