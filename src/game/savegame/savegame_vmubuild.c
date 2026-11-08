/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: construcción del payload desde edicts vivos.
 *
 * Reglas (SPEC §2-3, formato MKVL v0):
 *  - monstruos vivos -> records (Tier 1 + bit aggro);
 *    muertos/ausentes -> sin record (apply los da de baja).
 *  - bit i <=> lump i en estado distinto del spawn (puertas
 *    abiertas, consumidos/destruidos, láser conmutado).
 *  - muros dañados-no-destruidos -> k2; drops del jugador -> k5.
 *  - jugador: respawn exacto solo si onground (si no, entrada).
 */

#include "savegame_vmu.h"

/* Scratch por llamada (~2 KB, estática: save/cmd no son reentrantes). */
typedef struct
{
	uint8_t mask[(2048 + 7) / 8];
	mkvl_mon_t mons[320];
	mkvl_k2_t k2[16];
	mkvl_k5_t k5[16];
	int16_t seen[2048];	/* lump -> edictnum (-1 = ausente) */
} vmubuild_t;

static vmubuild_t vmub;

static qboolean
door_moved(const edict_t *ent)
{
	if (!ent || !ent->move_data)
	{
		return false;
	}

	/* rest: linear = pos1; rotating = pos1 ángulos;
	   plat con target = pos1, sin target = pos2 (SPEC §3). */
	if (strcmp(ent->classname, "func_door_rotating") == 0)
	{
		return (qboolean)!VectorCompare(ent->s.angles,
			MV(ent)->start_angles);
	}

	if ((strcmp(ent->classname, "func_plat") == 0) && !ent->targetname)
	{
		return (qboolean)!VectorCompare(ent->s.origin,
			MV(ent)->end_origin);
	}

	return (qboolean)!VectorCompare(ent->s.origin, ent->pos1);
}

size_t
G_BuildVMUSave(uint8_t *buf, size_t cap)
{
	mkvl_save_t s;
	gclient_t *cl;
	edict_t *player;
	gitem_t *weap;
	int i, nmon, nk2, nk5, itemcount, lumpcount;

	if (!buf || !VMU_SpawnReady())
	{
		return 0;
	}

	if ((maxclients->value != 1) || deathmatch->value)
	{
		return 0;
	}

	player = &g_edicts[1];

	if (!player->inuse || !player->client || (player->health <= 0))
	{
		return 0;
	}

	cl = player->client;
	lumpcount = VMU_SpawnLumpCount();

	if ((lumpcount <= 0) || (lumpcount > 2048))
	{
		return 0;
	}

	Mem_Zero(&s, sizeof(s));
	Mem_Zero(&vmub, sizeof(vmub));

	s.skill = (uint8_t)Cvar_VariableValue("skill");
	s.map_id = (uint8_t)mkvl_map_id(level.mapname);
	s.serverflags = (uint8_t)(game.serverflags & 0xFF);
	s.health = (uint8_t)(player->health > 255 ? 255 : player->health);
	s.max_health = (uint8_t)(player->max_health > 255 ?
		255 : player->max_health);

	weap = (gitem_t *)cl->pers.weapon;
	/* índice directo: el blaster (siempre poseído, nunca en el
	   mundo) no tiene pickup y un gate por pickup lo vetaría */
	if (weap)
	{
		int wi = (int)ITEM_INDEX(weap);

		s.weapon = ((wi > 0) && (wi < itemlist_len)) ? (uint8_t)wi : 0;
	}
	else
	{
		s.weapon = 0;
	}

	/* game.num_items está en desuso (siempre 0): la tabla de
	   items es estática, itemlist_len manda (SPEC §2). */
	itemcount = itemlist_len;

	if ((itemcount <= 0) || (itemcount > MKVL_MAX_INVENTORY))
	{
		return 0;
	}

	s.caps[0] = (uint16_t)cl->pers.max_bullets;
	s.caps[1] = (uint16_t)cl->pers.max_shells;
	s.caps[2] = (uint16_t)cl->pers.max_rockets;
	s.caps[3] = (uint16_t)cl->pers.max_grenades;
	s.caps[4] = (uint16_t)cl->pers.max_cells;
	s.caps[5] = (uint16_t)cl->pers.max_slugs;

	s.itemcount = (uint16_t)itemcount;

	if (strlen(game.spawnpoint) >= MKVL_SPAWNPOINT_LEN)
	{
		return 0;
	}

	strcpy(s.spawnpoint, game.spawnpoint);

	for (i = 0; i < itemcount; i++)
	{
		s.inventory[i] = (uint16_t)(cl->pers.inventory[i] & 0xFFFF);
	}

	/* --- censo: lump -> edictnum --- */
	for (i = 0; i < lumpcount; i++)
	{
		vmub.seen[i] = -1;
	}

	nmon = 0;
	nk2 = 0;
	nk5 = 0;

	for (i = 1; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];
		int sidx;
		vmucls_t cls;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(i);

		if (sidx >= 0)
		{
			if (sidx < lumpcount)
			{
				vmub.seen[sidx] = (int16_t)i;
			}

			cls = VMU_Classify(ent->classname);
		}
		else
		{
			/* spawner/temporal: solo monstruos importan */
			if (!VMU_IsMonsterClass(ent->classname))
			{
				continue;
			}

			cls = VMUCLS_MON;
		}

		switch (cls)
		{
		case VMUCLS_MON:
			if ((ent->health <= 0) || (ent->svflags & SVF_NOCLIENT))
			{
				break;	/* muerto: sin record */
			}

			if (nmon >= 320)
			{
				return 0;
			}

			vmub.mons[nmon].spawn_idx = (sidx >= 0) ?
				(uint16_t)sidx : MKVL_SPAWN_NONE;
			vmub.mons[nmon].cls = (sidx >= 0) ? 0 :
				(uint8_t)(mkvl_monster_id(ent->classname) + 1);
			vmub.mons[nmon].health = (uint16_t)(ent->health > 0xFFFF ?
				0xFFFF : ent->health);
			vmub.mons[nmon].origin[0] = ent->s.origin[0];
			vmub.mons[nmon].origin[1] = ent->s.origin[1];
			vmub.mons[nmon].origin[2] = ent->s.origin[2];
			vmub.mons[nmon].yaw = ent->s.angles[YAW];
			vmub.mons[nmon].mflags =
				(uint8_t)((ent->enemy == player) ? 1 : 0);
			nmon++;
			break;

		case VMUCLS_DOOR:
			if (sidx < 0)
			{
				break;
			}

			/* rotating con START_ON: auto-animado; en fresco
			   sigue girando solo, sin bit */
			if ((strcmp(ent->classname, "func_rotating") == 0) &&
				(VMU_SpawnFlags(sidx) & 1))
			{
				break;
			}

			if (door_moved(ent))
			{
				vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
			}
			break;

		case VMUCLS_WALL:
			if ((sidx >= 0) && (ent->health > 0) &&
				(ent->health < ent->max_health) &&
				(ent->max_health > 0))
			{
				if (nk2 >= 16)
				{
					return 0;
				}

				vmub.k2[nk2].spawn_idx = (uint16_t)sidx;
				vmub.k2[nk2].health = (uint16_t)ent->health;
				nk2++;
			}
			/* destruido = ausente: lo marca el pase de abajo */
			break;

		case VMUCLS_LASER:
			if (sidx >= 0)
			{
				int live_on = (ent->spawnflags & 1) ? 1 : 0;
				int spawn_on = VMU_SpawnFlags(sidx);

				if (live_on != spawn_on)
				{
					vmub.mask[sidx / 8] |=
						(uint8_t)(1u << (sidx % 8));
				}
			}
			break;

		default:
			break;
		}
	}

	/* --- ausentes: consumidos/destruidos/eliminados --- */
	for (i = 0; i < lumpcount; i++)
	{
		const char *cn;

		if (vmub.seen[i] >= 0)
		{
			continue;
		}

		cn = VMU_SpawnClassName(i);

		if (!cn)
		{
			continue;
		}

		switch (VMU_Classify(cn))
		{
		case VMUCLS_ITEM:
		case VMUCLS_TRIG1:
		case VMUCLS_WALL:
		case VMUCLS_LASER:
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
			break;

		default:
			break;
		}
	}

	/* --- drops del jugador (k5): items del suelo sin lump --- */
	for (i = 1; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];
		gitem_t *it;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (VMU_SpawnIndex(i) >= 0)
		{
			continue;
		}

		if (VMU_Classify(ent->classname) != VMUCLS_ITEM)
		{
			continue;
		}

		it = FindItem(ent->classname);

		if (!it)
		{
			continue;
		}

		if (nk5 >= 16)
		{
			return 0;
		}

		vmub.k5[nk5].item = (uint8_t)ITEM_INDEX(it);
		vmub.k5[nk5].origin[0] = ent->s.origin[0];
		vmub.k5[nk5].origin[1] = ent->s.origin[1];
		vmub.k5[nk5].origin[2] = ent->s.origin[2];
		nk5++;
	}

	s.moncount = (uint16_t)nmon;
	s.mons = vmub.mons;
	s.entcount = (uint16_t)lumpcount;
	s.mask = vmub.mask;
	s.k2count = (uint16_t)nk2;
	s.k2 = vmub.k2;
	s.k5count = (uint16_t)nk5;
	s.k5 = vmub.k5;

	/* --- jugador --- */
	s.porigin[0] = player->s.origin[0];
	s.porigin[1] = player->s.origin[1];
	s.porigin[2] = player->s.origin[2];
	s.pitch = player->client->v_angle[PITCH];
	s.yaw = player->client->v_angle[YAW];
	s.pflags = (uint8_t)(((player->groundentity != NULL) ?
		MKVL_PFLAG_ONGROUND : 0) | MKVL_PFLAG_EXACT |
		((cl->ps.pmove.pm_flags & PMF_DUCKED) ? MKVL_PFLAG_DUCKED : 0));

	return mkvl_build(buf, cap, &s);
}
