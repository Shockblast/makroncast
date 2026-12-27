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
 * Item spawning.
 *
 * =======================================================================
 */

#include "header/local.h"
#include "savegame/tables/spawnfunc_decs.h"
#include "savegame/savegame_vmu.h"

typedef struct
{
	const char *name;
	void (*spawn)(edict_t *ent);
} spawn_t;

static spawn_t spawns[] = {
#include "savegame/tables/spawnfunc_list.h"
};

/*
 * Finds the spawn function for
 * the entity and calls it
 */
void
ED_CallSpawn(edict_t *ent)
{
	const spawn_t *s;
	gitem_t *item;
	int i;

	if (!ent)
	{
		return;
	}

	if (!ent->classname)
	{
		Com_Printf("%s: NULL classname\n", __func__);
		G_FreeEdict(ent);
		return;
	}

	/* check item spawn functions */
	for (i = 0, item = itemlist; i < itemlist_len; i++, item++)
	{
		if (!item->classname)
		{
			continue;
		}

		if (!strcmp(item->classname, ent->classname))
		{
			/* found it */
			SpawnItem(ent, item);
			return;
		}
	}

	/* check normal spawn functions */
	for (s = spawns; s->name; s++)
	{
		if (!strcmp(s->name, ent->classname))
		{
			/* found it */
			s->spawn(ent);
			return;
		}
	}

	Com_Printf("%s doesn't have a spawn function\n", ent->classname);
}

char *
ED_NewString(const char *string)
{
	char *newb, *new_p;
	size_t i, l;

	if (!string)
	{
		return NULL;
	}

	l = strlen(string) + 1;

	newb = GAME_LevelStringAlloc(l);
	if (!newb)
	{
		/* OOM here used to strcpy() into NULL (trap/hang on HW);
		   drop the map instead, like every other load failure. */
		GAME_Error("%s: out of memory (%zu bytes)", __func__, l);
	}

	new_p = newb;

	for (i = 0; i < l; i++)
	{
		if ((string[i] == '\\') && (i < l - 1))
		{
			i++;

			if (string[i] == 'n')
			{
				*new_p++ = '\n';
			}
			else
			{
				*new_p++ = '\\';
			}
		}
		else
		{
			*new_p++ = string[i];
		}
	}

	return newb;
}

/*
 * Takes a key/value pair and sets
 * the binary values in an edict
 */
static void
ED_ParseField(const char *key, const char *value, edict_t *ent)
{
	const field_t *f;
	void *b;
	vec_t *vec;
	int int_val;
	int i;

	if (!ent || !value || !key)
	{
		return;
	}

	f = FindSpawntempField(key);
	if (f)
	{
		b = (byte *)&st + f->ofs;
	}
	else
	{
		f = FindSpawnfield(key);
		if (!f)
		{
			Com_Printf("'%s' is not a field. Value is '%s'\n", key, value);
			return;
		}

		b = (byte *)ent + f->ofs;
	}

	switch (f->type)
	{
		case F_LSTRING:
			*(char **)b = ED_NewString(value);
			break;
		case F_VECTOR:
			vec = b;
			if (sscanf(value, "%f %f %f", &vec[0], &vec[1], &vec[2]) != 3)
			{
				Mem_Zero(vec, sizeof(vec3_t));
				Com_Printf("%s: entity %d: incomplete '%s' field\n",
					__func__, ent->s.number, f->name);
			}
			break;
		case F_INT:
			int_val = (int)strtol(value, (char **)NULL, 10);
			/* Not *(int *)b: F_INT also targets short/byte
			   fields (count, dmg, sounds), and a word store
			   to a 2-mod-4 offset traps on SH-4 (edict.count
			   sits at 2 mod 4 -- the train load freeze).
			   Byte-wise store is alignment-safe everywhere;
			   spawn parsing is not hot. It also keeps the
			   original semantics of spilling into padding
			   next to short fields, as on x86. */
			for (i = 0; i < (int)sizeof(int_val); i++)
				((byte *)b)[i] = ((byte *)&int_val)[i];
			break;
		case F_FLOAT:
			*(float *)b = (float)strtod(value, (char **)NULL);
			break;
		case F_ANGLEHACK:
			vec = b;
			vec[0] = 0;
			vec[1] = (vec_t)strtod(value, (char **)NULL);
			vec[2] = 0;
			break;
		case F_IGNORE:
			break;
		default:
			break;
	}
}

/*
 * Parses an edict out of the given string,
 * returning the new position. ed should be
 * a properly initialized empty edict.
 */
static char *
ED_ParseEdict(char *data, edict_t *ent)
{
	qboolean init;
	const char *prev_data;

	if (!ent)
	{
		return NULL;
	}

	init = false;
	prev_data = NULL;
	Mem_Zero(&st, sizeof(st));

	/* go through all the dictionary pairs */
	while (1)
	{
		const char *com_token;
		char keyname[256];

		/* Progress guard: COM_Parse always advances or ends the
		   buffer; a stuck pointer here means a corrupt entstring
		   copy would spin forever instead of dropping the map. */
		if (prev_data && (data == prev_data))
		{
			GAME_Error("%s: parser made no progress", __func__);
		}
		prev_data = data;

		/* parse key */
		com_token = COM_Parse(&data);

		if (com_token[0] == '}')
		{
			break;
		}

		if (!data)
		{
			GAME_Error("ED_ParseEntity: EOF without closing brace");
			break;
		}

		Q_strlcpy(keyname, com_token, sizeof(keyname));

		/* parse value */
		com_token = COM_Parse(&data);

		if (!data)
		{
			GAME_Error("%s: EOF without closing brace", __func__);
			break;
		}

		if (com_token[0] == '}')
		{
			GAME_Error("%s: closing brace without data", __func__);
			break;
		}

		init = true;

		/* keynames with a leading underscore are
		   used for utility comments, and are
		   immediately discarded by quake */
		if (keyname[0] == '_')
		{
			continue;
		}

		ED_ParseField(keyname, com_token, ent);
	}

	if (!init)
	{
		Mem_Zero(ent, sizeof(*ent));
	}

	return data;
}

/*
 * Chain together all entities with a matching team field.
 *
 * All but the first will have the FL_TEAMSLAVE flag set.
 * All but the last will have the teamchain field set to the next one
 */
static void
G_FindTeams(void)
{
	edict_t *e, *e2, *chain;
	int i, j;
	int c, c2;

	c = 0;
	c2 = 0;

	for (i = 1, e = g_edicts + i; i < num_edicts; i++, e++)
	{
		if (!e->inuse)
		{
			continue;
		}

		if (!e->team)
		{
			continue;
		}

		if (e->flags & FL_TEAMSLAVE)
		{
			continue;
		}

		chain = e;
		e->teammaster = e;
		c++;
		c2++;

		for (j = i + 1, e2 = e + 1; j < num_edicts; j++, e2++)
		{
			if (!e2->inuse)
			{
				continue;
			}

			if (!e2->team)
			{
				continue;
			}

			if (e2->flags & FL_TEAMSLAVE)
			{
				continue;
			}

			if (!strcmp(e->team, e2->team))
			{
				c2++;
				chain->teamchain = e2;
				e2->teammaster = e;
				chain = e2;
				e2->flags |= FL_TEAMSLAVE;
			}
		}
	}

	Com_Printf("%i teams with %i entities.\n", c, c2);
}

/*
 * Creates a server's entity / program execution context by
 * parsing textual entity definitions out of an ent file.
 */
void
SpawnEntities(const char *mapname, char *entities, const char *spawnpoint)
{
	edict_t *ent;
	int inhibit;
	int lumpidx;
	const char *com_token;
	int i;
	float skill_level;

	if (!mapname || !entities || !spawnpoint)
	{
		return;
	}

	skill_level = floor(skill->value);

	if (skill_level < 0)
	{
		skill_level = 0;
	}

	if (skill_level > 3)
	{
		skill_level = 3;
	}

	if (skill->value != skill_level)
	{
		Cvar_ForceSet("skill", va("%f", skill_level));
	}

	SaveClientData();

	GAME_FreeTags(TAG_LEVEL);

	/* VMU tracking: lump index per edict (lives with the level) */
	VMU_SpawnBegin();

	Mem_Zero(&level, sizeof(level));
	Mem_Zero(g_edicts, game.maxentities * sizeof(g_edicts[0]));
	G_ResetFreeLists();
	num_edicts = maxclients->value + 1;

	Q_strlcpy(level.mapname, mapname, sizeof(level.mapname));
	Q_strlcpy(game.spawnpoint, spawnpoint, sizeof(game.spawnpoint));

	/* set client fields on player ents */
	for (i = 0; i < game.maxclients; i++)
	{
		g_edicts[i + 1].client = game.clients + i;
	}

	ent = NULL;
	inhibit = 0;
	lumpidx = 0;

	/* parse ents */
	while (1)
	{
		/* parse the opening brace */
		com_token = COM_Parse(&entities);

		if (!entities)
		{
			break;
		}

		if (com_token[0] != '{')
		{
			GAME_Error("%s: found %s when expecting {", __func__, com_token);
			break;
		}

		if (!ent)
		{
			ent = g_edicts;
		}
		else
		{
			ent = G_Spawn();
		}

		entities = ED_ParseEdict(entities, ent);

		/* yet another map hack */
		if (!Q_stricmp(level.mapname, "command") &&
			!Q_stricmp(ent->classname, "trigger_once") &&
			!Q_stricmp(ent->model, "*27"))
		{
			ent->spawnflags &= ~SPAWNFLAG_NOT_HARD;
		}

		/* remove things (except the world) from
		   different skill levels or deathmatch */
		if (ent != g_edicts)
		{
			if (deathmatch->value)
			{
				if (ent->spawnflags & SPAWNFLAG_NOT_DEATHMATCH)
				{
					G_FreeEdict(ent);
					inhibit++;
					continue;
				}
			}
			else
			{
				if (((skill->value == SKILL_EASY) &&
					 (ent->spawnflags & SPAWNFLAG_NOT_EASY)) ||
					((skill->value == SKILL_MEDIUM) &&
					 (ent->spawnflags & SPAWNFLAG_NOT_MEDIUM)) ||
					(((skill->value == SKILL_HARD) ||
					  (skill->value == SKILL_HARDPLUS)) &&
					 (ent->spawnflags & SPAWNFLAG_NOT_HARD))
					)
				{
					G_FreeEdict(ent);
					inhibit++;
					continue;
				}
			}

			ent->spawnflags &=
				~(SPAWNFLAG_NOT_EASY | SPAWNFLAG_NOT_MEDIUM |
				  SPAWNFLAG_NOT_HARD |
				  SPAWNFLAG_NOT_COOP | SPAWNFLAG_NOT_DEATHMATCH);
		}

		ED_CallSpawn(ent);

		/* VMU tracking (live only; lump index is stable) */
		if (ent->inuse)
		{
			VMU_SpawnRecord((int)(ent - g_edicts), lumpidx,
				ent->classname, ent->spawnflags, ent->health);
		}

		lumpidx++;
	}

	/* in case the last entity in the entstring has spawntemp fields */
	Mem_Zero(&st, sizeof(st));

	Com_Printf("%i entities inhibited.\n", inhibit);

	G_FindTeams();

	PlayerTrail_Init();
}

/* =================================================================== */

static char *single_statusbar =
	"yb	-24 "

/* health */
	"xv	0 "
	"hnum "
	"xv	50 "
	"pic 0 "

/* ammo */
	"if 2 "
	"	xv	100 "
	"	anum "
	"	xv	150 "
	"	pic 2 "
	"endif "

/* armor */
	"if 4 "
	"	xv	200 "
	"	rnum "
	"	xv	250 "
	"	pic 4 "
	"endif "

/* selected item */
	"if 6 "
	"	xv	296 "
	"	pic 6 "
	"endif "

	"yb	-50 "

/* picked up item */
	"if 7 "
	"	xv	0 "
	"	pic 7 "
	"	xv	26 "
	"	yb	-42 "
	"	stat_string 8 "
	"	yb	-50 "
	"endif "

/* timer */
	"if 9 "
	"	xv	262 "
	"	num	2	10 "
	"	xv	296 "
	"	pic	9 "
	"endif "

/*  help / weapon icon */
	"if 11 "
	"	xv	148 "
	"	pic	11 "
	"endif "
;

static char *dm_statusbar =
	"yb	-24 "

/* health */
	"xv	0 "
	"hnum "
	"xv	50 "
	"pic 0 "

/* ammo */
	"if 2 "
	"	xv	100 "
	"	anum "
	"	xv	150 "
	"	pic 2 "
	"endif "

/* armor */
	"if 4 "
	"	xv	200 "
	"	rnum "
	"	xv	250 "
	"	pic 4 "
	"endif "

/* selected item */
	"if 6 "
	"	xv	296 "
	"	pic 6 "
	"endif "

	"yb	-50 "

/* picked up item */
	"if 7 "
	"	xv	0 "
	"	pic 7 "
	"	xv	26 "
	"	yb	-42 "
	"	stat_string 8 "
	"	yb	-50 "
	"endif "

/* timer */
	"if 9 "
	"	xv	246 "
	"	num	2	10 "
	"	xv	296 "
	"	pic	9 "
	"endif "

/* help / weapon icon */
	"if 11 "
	"	xv	148 "
	"	pic	11 "
	"endif "

/* frags */
	"xr	-50 "
	"yt 2 "
	"num 3 14 "

/* spectator */
	"if 17 "
	"xv 0 "
	"yb -58 "
	"string2 \"SPECTATOR MODE\" "
	"endif "

/* chase camera */
	"if 16 "
	"xv 0 "
	"yb -68 "
	"string \"Chasing\" "
	"xv 64 "
	"stat_string 16 "
	"endif "
;

/*QUAKED worldspawn (0 0 0) ?
 *
 * Only used for the world.
 *  "sky"       environment map name
 *  "skyaxis"	vector axis for rotating sky
 *  "skyrotate"	speed of rotation in degrees/second
 *  "sounds"	music cd track number
 *  "gravity"	800 is default gravity
 *  "message"	text to print at user logon
 */
void
SP_worldspawn(edict_t *ent)
{
	if (!ent)
	{
		return;
	}

	ent->movetype = MOVETYPE_PUSH;
	ent->solid = SOLID_BSP;
	ent->inuse = true; /* since the world doesn't use G_Spawn() */
	ent->s.modelindex = 1; /* world model is always index 1 */

	/* --------------- */

	/* reserve some spots for dead
	   player bodies for coop / deathmatch */
	InitBodyQue();

	/* set configstrings for items */
	SetItemNames();

	if (st.nextmap)
	{
		Q_strlcpy(level.nextmap, st.nextmap, sizeof(level.nextmap));
	}

	/* make some data visible to the server */
	if (ent->message && ent->message[0])
	{
		GAME_Configstring(CS_NAME, ent->message);
		Q_strlcpy(level.level_name, ent->message, sizeof(level.level_name));
	}
	else
	{
		Q_strlcpy(level.level_name, level.mapname, sizeof(level.level_name));
	}

	if (st.sky && st.sky[0])
	{
		GAME_Configstring(CS_SKY, st.sky);
	}
	else
	{
		GAME_Configstring(CS_SKY, "unit1_");
	}

	GAME_Configstring(CS_SKYROTATE, va("%f", st.skyrotate));

	GAME_Configstring(CS_SKYAXIS, va("%f %f %f",
				st.skyaxis[0], st.skyaxis[1], st.skyaxis[2]));

	if (st.music && st.music[0])
	{
		GAME_Configstring(CS_CDTRACK, st.music);
	}
	else
	{
		GAME_Configstring(CS_CDTRACK, va("%i", ent->sounds));
	}

	GAME_Configstring(CS_MAXCLIENTS, va("%i", (int)(maxclients->value)));

	/* status bar program */
	if (deathmatch->value)
	{
		GAME_Configstring(CS_STATUSBAR, dm_statusbar);
	}
	else
	{
		GAME_Configstring(CS_STATUSBAR, single_statusbar);
	}

	/* --------------- */

	/* help icon for statusbar */
	SV_ImageIndex("i_help");
	level.pic_health = SV_ImageIndex("i_health");
	SV_ImageIndex("help");
	SV_ImageIndex("field_3");

	if (!st.gravity)
	{
		Cvar_Set("sv_gravity", "800");
	}
	else
	{
		Cvar_Set("sv_gravity", st.gravity);
	}

	snd_fry = SV_SoundIndex("player/fry.wav"); /* standing in lava / slime */

	PrecacheItem(FindItem("Blaster"));

	SV_SoundIndex("player/lava1.wav");
	SV_SoundIndex("player/lava2.wav");

	SV_SoundIndex("misc/pc_up.wav");
	SV_SoundIndex("misc/talk1.wav");

	SV_SoundIndex("misc/udeath.wav");

	/* gibs */
	SV_SoundIndex("items/respawn1.wav");

	/* sexed sounds */
	SV_SoundIndex("*death1.wav");
	SV_SoundIndex("*death2.wav");
	SV_SoundIndex("*death3.wav");
	SV_SoundIndex("*death4.wav");
	SV_SoundIndex("*fall1.wav");
	SV_SoundIndex("*fall2.wav");
	SV_SoundIndex("*gurp1.wav"); /* drowning damage */
	SV_SoundIndex("*gurp2.wav");
	SV_SoundIndex("*jump1.wav"); /* player jump */
	SV_SoundIndex("*bump1.wav"); /* landing bump (g_land_sound) */
	SV_SoundIndex("*drown1.wav"); /* drowning death */
	SV_SoundIndex("*pain25_1.wav");
	SV_SoundIndex("*pain25_2.wav");
	SV_SoundIndex("*pain50_1.wav");
	SV_SoundIndex("*pain50_2.wav");
	SV_SoundIndex("*pain75_1.wav");
	SV_SoundIndex("*pain75_2.wav");
	SV_SoundIndex("*pain100_1.wav");
	SV_SoundIndex("*pain100_2.wav");

	/* sexed models: THIS ORDER MUST MATCH THE DEFINES IN g_local.h
	   you can add more, max 19 (pete change)these models are only
	   loaded in coop or deathmatch. not singleplayer. */
	if (coop->value || deathmatch->value)
	{
		SV_ModelIndex("#w_blaster.md2");
		SV_ModelIndex("#w_shotgun.md2");
		SV_ModelIndex("#w_sshotgun.md2");
		SV_ModelIndex("#w_machinegun.md2");
		SV_ModelIndex("#w_chaingun.md2");
		SV_ModelIndex("#a_grenades.md2");
		SV_ModelIndex("#w_glauncher.md2");
		SV_ModelIndex("#w_rlauncher.md2");
		SV_ModelIndex("#w_hyperblaster.md2");
		SV_ModelIndex("#w_railgun.md2");
		SV_ModelIndex("#w_bfg.md2");
	}

	/* ------------------- */

	SV_SoundIndex("player/gasp1.wav"); /* gasping for air */
	SV_SoundIndex("player/gasp2.wav"); /* head breaking surface, not gasping */

	SV_SoundIndex("player/watr_in.wav"); /* feet hitting water */
	SV_SoundIndex("player/watr_out.wav"); /* feet leaving water */

	SV_SoundIndex("player/watr_un.wav"); /* head going underwater */

	SV_SoundIndex("player/u_breath1.wav");
	SV_SoundIndex("player/u_breath2.wav");

	SV_SoundIndex("items/pkup.wav"); /* bonus item pickup */
	SV_SoundIndex("world/land.wav"); /* landing thud */
	SV_SoundIndex("misc/h2ohit1.wav"); /* landing splash */

	SV_SoundIndex("items/damage.wav");
	SV_SoundIndex("items/protect.wav");
	SV_SoundIndex("items/protect4.wav");
	SV_SoundIndex("weapons/noammo.wav");

	SV_SoundIndex("infantry/inflies1.wav");

	sm_meat_index = SV_ModelIndex("models/objects/gibs/sm_meat/tris.md2");
	SV_ModelIndex("models/objects/gibs/arm/tris.md2");
	SV_ModelIndex("models/objects/gibs/bone/tris.md2");
	SV_ModelIndex("models/objects/gibs/bone2/tris.md2");
	SV_ModelIndex("models/objects/gibs/chest/tris.md2");
	SV_ModelIndex("models/objects/gibs/skull/tris.md2");
	SV_ModelIndex("models/objects/gibs/head2/tris.md2");

	/* Setup light animation tables. 'a'
	   is total darkness, 'z' is doublebright. */

	/* 0 normal */
	GAME_Configstring(CS_LIGHTS + 0, "m");

	/* 1 FLICKER (first variety) */
	GAME_Configstring(CS_LIGHTS + 1, "mmnmmommommnonmmonqnmmo");

	/* 2 SLOW STRONG PULSE */
	GAME_Configstring(CS_LIGHTS + 2, "abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba");

	/* 3 CANDLE (first variety) */
	GAME_Configstring(CS_LIGHTS + 3, "mmmmmaaaaammmmmaaaaaabcdefgabcdefg");

	/* 4 FAST STROBE */
	GAME_Configstring(CS_LIGHTS + 4, "mamamamamama");

	/* 5 GENTLE PULSE 1 */
	GAME_Configstring(CS_LIGHTS + 5, "jklmnopqrstuvwxyzyxwvutsrqponmlkj");

	/* 6 FLICKER (second variety) */
	GAME_Configstring(CS_LIGHTS + 6, "nmonqnmomnmomomno");

	/* 7 CANDLE (second variety) */
	GAME_Configstring(CS_LIGHTS + 7, "mmmaaaabcdefgmmmmaaaammmaamm");

	/* 8 CANDLE (third variety) */
	GAME_Configstring(CS_LIGHTS + 8, "mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa");

	/* 9 SLOW STROBE (fourth variety) */
	GAME_Configstring(CS_LIGHTS + 9, "aaaaaaaazzzzzzzz");

	/* 10 FLUORESCENT FLICKER */
	GAME_Configstring(CS_LIGHTS + 10, "mmamammmmammamamaaamammma");

	/* 11 SLOW PULSE NOT FADE TO BLACK */
	GAME_Configstring(CS_LIGHTS + 11, "abcdefghijklmnopqrrqponmlkjihgfedcba");

	/* styles 32-62 are assigned by the light program for switchable lights */

	/* 63 testing */
	GAME_Configstring(CS_LIGHTS + 63, "a");
}
