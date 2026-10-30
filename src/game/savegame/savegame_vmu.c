/*
 * Copyright (C) 1997-2001 Id Software, Inc.
 * Copyright (C) 2011 Knightmare
 * Copyright (C) 2011 Yamagi Burmeister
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
 * MKV1 shared state: spawn-index map, pre-spawn latch,
 * autosave flag, live census.
 *
 * Split from savegame.c (MKV1 VMU checkpoint block).
 *
 * =======================================================================
 */

#include "../../common/header/common.h" // YQ2ARCH
#include "../../common/header/vmu.h"
#include "../header/local.h"
#include "savegame_vmu.h"

/* MKV1 VMU checkpoint builder                                 */
/*                                                             */
/* Builds the portable single-map snapshot described in        */
/* common/header/vmu.h from live game state. No FILE I/O here: */
/* the caller owns the buffer (zone, TAG_SAVEGAME) and decides */
/* where the bytes go (VMU file, sidecar, ...).                */
/* ========================================================== */

/* never freed by tag wipes: explicit lifecycle (Begin/Free) */
static uint16_t *vmu_spawn_idx = NULL;	/* [edictnum] -> lump idx */
static uint8_t *vmu_spawn_class = NULL;	/* [lumpidx] -> VMU_CLS_* */
static int vmu_spawn_count = 0;			/* lump entities seen */
static int vmu_spawn_max = 0;			/* edict slots covered */

void
VMU_SpawnBegin(void)
{
	int i;

	VMU_SpawnFree();

	if (game.maxentities <= 0)
	{
		return;
	}

	vmu_spawn_idx = Z_TagMalloc(sizeof(uint16_t) * game.maxentities,
		TAG_SAVEGAME);

	if (!vmu_spawn_idx)
	{
		return;
	}

	for (i = 0; i < game.maxentities; i++)
	{
		vmu_spawn_idx[i] = VMU_SPAWN_NONE;
	}

	vmu_spawn_class = Z_TagMalloc(VMU_SPAWN_CLASS_MAX, TAG_SAVEGAME);

	if (!vmu_spawn_class)
	{
		Z_Free(vmu_spawn_idx);
		vmu_spawn_idx = NULL;
		return;
	}

	memset(vmu_spawn_class, VMU_CLS_IGNORE, VMU_SPAWN_CLASS_MAX);

	vmu_spawn_count = 0;
	vmu_spawn_max = game.maxentities;
}

void
VMU_SpawnFree(void)
{
	if (vmu_spawn_idx)
	{
		Z_Free(vmu_spawn_idx);
		vmu_spawn_idx = NULL;
	}

	if (vmu_spawn_class)
	{
		Z_Free(vmu_spawn_class);
		vmu_spawn_class = NULL;
	}

	vmu_spawn_count = 0;
	vmu_spawn_max = 0;
}

static int
VMU_Classify(const char *classname)
{
	if (!classname)
	{
		return VMU_CLS_IGNORE;
	}

	if ((strncmp(classname, "monster_", 8) == 0) ||
		(strcmp(classname, "misc_insane") == 0))
	{
		return VMU_CLS_MONSTER;
	}

	if ((strcmp(classname, "func_door") == 0) ||
		(strcmp(classname, "func_door_rotating") == 0) ||
		(strcmp(classname, "func_plat") == 0))
	{
		return VMU_CLS_MOVER;
	}

	/* NOTE: func_door_secret stays IGNORE on purpose: secret doors
	   always auto-return, so a fresh spawn self-heals on next touch.
	   (func_train is tracked separately in the v5 tail.) */

	if ((strcmp(classname, "func_wall") == 0) ||
		(strcmp(classname, "func_explosive") == 0) ||
		(strcmp(classname, "misc_explobox") == 0))
	{
		return VMU_CLS_WALL;
	}

	if ((strcmp(classname, "trigger_once") == 0) ||
		(strcmp(classname, "trigger_counter") == 0) ||
		(strcmp(classname, "target_secret") == 0))
	{
		return VMU_CLS_TRIGGER;
	}

	if ((strcmp(classname, "func_button") == 0))
	{
		return VMU_CLS_BUTTON;
	}

	if ((strncmp(classname, "item_", 5) == 0) ||
		(strncmp(classname, "weapon_", 7) == 0) ||
		(strncmp(classname, "ammo_", 5) == 0) ||
		(strncmp(classname, "key_", 4) == 0))
	{
		return VMU_CLS_ITEM;
	}

	return VMU_CLS_IGNORE;
}

void
VMU_SpawnRecord(int edictnum, int lumpidx, const char *classname)
{
	if (!vmu_spawn_idx || !vmu_spawn_class)
	{
		return;
	}

	if ((edictnum < 0) || (edictnum >= vmu_spawn_max))
	{
		return;
	}

	if ((lumpidx < 0) || (lumpidx >= VMU_SPAWN_CLASS_MAX))
	{
		Com_DPrintf("%s: lump index %d out of range\n", __func__, lumpidx);
		return;
	}

	vmu_spawn_idx[edictnum] = (uint16_t)lumpidx;
	vmu_spawn_class[lumpidx] = (uint8_t)VMU_Classify(classname);

	if (lumpidx + 1 > vmu_spawn_count)
	{
		vmu_spawn_count = lumpidx + 1;
	}
}

void
VMU_SpawnClear(int edictnum)
{
	if (!vmu_spawn_idx)
	{
		return;
	}

	if ((edictnum < 0) || (edictnum >= vmu_spawn_max))
	{
		return;
	}

	vmu_spawn_idx[edictnum] = VMU_SPAWN_NONE;
}

/* Is this edict a live monster whose state must be recorded? */
void
G_VMUPreSpawn(unsigned serverflags)
{
	/* Latched before SV_Map so cross-level targets fire during
	   SpawnEntities exactly like in a classic load. */
	game.serverflags = (int)(serverflags & 0xFF);
}

void
G_SetAutosaved(int autosaved)
{
	game.autosaved = autosaved ? 1 : 0;
}


/* Read-only views of the spawn map for the build/apply/census files.
   -1 = unknown (no map, out of range, spawner-created, or relocation
   past the lump count). Centralizes every bounds check in one place. */
qboolean
VMU_SpawnReady(void)
{
	return (vmu_spawn_idx && vmu_spawn_class &&
		(vmu_spawn_count > 0)) ? true : false;
}

int
VMU_SpawnIndex(int edictnum)
{
	uint16_t raw;

	if (!vmu_spawn_idx || (edictnum < 0) || (edictnum >= vmu_spawn_max))
	{
		return -1;
	}

	raw = vmu_spawn_idx[edictnum];

	if ((raw == VMU_SPAWN_NONE) || (raw >= vmu_spawn_count))
	{
		return -1;
	}

	return (int)raw;
}

int
VMU_SpawnLumpCount(void)
{
	return vmu_spawn_count;
}

int
VMU_SpawnClass(int lumpidx)
{
	if (!vmu_spawn_class || (lumpidx < 0) || (lumpidx >= vmu_spawn_count))
	{
		return -1;
	}

	return vmu_spawn_class[lumpidx];
}

/* classname predicate shared by the apply + census files */
qboolean
VMU_IsMonsterClass(const char *classname)
{
	if (!classname)
	{
		return false;
	}

	if ((strncmp(classname, "monster_", 8) == 0) ||
		(strcmp(classname, "misc_insane") == 0))
	{
		return true;
	}

	return false;
}

void
G_VmuStat(void)
{
	static const char *pmnames[] = {
		"NORMAL", "SPECTATOR", "DEAD", "GIB", "FREEZE"
	};
	int i, nmon = 0, nitem = 0, nmov = 0;
	edict_t *pl;

	Com_Printf("vmustat: maxentities %d num_edicts %d\n",
		game.maxentities, num_edicts);
	Com_Printf("vmustat: spawn map %s (%d lumps)\n",
		VMU_SpawnReady() ? "built" : "MISSING",
		VMU_SpawnLumpCount());

	if (game.maxclients < 1)
	{
		Com_Printf("vmustat: no game\n");
		return;
	}

	pl = &g_edicts[1];

	if (!pl->inuse || !pl->client)
	{
		Com_Printf("vmustat: player edict NOT in use (no shell)\n");
	}
	else
	{
		int pt = pl->client->ps.pmove.pm_type;
		const char *pn = (pt >= 0 && pt <= 4) ? pmnames[pt] : "?";
		int wi = -1;

		if (pl->client->pers.weapon)
		{
			wi = ITEM_INDEX(pl->client->pers.weapon);
		}

		Com_Printf("vmustat: player hp=%d/%d weapon=%d gun=%d pos=(%.0f %.0f %.0f) pm=%s(%d) model=%d inuse=%d\n",
			pl->health, pl->max_health, wi,
			pl->client->ps.gunindex,
			pl->s.origin[0], pl->s.origin[1], pl->s.origin[2],
			pn, pt, pl->s.modelindex, pl->inuse ? 1 : 0);
	}

	for (i = 0; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (VMU_IsMonsterClass(ent->classname))
		{
			int sidx = VMU_SpawnIndex(i);

			if (nmon < 12)
			{
				Com_Printf("vmustat: mon %s hp=%d spawnidx=%d\n",
					ent->classname, ent->health, sidx);
			}

			nmon++;
		}
		else if (!strncmp(ent->classname, "item_", 5) ||
			!strncmp(ent->classname, "weapon_", 7) ||
			!strncmp(ent->classname, "ammo_", 5) ||
			!strncmp(ent->classname, "key_", 4))
		{
			nitem++;
		}
		else if (!strcmp(ent->classname, "func_door") ||
			!strcmp(ent->classname, "func_door_rotating") ||
			!strcmp(ent->classname, "func_plat") ||
			!strcmp(ent->classname, "func_button") ||
			!strcmp(ent->classname, "func_train"))
		{
			/* movers the save tracks: spawnidx + live origin
			   (vs rest pos1) tells whether the save will snap */
			if (nmov < 12)
			{
				int sidx = VMU_SpawnIndex(i);
				int atrest = 0;

				if (!strcmp(ent->classname, "func_door_rotating"))
				{
					atrest = VectorCompare(ent->s.angles,
						ent->pos1);
				}
				else if (!strcmp(ent->classname, "func_button") &&
					(ent->wait >= 0))
				{
					atrest = 1;
				}
				else if (!strcmp(ent->classname, "func_plat") &&
					!ent->targetname)
				{
					atrest = VectorCompare(ent->s.origin,
						ent->pos2);
				}
				else
				{
					atrest = VectorCompare(ent->s.origin,
						ent->pos1);
				}

				Com_Printf("vmustat: mov %s lump=%d %s origin=(%.0f %.0f %.0f)\n",
					ent->classname, sidx,
					atrest ? "rest" : "MOVED",
					ent->s.origin[0], ent->s.origin[1],
					ent->s.origin[2]);
			}

			nmov++;
		}
	}

	Com_Printf("vmustat: %d live monsters, %d live items, %d movers\n",
		nmon, nitem, nmov);
}
