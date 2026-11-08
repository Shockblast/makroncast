/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: aplicación del payload sobre un mapa fresco.
 *
 * El mapa se carga fresco (SpawnEntities) y aquí se muta al estado
 * guardado: pers+shell del jugador, monstruos (pose/cull), máscara
 * por clase, k2 (vida exacta), k5 (drops), jugador (exacto o entrada).
 * world_only=1 (backtrack) deja pers/posición del jugador intactos.
 */

#include "savegame_vmu.h"
#include "tables/spawnfunc_decs.h"

/* moveinfo states (g_func.c los define igual: TOP = fin, BOTTOM = rest) */
#define VMU_STATE_TOP 0
#define VMU_STATE_BOTTOM 1

extern void target_laser_on(edict_t *self);
extern void target_laser_off(edict_t *self);
extern void door_use_areaportals(edict_t *self, qboolean open);

/* Spawner: crea un monstruo por id de mkvl_monster_names[]. */
static edict_t *
VMU_SpawnMonsterByType(int type_id)
{
	edict_t *ent;

	if ((type_id < 0) || (type_id >= mkvl_monster_count))
	{
		return NULL;
	}

	ent = G_Spawn();

	if (!ent)
	{
		return NULL;
	}

	/* G_Spawn limpia el tracking: esto nace sin lump a propósito */
	ent->classname = (char *)mkvl_monster_names[type_id];

	switch (type_id)
	{
	case 0: SP_monster_berserk(ent); break;
	case 1: SP_monster_boss2(ent); break;
	case 2: SP_monster_boss3_stand(ent); break;
	case 3: SP_monster_brain(ent); break;
	case 4: SP_monster_chick(ent); break;
	case 5: SP_monster_commander_body(ent); break;
	case 6: SP_monster_flipper(ent); break;
	case 7: SP_monster_floater(ent); break;
	case 8: SP_monster_flyer(ent); break;
	case 9: SP_monster_gladiator(ent); break;
	case 10: SP_monster_gunner(ent); break;
	case 11: SP_monster_hover(ent); break;
	case 12: SP_monster_infantry(ent); break;
	case 13: SP_monster_jorg(ent); break;
	case 14: SP_monster_makron(ent); break;
	case 15: SP_monster_medic(ent); break;
	case 16: SP_monster_mutant(ent); break;
	case 17: SP_monster_parasite(ent); break;
	case 18: SP_monster_soldier(ent); break;
	case 19: SP_monster_soldier_light(ent); break;
	case 20: SP_monster_soldier_ss(ent); break;
	case 21: SP_monster_supertank(ent); break;
	case 22: SP_monster_tank(ent); break;
	case 23: SP_monster_tank(ent); break;	/* commander: misma SP */
	case 24: SP_misc_insane(ent); break;
	default: G_FreeEdict(ent); return NULL;
	}

	return ent;
}

static void
snap_door(edict_t *ent, int to_end)
{
	moveinfo_t *mv = MV(ent);

	if (!mv)
	{
		return;
	}

	if (strcmp(ent->classname, "func_door_rotating") == 0)
	{
		if (to_end)
		{
			VectorCopy(mv->end_angles, ent->s.angles);
		}
		else
		{
			VectorCopy(mv->start_angles, ent->s.angles);
		}
	}
	else
	{
		if (to_end)
		{
			VectorCopy(mv->end_origin, ent->s.origin);
		}
		else
		{
			VectorCopy(mv->start_origin, ent->s.origin);
		}

		VectorCopy(ent->s.origin, ent->s.old_origin);
	}

	mv->state = to_end ? VMU_STATE_TOP : VMU_STATE_BOTTOM;
	ent->think = NULL;
	ent->nextthink = 0.0f;

	if ((strcmp(ent->classname, "func_door") == 0) ||
		(strcmp(ent->classname, "func_door_rotating") == 0))
	{
		door_use_areaportals(ent, to_end ? true : false);
	}

	KillBox(ent);
	SV_LinkEdict(ent);
}

qboolean
G_ApplyVMUSave(const uint8_t *buf, size_t len, int world_only,
	char *err, size_t errlen)
{
	mkvl_save_t s;
	int16_t *byspawn = NULL;
	uint8_t *kept = NULL;
	int i, e, lumpcount;

	if (!buf || !VMU_SpawnReady())
	{
		goto applyfail;
	}

	if (mkvl_parse(buf, len, &s) != 0)
	{
		goto applyfail;
	}

	/* gates duros: skill e itemlist definen el lump */
	if ((s.skill != (uint8_t)Cvar_VariableValue("skill")) ||
		(s.itemcount != itemlist_len) ||
		(s.map_id != (uint8_t)mkvl_map_id(level.mapname)))
	{
		if (err && errlen)
		{
			Q_strlcpy(err, "skill/items/map mismatch", errlen);
		}

		return false;
	}

	lumpcount = VMU_SpawnLumpCount();

	if ((s.entcount != lumpcount) || (lumpcount <= 0))
	{
		if (err && errlen)
		{
			Q_strlcpy(err, "entity count changed", errlen);
		}

		return false;
	}

	byspawn = Z_TagMalloc(sizeof(int16_t) * lumpcount, TAG_LEVEL);
	kept = Z_TagMalloc((lumpcount + 7) / 8, TAG_LEVEL);

	if (!byspawn || !kept)
	{
		goto applyfail;
	}

	for (i = 0; i < lumpcount; i++)
	{
		byspawn[i] = -1;
	}

	for (e = 1; e < num_edicts; e++)
	{
		int sidx = VMU_SpawnIndex(e);

		if ((sidx >= 0) && (sidx < lumpcount) && g_edicts[e].inuse)
		{
			byspawn[sidx] = (int16_t)e;
		}
	}

	/* --- pers (solo full; backtrack no toca nada vivo) --- */
	if (!world_only)
	{
		gclient_t *cl = &game.clients[0];
		client_persistant_t *pers = &cl->pers;
		char userinfo[MAX_INFO_STRING];
		char netname[16];
		int hand;
		qboolean spectator;
		gitem_t *weap = NULL;

		if (s.health == 0)
		{
			if (err && errlen)
			{
				Q_strlcpy(err, "savegame is from a dead player",
					errlen);
			}

			goto applyfail;
		}

		/* slate fresco (como PutClientInServer): punteros rancios
		   del mapa anterior colgarían la primera frame */
		Q_strlcpy(userinfo, cl->pers.userinfo, sizeof(userinfo));
		Q_strlcpy(netname, cl->pers.netname, sizeof(netname));
		hand = cl->pers.hand;
		spectator = cl->pers.spectator;
		Mem_Zero(cl, sizeof(*cl));
		Q_strlcpy(cl->pers.userinfo, userinfo,
			sizeof(cl->pers.userinfo));
		Q_strlcpy(cl->pers.netname, netname, sizeof(cl->pers.netname));
		cl->pers.hand = hand;
		cl->pers.spectator = spectator;
		pers = &cl->pers;

		pers->health = (short)s.health;
		pers->max_health = (short)(s.max_health ? s.max_health : 100);
		pers->savedFlags = 0;

		for (i = 0; i < s.itemcount; i++)
		{
			pers->inventory[i] = (int)s.inventory[i];
		}

		for (; i < MAX_ITEMS; i++)
		{
			pers->inventory[i] = 0;
		}

		pers->power_cubes = 0;
		pers->score = 0;
		pers->max_bullets = (int)s.caps[0];
		pers->max_shells = (int)s.caps[1];
		pers->max_rockets = (int)s.caps[2];
		pers->max_grenades = (int)s.caps[3];
		pers->max_cells = (int)s.caps[4];
		pers->max_slugs = (int)s.caps[5];
		pers->selected_item = -1;
		pers->game_helpchanged = 0;
		pers->helpchanged = 0;

		if ((s.weapon > 0) && (s.weapon < itemlist_len))
		{
			weap = GetItemByIndex(s.weapon);
		}

		if (!weap)
		{
			weap = FindItem("Blaster");
		}

		pers->weapon = weap;
		pers->lastweapon = weap;
		cl->resp.coop_respawn = *pers;

		/* carga explícita = la sesión continúa con este estado */
		game.autosaved = true;
	}

	/* --- shell del cuerpo (siempre: en backtrack el respawn
	   dejó g_edicts[1] sin inuse y ClientConnect necesita el
	   cuerpo para "tomarlo". En world-only usa el pers vivo. --- */
	{
		gclient_t *cl = &game.clients[0];
		client_persistant_t *pers = &cl->pers;
		edict_t *pent;
		int pfov;

		if (pers->health <= 0)
		{
			InitClientPersistant(cl);
			pers = &cl->pers;
		}

		/* shell del cuerpo (espejo de PutClientInServer, SP) */
		pent = &g_edicts[1];
		pent->client = cl;
		pent->inuse = true;
		pent->classname = "player";
		pent->takedamage = DAMAGE_AIM;
		pent->movetype = MOVETYPE_WALK;
		pent->viewheight = 22;
		pent->mass = 200;
		pent->solid = SOLID_BBOX;
		pent->deadflag = DEAD_NO;
		pent->air_finished = level.time + 12;
		pent->clipmask = MASK_PLAYERSOLID;
		pent->model = "players/male/tris.md2";
		pent->pain = player_pain;
		pent->die = player_die;
		pent->waterlevel = 0;
		pent->watertype = 0;
		pent->svflags = 0;
		pent->flags &= ~FL_NO_KNOCKBACK;
		pent->groundentity = NULL;
		VectorSet(pent->mins, -16, -16, -24);
		VectorSet(pent->maxs, 16, 16, 32);
		VectorClear(pent->velocity);
		pent->s.modelindex = 255;
		pent->s.modelindex2 = 255;
		pent->s.skinnum = 0;
		pent->s.frame = 0;

		Mem_Zero(&cl->ps, sizeof(cl->ps));
		pfov = 90;

		if (cl->pers.userinfo[0])
		{
			pfov = (int)strtol(Info_ValueForKey(
				cl->pers.userinfo, "fov"), (char **)NULL, 10);

			if ((pfov < 1) || (pfov > 160))
			{
				pfov = 90;
			}
		}

		cl->ps.fov = pfov;
		cl->ammo_index = 0;

		if (pers->weapon)
		{
			cl->ps.gunindex = SV_ModelIndex(pers->weapon->view_model);
			cl->ammo_index = GetWeaponAmmoIndex(pers->weapon);
		}

		cl->ps.stats[STAT_HEALTH] = pers->health;

		/* vitalidad del edict desde pers (lo que PutClientInServer
		   hace vía FetchClientEntData: sin esto el shell nace
		   con 0 hp y el código de muerte corre sobre el jugador) */
		pent->health = pers->health;
		pent->max_health = pers->max_health;
		pent->flags |= pers->savedFlags;
	}

	/* --- monstruos: pose + cull --- */
	for (i = 0; i < s.moncount; i++)
	{
		const uint8_t *base = (const uint8_t *)s.mons +
			(size_t)i * MKVL_MONREC_SIZE;
		mkvl_mon_t m;
		edict_t *ent = NULL;

		mkvl_decode_mon(base, &m);

		if (m.cls == 0)
		{
			if ((m.spawn_idx >= lumpcount) ||
				(byspawn[m.spawn_idx] < 0))
			{
				continue;
			}

			ent = &g_edicts[byspawn[m.spawn_idx]];

			if (!ent->inuse || !VMU_IsMonsterClass(ent->classname))
			{
				continue;
			}

			kept[m.spawn_idx >> 3] |= (uint8_t)(1 << (m.spawn_idx & 7));
		}
		else
		{
			ent = VMU_SpawnMonsterByType(m.cls - 1);

			if (!ent || !ent->inuse)
			{
				continue;
			}
		}

		ent->health = m.health;

		if (ent->max_health <= 0)
		{
			ent->max_health = (int)m.health;
		}

		ent->s.origin[0] = m.origin[0];
		ent->s.origin[1] = m.origin[1];
		ent->s.origin[2] = m.origin[2];
		VectorCopy(ent->s.origin, ent->s.old_origin);
		ent->s.angles[PITCH] = 0.0f;
		ent->s.angles[YAW] = m.yaw;
		ent->s.angles[ROLL] = 0.0f;

		SV_LinkEdict(ent);

		if ((m.mflags & 1) && !world_only)
		{
			ent->enemy = &g_edicts[1];
			ent->show_hostile = level.time + 1.0f;
		}
	}

	/* muertos al guardar no tienen record: cull */
	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];
		int sidx;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (!VMU_IsMonsterClass(ent->classname))
		{
			continue;
		}

		if (ent->svflags & SVF_NOCLIENT)
		{
			continue;	/* dormido (trigger-spawn): en fresco
					   espera igual; no es una baja */
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || (sidx >= lumpcount))
		{
			continue;	/* spawner vivo: se queda */
		}

		if (!(kept[sidx >> 3] & (uint8_t)(1 << (sidx & 7))))
		{
			G_FreeEdict(ent);
		}
	}

	/* --- máscara por clase --- */
	for (i = 0; i < lumpcount; i++)
	{
		const char *cn;
		edict_t *ent;

		if (!(s.mask[i >> 3] & (uint8_t)(1 << (i & 7))))
		{
			continue;
		}

		cn = VMU_SpawnClassName(i);

		if (!cn)
		{
			continue;
		}

		if (byspawn[i] < 0)
		{
			/* ausente en fresco = imposible (el mapa trae
			   todo); el bit vale para el caso inverso */
			continue;
		}

		ent = &g_edicts[byspawn[i]];

		if (!ent->inuse)
		{
			continue;
		}

		switch (VMU_Classify(cn))
		{
		case VMUCLS_DOOR:
		/* difiere del spawn: snap al extremo alterno. Fresco
		   arranca en rest, luego el bit es "abierto/arriba",
		   salvo plats sin target (rest = abajo -> arriba). */
		{
			int to_end = 1;

			if ((strcmp(ent->classname, "func_plat") == 0) &&
				!ent->targetname)
			{
				to_end = 0;
			}

			snap_door(ent, to_end);
			break;
		}

		case VMUCLS_ITEM:
		case VMUCLS_TRIG1:
		case VMUCLS_WALL:
			/* consumido/disparado/destruido */
			G_FreeEdict(ent);
			break;

		case VMUCLS_LASER:
			/* difiere del spawn: conmuta una vez */
			if (VMU_SpawnFlags(i))
			{
				target_laser_off(ent);
			}
			else
			{
				target_laser_on(ent);
			}
			break;

		default:
			break;
		}
	}

	/* --- k2: muros dañados (vida exacta) --- */
	for (i = 0; i < s.k2count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k2 +
			(size_t)i * MKVL_K2REC_SIZE;
		size_t q = 1;
		int isok = 1;
		uint16_t idx, hp;

		if (base[0] != 2)
		{
			goto applyfail;
		}

		idx = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);
		hp = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);

		if (!isok || (idx >= lumpcount) || (byspawn[idx] < 0))
		{
			continue;
		}

		{
			edict_t *ent = &g_edicts[byspawn[idx]];

			if (ent->inuse && ent->classname &&
				((strcmp(ent->classname, "func_wall") == 0) ||
				(strcmp(ent->classname, "func_explosive") == 0)))
			{
				ent->health = (int)hp;
			}
		}
	}

	/* --- k5: drops del jugador --- */
	for (i = 0; i < s.k5count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k5 +
			(size_t)i * MKVL_K5REC_SIZE;
		size_t q = 1;
		int isok = 1;
		gitem_t *it;
		edict_t *dropped;

		if (base[0] != 5)
		{
			goto applyfail;
		}

		{
			uint8_t iid = mkvl_get_u8(base, &q,
				MKVL_K5REC_SIZE, &isok);
			float ox = mkvl_get_f32(base, &q,
				MKVL_K5REC_SIZE, &isok);
			float oy = mkvl_get_f32(base, &q,
				MKVL_K5REC_SIZE, &isok);
			float oz = mkvl_get_f32(base, &q,
				MKVL_K5REC_SIZE, &isok);

			if (!isok || (iid == 0) || (iid >= itemlist_len))
			{
				continue;
			}

			it = GetItemByIndex(iid);

			if (!it)
			{
				continue;
			}

			dropped = Drop_Item(&g_edicts[1], it);

			if (!dropped)
			{
				continue;
			}

			dropped->s.origin[0] = ox;
			dropped->s.origin[1] = oy;
			dropped->s.origin[2] = oz;
			VectorCopy(dropped->s.origin, dropped->s.old_origin);
			VectorClear(dropped->velocity);
			dropped->touch = Touch_Item;
			dropped->think = NULL;
			dropped->nextthink = 0.0f;
			dropped->owner = NULL;
			SV_LinkEdict(dropped);
		}
	}

	/* --- jugador: exacto o entrada --- */
	{
		edict_t *pent = &g_edicts[1];

		if (world_only)
		{
			goto done;
		}

		if (s.pflags & MKVL_PFLAG_EXACT)
		{
			pent->s.origin[0] = s.porigin[0];
			pent->s.origin[1] = s.porigin[1];
			pent->s.origin[2] = s.porigin[2];
			VectorCopy(pent->s.origin, pent->s.old_origin);
			pent->s.angles[PITCH] = 0.0f;
			pent->s.angles[YAW] = s.yaw;
			pent->s.angles[ROLL] = 0.0f;
			VectorCopy(pent->s.angles, pent->client->ps.viewangles);
			VectorCopy(pent->s.angles, pent->client->v_angle);
			pent->client->v_angle[PITCH] = s.pitch;
			pent->client->ps.viewangles[PITCH] = s.pitch;
			pent->client->ps.pmove.origin[0] = (short)(s.porigin[0] * 8.0f);
			pent->client->ps.pmove.origin[1] = (short)(s.porigin[1] * 8.0f);
			pent->client->ps.pmove.origin[2] = (short)(s.porigin[2] * 8.0f);

			for (i = 0; i < 3; i++)
			{
				pent->client->ps.pmove.delta_angles[i] =
					ANGLE2SHORT(pent->client->ps.viewangles[i]);
			}
		}
		else
		{
			vec3_t spawn_origin, spawn_angles;

			SelectSpawnPoint(pent, spawn_origin, spawn_angles);
			VectorCopy(spawn_origin, pent->s.origin);
			pent->s.origin[2] += 1.0f;
			VectorCopy(pent->s.origin, pent->s.old_origin);
			pent->s.angles[PITCH] = 0.0f;
			pent->s.angles[YAW] = spawn_angles[YAW];
			pent->s.angles[ROLL] = 0.0f;
			VectorCopy(pent->s.angles, pent->client->ps.viewangles);
			VectorCopy(pent->s.angles, pent->client->v_angle);
			pent->client->ps.pmove.origin[0] =
				(short)(pent->s.origin[0] * 8.0f);
			pent->client->ps.pmove.origin[1] =
				(short)(pent->s.origin[1] * 8.0f);
			pent->client->ps.pmove.origin[2] =
				(short)(pent->s.origin[2] * 8.0f);

			for (i = 0; i < 3; i++)
			{
				pent->client->ps.pmove.delta_angles[i] =
					ANGLE2SHORT(pent->client->ps.viewangles[i]);
			}
		}

		if (!KillBox(pent))
		{
			Com_DPrintf("%s: spawn spot blocked\n", __func__);
		}

		SV_LinkEdict(pent);

		pent->client->newweapon = pent->client->pers.weapon;
		ChangeWeapon(pent);

		if (s.pflags & MKVL_PFLAG_DUCKED)
		{
			pent->client->ps.pmove.pm_flags |= PMF_DUCKED;
		}
	}

done:
	Com_DPrintf("%s: applied world_only=%d org=(%.0f %.0f %.0f)\n",
		__func__, world_only, g_edicts[1].s.origin[0],
		g_edicts[1].s.origin[1], g_edicts[1].s.origin[2]);

	if (byspawn)
	{
		Z_Free(byspawn);
	}

	if (kept)
	{
		Z_Free(kept);
	}

	return true;

applyfail:
	if (byspawn)
	{
		Z_Free(byspawn);
	}

	if (kept)
	{
		Z_Free(kept);
	}

	if (err && errlen && !err[0])
	{
		Q_strlcpy(err, "payload truncated", errlen);
	}

	return false;
}
