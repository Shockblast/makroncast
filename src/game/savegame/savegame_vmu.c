/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: tracking edict <-> lump + dispatch.
 *
 * La correspondencia se construye durante SpawnEntities (parse en
 * orden = índice del lump). Los arrays son ESTÁTICOS dimensionados
 * por VMU_MAX_LUMP (cota superior de entidades en un lump; power2,
 * el peor mapa, tiene 1658): el tracking vive y muere con el nivel,
 * sin tráfico de heap en el hot path de spawn. Índices fuera de cota
 * se ignoran con aviso (gracia, nunca crash).
 *
 * Los frees en partida no invalidan nada: build solo lee edicts
 * live. Los spawns en partida (proyectiles, monstruos de spawner)
 * nacen sin lump vía el hook en G_Spawn.
 */

#include "savegame_vmu.h"

/* Cota: peor lump medido (power2, 1658) + margen. */
#define VMU_MAX_LUMP 2048

static uint16_t vmu_spawn_idx[VMU_MAX_LUMP];
static const char *vmu_spawn_class[VMU_MAX_LUMP];
static uint8_t vmu_spawn_flags[VMU_MAX_LUMP];
static int vmu_ready = 0;
static int vmu_lump_count = 0;

vmucls_t
VMU_Classify(const char *classname)
{
	if (!classname)
	{
		return VMUCLS_NONE;
	}

	if (strcmp(classname, "func_door") == 0 ||
		strcmp(classname, "func_door_rotating") == 0 ||
		strcmp(classname, "func_door_secret") == 0 ||
		strcmp(classname, "func_plat") == 0 ||
		strcmp(classname, "func_plat2") == 0 ||
		strcmp(classname, "func_rotating") == 0)
	{
		return VMUCLS_DOOR;
	}

	if (strcmp(classname, "func_train") == 0)
	{
		return VMUCLS_TRAIN;
	}

	if (strcmp(classname, "func_wall") == 0 ||
		strcmp(classname, "func_explosive") == 0 ||
		strcmp(classname, "misc_explobox") == 0 ||
		strcmp(classname, "turret_breach") == 0)
	{
		return VMUCLS_WALL;
	}

	if (strncmp(classname, "item_", 5) == 0 ||
		strncmp(classname, "ammo_", 5) == 0 ||
		strncmp(classname, "weapon_", 7) == 0 ||
		strncmp(classname, "key_", 4) == 0)
	{
		return VMUCLS_ITEM;
	}

	if (strcmp(classname, "trigger_once") == 0 ||
		strcmp(classname, "trigger_counter") == 0)
	{
		return VMUCLS_TRIG1;
	}

	if (strcmp(classname, "target_laser") == 0)
	{
		return VMUCLS_LASER;
	}

	if (VMU_IsMonsterClass(classname))
	{
		return VMUCLS_MON;
	}

	return VMUCLS_NONE;
}

qboolean
VMU_IsMonsterClass(const char *classname)
{
	return (qboolean)(mkvl_monster_id(classname) >= 0);
}

void
VMU_SpawnBegin(void)
{
	int i;

	for (i = 0; i < VMU_MAX_LUMP; i++)
	{
		vmu_spawn_idx[i] = MKVL_SPAWN_NONE;
		vmu_spawn_class[i] = NULL;
		vmu_spawn_flags[i] = 0;
	}

	vmu_lump_count = 0;
	vmu_ready = 1;
}

void
VMU_SpawnFree(void)
{
	vmu_ready = 0;
	vmu_lump_count = 0;
}

void
G_VMU_OnFreshMap(void)
{
	game.autosaved = false;
}

void
G_VMU_PreSpawn(int serverflags)
{
	game.serverflags = serverflags;
	game.autosaved = true;
}

void
G_VMU_SetAutosaved(qboolean v)
{
	game.autosaved = v;
}

int
G_VMU_ServerFlags(void)
{
	return game.serverflags;
}

qboolean
G_VMU_CanBuild(void)
{
	edict_t *player;

	if (!vmu_ready || (maxclients->value != 1))
	{
		return false;
	}

	player = &g_edicts[1];

	if (!player->inuse || !player->client || (player->health <= 0))
	{
		return false;
	}

	return true;
}

void
G_VMU_Stat(void)
{
	int i, live = 0, mons = 0, items = 0;

	if (!vmu_ready)
	{
		Com_Printf("VMU: no spawn tracking.\n");
		return;
	}

	for (i = 1; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		live++;

		if (VMU_IsMonsterClass(ent->classname))
		{
			mons++;
		}

		if (VMU_Classify(ent->classname) == VMUCLS_ITEM)
		{
			items++;
		}
	}

	Com_Printf("VMU: lump %d live %d monsters %d items %d\n",
		vmu_lump_count, live, mons, items);
	Com_Printf("VMU: pers hp %d/%d weapon %d skill %d serverflags %02x autosaved %d\n",
		game.clients[0].pers.health, game.clients[0].pers.max_health,
		game.clients[0].pers.weapon ?
			(int)ITEM_INDEX(game.clients[0].pers.weapon) : 0,
		(int)Cvar_VariableValue("skill"), game.serverflags & 0xFF,
		game.autosaved ? 1 : 0);
}

void
VMU_SpawnRecord(int edictnum, int lumpidx, const char *classname,
	int spawnflags)
{
	if (!vmu_ready)
	{
		return;
	}

	if ((edictnum < 0) || (edictnum >= game.maxentities) ||
		(edictnum >= VMU_MAX_LUMP))
	{
		return;
	}

	if ((lumpidx < 0) || (lumpidx >= VMU_MAX_LUMP))
	{
		Com_DPrintf("%s: lump %d fuera de cota, ignorado\n",
			__func__, lumpidx);
		return;
	}

	vmu_spawn_idx[edictnum] = (uint16_t)lumpidx;
	vmu_spawn_class[lumpidx] = classname;
	vmu_spawn_flags[lumpidx] = (uint8_t)(spawnflags & 1);

	if (lumpidx >= vmu_lump_count)
	{
		vmu_lump_count = lumpidx + 1;
	}
}

void
VMU_SpawnClear(int edictnum)
{
	if (!vmu_ready)
	{
		return;
	}

	if ((edictnum < 0) || (edictnum >= game.maxentities) ||
		(edictnum >= VMU_MAX_LUMP))
	{
		return;
	}

	vmu_spawn_idx[edictnum] = MKVL_SPAWN_NONE;
}

qboolean
VMU_SpawnReady(void)
{
	return (qboolean)vmu_ready;
}

const char *
G_VMU_LumpClass(int lumpidx)
{
	return VMU_SpawnClassName(lumpidx);
}

int
VMU_SpawnIndex(int edictnum)
{
	int raw;

	if (!vmu_ready)
	{
		return -1;
	}

	if ((edictnum < 0) || (edictnum >= game.maxentities) ||
		(edictnum >= VMU_MAX_LUMP))
	{
		return -1;
	}

	raw = (int)vmu_spawn_idx[edictnum];

	if (raw == MKVL_SPAWN_NONE)
	{
		return -1;
	}

	return raw;
}

int
VMU_SpawnLumpCount(void)
{
	return vmu_lump_count;
}

const char *
VMU_SpawnClassName(int lumpidx)
{
	if (!vmu_ready || (lumpidx < 0) || (lumpidx >= VMU_MAX_LUMP))
	{
		return NULL;
	}

	return vmu_spawn_class[lumpidx];
}

int
VMU_SpawnFlags(int lumpidx)
{
	if (!vmu_ready || (lumpidx < 0) || (lumpidx >= VMU_MAX_LUMP))
	{
		return 0;
	}

	return vmu_spawn_flags[lumpidx];
}
