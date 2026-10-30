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
 * MKV1 reader: G_ApplyVMUSave (payload -> live state).
 *
 * Split from savegame.c (MKV1 VMU checkpoint block).
 *
 * =======================================================================
 */

#include "../../common/header/common.h" // YQ2ARCH
#include "../../common/header/vmu.h"
#include "../header/local.h"
#include "savegame_vmu.h"
#include "tables/spawnfunc_decs.h"

/* Spawn a spawner-created monster by vmu_monster_names[] id */
static edict_t *
VMU_SpawnMonsterByType(int type_id)
{
	edict_t *ent;

	if ((type_id < 0) || (type_id >= VMU_MONSTER_COUNT))
	{
		return NULL;
	}

	ent = G_Spawn();

	if (!ent)
	{
		return NULL;
	}

	ent->classname = (char *)vmu_monster_names[type_id];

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
	case 23: SP_monster_tank(ent); break; /* commander shares tank */
	case 24: SP_misc_insane(ent); break;
	default: break;
	}

	return ent;
}



/*
 * Applies a validated MKV1 v2 payload onto the freshly spawned map.
 * full != 0 restores the player too (explicit load); 0 restores only
 * the world (unit backtrack: pers/position stay live).
 * Returns true on success, false + message in err otherwise.
 */
qboolean
G_ApplyVMUSave(const unsigned char *buf, unsigned len, int full,
	char *err, unsigned errlen)
{
	size_t pos = 0;
	int ok = 1;
	uint8_t magic[4];
	uint8_t ver, flags, map_id, sflags, health, maxhealth, weapon;
	uint16_t itemcount, moncount, entcount, k2n, k5n, crc, check;
	char spawnpoint[VMU_SPAWNPOINT_LEN];
	uint16_t nitems;
	int i, e;
	int *byspawn = NULL;
	uint8_t *kept = NULL;
	int *movelist = NULL;
	int nmovelist = 0;

	if (!buf || (len < VMU_BASE_SIZE))
	{
		if (err)
		{
			Q_strlcpy(err, "payload too small", errlen);
		}

		return false;
	}

	magic[0] = vmu_get_u8(buf, &pos, len, &ok);
	magic[1] = vmu_get_u8(buf, &pos, len, &ok);
	magic[2] = vmu_get_u8(buf, &pos, len, &ok);
	magic[3] = vmu_get_u8(buf, &pos, len, &ok);

	if (!ok || (magic[0] != VMU_MAGIC_0) || (magic[1] != VMU_MAGIC_1) ||
		(magic[2] != VMU_MAGIC_2) || (magic[3] != VMU_MAGIC_3))
	{
		if (err)
		{
			Q_strlcpy(err, "not a MKV1 save", errlen);
		}

		return false;
	}

	ver = vmu_get_u8(buf, &pos, len, &ok);
	crc = vmu_get_u16(buf, &pos, len, &ok);

	if (!ok || (ver != VMU_VERSION))
	{
		if (err)
		{
			Com_sprintf(err, errlen, "unsupported version %d", ver);
		}

		return false;
	}

	check = vmu_fletcher16(buf + 7, len - 7);

	if (check != crc)
	{
		if (err)
		{
			Q_strlcpy(err, "checksum mismatch (corrupt?)", errlen);
		}

		return false;
	}

	flags = vmu_get_u8(buf, &pos, len, &ok);
	(void)flags;
	map_id = vmu_get_u8(buf, &pos, len, &ok);

	if (!ok || (map_id >= VMU_MAP_COUNT) ||
		strcmp(vmu_map_names[map_id], level.mapname) != 0)
	{
		if (err)
		{
			Q_strlcpy(err, "save is for another map", errlen);
		}

		return false;
	}

	sflags = vmu_get_u8(buf, &pos, len, &ok);
	health = vmu_get_u8(buf, &pos, len, &ok);
	maxhealth = vmu_get_u8(buf, &pos, len, &ok);
	weapon = vmu_get_u8(buf, &pos, len, &ok);
	itemcount = vmu_get_u16(buf, &pos, len, &ok);

	if (!ok || (itemcount != (uint16_t)itemlist_len))
	{
		if (err)
		{
			Com_sprintf(err, errlen, "item table changed (%d vs %d)",
				itemcount, itemlist_len);
		}

		return false;
	}

	for (i = 0; i < VMU_SPAWNPOINT_LEN; i++)
	{
		spawnpoint[i] = (char)vmu_get_u8(buf, &pos, len, &ok);
	}

	spawnpoint[VMU_SPAWNPOINT_LEN - 1] = 0;
	(void)spawnpoint;

	nitems = itemcount;

	/* --- serverflags (idempotent: same value as pre-spawn) --- */
	game.serverflags = (int)(sflags & 0xFF);

	/* continuing a session, not starting fresh: keep this across
	   reconnects so ClientConnect never wipes a live loadout */
	game.autosaved = 1;

	/* --- reverse map lump idx -> edictnum --- */
	if (!VMU_SpawnReady())
	{
		if (err)
		{
			Q_strlcpy(err, "no spawn map (reload the map)", errlen);
		}

		return false;
	}

	byspawn = Z_TagMalloc(sizeof(int) * (size_t)VMU_SpawnLumpCount(),
		TAG_SAVEGAME);

	if (!byspawn)
	{
		if (err)
		{
			Q_strlcpy(err, "out of memory", errlen);
		}

		return false;
	}

	kept = Z_TagMalloc((VMU_SpawnLumpCount() + 7) / 8, TAG_SAVEGAME);

	if (!kept)
	{
		Z_Free(byspawn);
		byspawn = NULL;

		if (err)
		{
			Q_strlcpy(err, "out of memory", errlen);
		}

		return false;
	}

	memset(kept, 0, (VMU_SpawnLumpCount() + 7) / 8);

	movelist = Z_TagMalloc(sizeof(int) *
		(size_t)VMU_SpawnLumpCount(), TAG_SAVEGAME);

	if (!movelist)
	{
		Z_Free(byspawn);
		byspawn = NULL;
		Z_Free(kept);
		kept = NULL;

		if (err)
		{
			Q_strlcpy(err, "out of memory", errlen);
		}

		return false;
	}

	for (i = 0; i < VMU_SpawnLumpCount(); i++)
	{
		byspawn[i] = -1;
	}

	for (e = 0; e < num_edicts; e++)
	{
		int sidx;

		if (!g_edicts[e].inuse)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if (sidx < 0)
		{
			continue;
		}

		byspawn[sidx] = e;
	}

	/* --- pers + inventory: always PARSE (cursor must advance),
	   only APPLY on explicit load (backtrack keeps live state) --- */
	{
		gclient_t *cl = &game.clients[0];
		client_persistant_t *pers = &cl->pers;
		gitem_t *weap = NULL;
		edict_t *pent;
		int pfov;
		int inv_tmp;
		char userinfo[MAX_INFO_STRING];
		char netname[16];
		int hand;
		qboolean spectator;

		if (health == 0)
		{
			Z_Free(byspawn);
			Z_Free(kept);

			if (err)
			{
				Q_strlcpy(err, "savegame is from a dead player", errlen);
			}

			return false;
		}

		if (full)
		{
			/* fresh client slate (mirrors PutClientInServer):
			   stale pointers from the previous map (chase_target,
			   ...) would otherwise dangle into freed edicts and
			   crash at random */
			Q_strlcpy(userinfo, cl->pers.userinfo, sizeof(userinfo));
			Q_strlcpy(netname, cl->pers.netname, sizeof(netname));
			hand = cl->pers.hand;
			spectator = cl->pers.spectator;
			Mem_Zero(cl, sizeof(*cl));
			Q_strlcpy(cl->pers.userinfo, userinfo,
				sizeof(cl->pers.userinfo));
			Q_strlcpy(cl->pers.netname, netname,
				sizeof(cl->pers.netname));
			cl->pers.hand = hand;
			cl->pers.spectator = spectator;
			pers = &cl->pers;

			pers->health = (short)health;
			pers->max_health = (short)(maxhealth ? maxhealth : 100);
			pers->savedFlags = 0;
		}

		for (i = 0; i < nitems; i++)
		{
			inv_tmp = (int)vmu_get_u16(buf, &pos, len, &ok);

			if (!ok)
			{
				break;
			}

			if (full)
			{
				pers->inventory[i] = inv_tmp;
			}
		}

		if (!ok)
		{
			Z_Free(byspawn);
			Z_Free(kept);

			if (err)
			{
				Q_strlcpy(err, "truncated inventory", errlen);
			}

			return false;
		}

		if (!full)
		{
			/* backtrack: cursor advanced, live pers untouched */
			goto worldonly;
		}

		/* inventory tail not covered by itemcount (future items) */
		for (; i < MAX_ITEMS; i++)
		{
			pers->inventory[i] = 0;
		}

		pers->power_cubes = 0;
		pers->score = 0;

		/* ammo caps come from the v3 tail below (with
		   PutClientInServer defaults for invalid values) */

		if ((weapon > 0) && (weapon < itemlist_len))
		{
			weap = GetItemByIndex(weapon);

			if (!weap || !weap->pickup)
			{
				weap = NULL;
			}
		}

		if (!weap)
		{
			weap = FindItem("Blaster");
		}

		pers->weapon = weap;
		pers->lastweapon = weap;
		Com_DPrintf("%s: pers weapon=%d (itemcount %d)\n", __func__,
			weap ? (int)(weap - itemlist) : -1, itemcount);
		pers->selected_item = -1;
		pers->game_helpchanged = 0;
		pers->helpchanged = 0;
		cl->resp.coop_respawn = *pers;

		/* edict vitality from pers (what PutClientInServer does via
		   FetchClientEntData; without it the live shell has 0 hp
		   and the death code runs on a connected player) */
		FetchClientEntData(&g_edicts[1]);

		/* --- player body shell (mirrors PutClientInServer, SP) --- */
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
		pent->s.modelindex = 255; /* same as PutClientInServer: without
		                             this ClientThink forces PM_GIB
		                             (no move, floor cam, no gun) */
		pent->s.modelindex2 = 255;
		pent->s.skinnum = 0;
		pent->s.frame = 0;

		Mem_Zero(&cl->ps, sizeof(cl->ps));
		pfov = 90;

		if (cl->pers.userinfo[0])
		{
			pfov = (int)strtol(Info_ValueForKey(cl->pers.userinfo, "fov"),
				(char **)NULL, 10);

			if ((pfov < 1) || (pfov > 160))
			{
				pfov = 90;
			}
		}

		cl->ps.fov = pfov;
		cl->ammo_index = 0;

		if (weap)
		{
			cl->ps.gunindex = SV_ModelIndex(weap->view_model);
			cl->ammo_index = GetWeaponAmmoIndex(weap);
		}

		cl->ps.stats[STAT_HEALTH] = pers->health;

		/* origin/view set from payload below; shell linked there */
	}

worldonly:
	;
	/* --- monsters --- */
	moncount = vmu_get_u16(buf, &pos, len, &ok);

	for (i = 0; i < moncount; i++)
	{
		int sidx, h, cls, mflags, frame;
		float ox, oy, oz, yaw;
		edict_t *ent = NULL;

		sidx = vmu_get_u16(buf, &pos, len, &ok);
		cls = vmu_get_u8(buf, &pos, len, &ok);
		h = vmu_get_u16(buf, &pos, len, &ok);
		ox = vmu_get_f32(buf, &pos, len, &ok);
		oy = vmu_get_f32(buf, &pos, len, &ok);
		oz = vmu_get_f32(buf, &pos, len, &ok);
		yaw = vmu_get_f32(buf, &pos, len, &ok);
		mflags = vmu_get_u8(buf, &pos, len, &ok);
		frame = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (!ok)
		{
			break;
		}

		if (cls == 0)
		{
			int e;

			if ((sidx < 0) || (sidx >= VMU_SpawnLumpCount()))
			{
				continue;
			}

			e = byspawn[sidx];

			if (e < 0)
			{
				continue;
			}

			ent = &g_edicts[e];

			if (!ent->inuse || !VMU_IsMonsterClass(ent->classname))
			{
				continue;
			}

			kept[sidx >> 3] |= (uint8_t)(1 << (sidx & 7));
		}
		else
		{
			/* spawner-created: spawn by type table */
			ent = VMU_SpawnMonsterByType(cls - 1);

			if (!ent || !ent->inuse)
			{
				continue;
			}
		}

		ent->health = (h > 32767) ? 32767 : h;

		if (ent->max_health <= 0)
		{
			ent->max_health = ent->health;
		}

		ent->s.origin[0] = ox;
		ent->s.origin[1] = oy;
		ent->s.origin[2] = oz;
		VectorCopy(ent->s.origin, ent->s.old_origin);
		ent->s.angles[PITCH] = 0.0f;
		ent->s.angles[YAW] = yaw;
		ent->s.angles[ROLL] = 0.0f;
		ent->s.frame = frame;

		if (mflags & VMU_MFLAG_DEAD)
		{
			/* kills persist: visible corpse, no AI. Vanilla keeps
			   corpses solid + shootable (re-gib on more damage). */
			ent->health = 0;
			ent->deadflag = DEAD_DEAD;
			ent->takedamage = DAMAGE_YES;
			ent->solid = SOLID_BBOX;
			ent->movetype = MOVETYPE_NONE;
			ent->think = NULL;
			ent->nextthink = 0.0f;
			ent->enemy = NULL;
			ent->svflags |= SVF_DEADMONSTER;
			SV_LinkEdict(ent);
		}
		else
		{
			SV_LinkEdict(ent);

			if ((mflags & VMU_MFLAG_AGGRO) && full)
			{
				/* saw the player: hunt immediately */
				ent->enemy = &g_edicts[1];
				ent->show_hostile = level.time + 1.0f;
			}
		}
	}

	if (!ok)
	{
		goto applyfail;
	}

	/* cull live monsters the save doesn't know: they were dead
	   when it was written (fresh spawns respawn everything).
	   Spawner-spawned live ones keep their lump-free identity. */
	for (e = 0; e < num_edicts; e++)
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

		sidx = VMU_SpawnIndex(e);

		if (sidx < 0)
		{
			continue;
		}

		if (!(kept[sidx >> 3] & (uint8_t)(1 << (sidx & 7))))
		{
			G_FreeEdict(ent);
		}
	}

	/* --- statemask --- */
	entcount = vmu_get_u16(buf, &pos, len, &ok);

	if (!ok || (entcount != VMU_SpawnLumpCount()))
	{
		if (err)
		{
			Com_sprintf(err, errlen, "entity count changed (%d vs %d)",
				entcount, VMU_SpawnLumpCount());
		}

		goto applyfail;
	}

	if (pos + (entcount + 7) / 8 > len)
	{
		ok = 0;
		goto applyfail;
	}

	for (i = 0; i < entcount; i++)
	{
		uint8_t cls;
		int isseen, set;

		if (!(buf[pos + (i >> 3)] & (uint8_t)(1 << (i & 7))))
		{
			continue;
		}

		cls = VMU_SpawnClass(i);
		isseen = (byspawn[i] >= 0);

		if ((cls == VMU_CLS_TRIGGER) || (cls == VMU_CLS_ITEM) ||
			(cls == VMU_CLS_WALL))
		{
			/* consumed/destroyed: remove if still around */
			set = isseen;
		}
		else if ((cls == VMU_CLS_MOVER) || (cls == VMU_CLS_BUTTON))
		{
			/* movers snap later (deferred past the v6 moving
			   section, which relaunches mid-travel ones first) */
			if (isseen)
			{
				movelist[nmovelist++] = i;
			}

			continue;
		}
		else
		{
			continue;
		}

		if (set)
		{
			edict_t *ent = &g_edicts[byspawn[i]];

			if (!ent->inuse)
			{
				continue;
			}

			G_FreeEdict(ent);
		}
	}

	pos += (entcount + 7) / 8;

	/* --- kind-2: damaged walls (restore exact health) --- */
	k2n = vmu_get_u16(buf, &pos, len, &ok);

	for (i = 0; i < k2n; i++)
	{
		int kind, idx, h, e;

		kind = vmu_get_u8(buf, &pos, len, &ok);
		idx = vmu_get_u16(buf, &pos, len, &ok);
		h = vmu_get_u16(buf, &pos, len, &ok);

		if (!ok || (kind != 2))
		{
			break;
		}

		if ((idx < 0) || (idx >= VMU_SpawnLumpCount()))
		{
			continue;
		}

		e = byspawn[idx];

		if (e < 0)
		{
			continue;
		}

		{
			edict_t *ent = &g_edicts[e];

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if ((strcmp(ent->classname, "func_wall") != 0) &&
				(strcmp(ent->classname, "func_explosive") != 0))
			{
				continue;
			}

			ent->health = h;
		}
	}

	if (!ok)
	{
		goto applyfail;
	}

	/* --- kind-5: player-dropped items (respawn via Drop_Item) --- */
	k5n = vmu_get_u16(buf, &pos, len, &ok);

	for (i = 0; i < k5n; i++)
	{
		int kind, iid;
		float ox, oy, oz;
		gitem_t *it;
		edict_t *dropped;

		kind = vmu_get_u8(buf, &pos, len, &ok);
		iid = vmu_get_u8(buf, &pos, len, &ok);
		ox = vmu_get_f32(buf, &pos, len, &ok);
		oy = vmu_get_f32(buf, &pos, len, &ok);
		oz = vmu_get_f32(buf, &pos, len, &ok);

		if (!ok || (kind != 5))
		{
			break;
		}

		if ((iid <= 0) || (iid >= itemlist_len))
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
		/* settled state (not mid-toss): a fresh Drop_Item is
		   untouchable for 1s via drop_temp_touch + owner, but the
		   restore happens whole level-times later, so the stale
		   nextthink/owner would ghost the item for minutes */
		dropped->touch = Touch_Item;
		dropped->think = NULL;
		dropped->nextthink = 0.0f;
		dropped->owner = NULL;
		SV_LinkEdict(dropped);
	}

	if (!ok)
	{
		goto applyfail;
	}

	/* --- player record: always PARSE (cursor must advance),
	   only APPLY on explicit load (backtrack keeps live state) --- */
	{
		float ox, oy, oz, pi, ya;
		uint8_t pflags;

		ox = vmu_get_f32(buf, &pos, len, &ok);
		oy = vmu_get_f32(buf, &pos, len, &ok);
		oz = vmu_get_f32(buf, &pos, len, &ok);
		pi = vmu_get_f32(buf, &pos, len, &ok);
		ya = vmu_get_f32(buf, &pos, len, &ok);
		pflags = vmu_get_u8(buf, &pos, len, &ok);

		if (!ok)
		{
			goto applyfail;
		}

		if (full)
		{
			edict_t *pent = &g_edicts[1];

			if (pflags & 2)
			{
			/* exact respawn: same world, same spot is safe */
			pent->s.origin[0] = ox;
			pent->s.origin[1] = oy;
			pent->s.origin[2] = oz;
			VectorCopy(pent->s.origin, pent->s.old_origin);
			pent->s.angles[PITCH] = 0.0f;
			pent->s.angles[YAW] = ya;
			pent->s.angles[ROLL] = 0.0f;
			VectorCopy(pent->s.angles, pent->client->ps.viewangles);
			VectorCopy(pent->s.angles, pent->client->v_angle);
			pent->client->v_angle[PITCH] = pi;
			pent->client->ps.viewangles[PITCH] = pi;
			pent->client->ps.pmove.origin[0] = (int)(ox * 8.0f);
			pent->client->ps.pmove.origin[1] = (int)(oy * 8.0f);
			pent->client->ps.pmove.origin[2] = (int)(oz * 8.0f);

			/* the client cleared its viewangles on connect, so the
			   server must compensate with delta angles (as the
			   classic load and fresh spawn paths both do) */
			for (i = 0; i < 3; i++)
			{
				pent->client->ps.pmove.delta_angles[i] =
					ANGLE2SHORT(pent->client->ps.viewangles[i]);
			}
		}
		else
		{
			/* no exact spot (saved mid-air etc): spawn at the
			   level entry like a fresh connect, keep the loadout */
			vec3_t spawn_origin, spawn_angles;

			SelectSpawnPoint(pent, spawn_origin, spawn_angles);
			VectorCopy(spawn_origin, pent->s.origin);
			pent->s.origin[2] += 1.0f; /* make sure off ground */
			VectorCopy(pent->s.origin, pent->s.old_origin);
			pent->s.angles[PITCH] = 0.0f;
			pent->s.angles[YAW] = spawn_angles[YAW];
			pent->s.angles[ROLL] = 0.0f;
			VectorCopy(pent->s.angles, pent->client->ps.viewangles);
			VectorCopy(pent->s.angles, pent->client->v_angle);
			pent->client->ps.pmove.origin[0] =
				(int)(pent->s.origin[0] * 8.0f);
			pent->client->ps.pmove.origin[1] =
				(int)(pent->s.origin[1] * 8.0f);
			pent->client->ps.pmove.origin[2] =
				(int)(pent->s.origin[2] * 8.0f);

			/* same delta compensation as the exact branch */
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

		/* force the current weapon up (as a fresh spawn does) */
		pent->client->newweapon = pent->client->pers.weapon;
		ChangeWeapon(pent);

		/* ducking is a pmove flag (free v3 bit, no format cost) */
		if (pflags & 4)
		{
			pent->client->ps.pmove.pm_flags |= PMF_DUCKED;
		}
	}
	}

	/* --- v3 tail: ammo caps, secrets, used counters --- */
	{
		client_persistant_t *pers = &game.clients[0].pers;
		static const int maxdefs[6] = {200, 100, 50, 50, 200, 50};
		int *caps[6];
		uint16_t raw[6];
		int ci, cn, k;
		uint16_t fsec;

		caps[0] = &pers->max_bullets;
		caps[1] = &pers->max_shells;
		caps[2] = &pers->max_rockets;
		caps[3] = &pers->max_grenades;
		caps[4] = &pers->max_cells;
		caps[5] = &pers->max_slugs;

		vmu_get_u16v(buf, &pos, len, raw, 6, &ok);

		for (ci = 0; ok && (ci < 6); ci++)
		{
			int v = (int)raw[ci];

			/* world-only backtrack keeps the live loadout */
			if (!full)
			{
				continue;
			}

			if ((v < 1) || (v > 9999))
			{
				v = maxdefs[ci];
			}

			*caps[ci] = v;
		}

		fsec = vmu_get_u16(buf, &pos, len, &ok);

		if (ok)
		{
			if (fsec > 999)
			{
				fsec = 0;
			}

			level.found_secrets = (int)fsec;
		}

		cn = (int)vmu_get_u16(buf, &pos, len, &ok);

		for (k = 0; ok && (k < cn); k++)
		{
			int lump, cnt;

			lump = (int)vmu_get_u16(buf, &pos, len, &ok);
			cnt = (int)vmu_get_u16(buf, &pos, len, &ok);

			if (!ok)
			{
				break;
			}

			if ((lump < 0) || (lump >= VMU_SpawnLumpCount()))
			{
				continue;
			}

			if ((cnt < 1) || (cnt > 9999))
			{
				continue;
			}

			if (byspawn[lump] < 0)
			{
				continue;
			}

			{
				edict_t *cent = &g_edicts[byspawn[lump]];

				if (cent->inuse && cent->classname &&
					(strcmp(cent->classname,
						"trigger_counter") == 0))
				{
					cent->count = cnt;
				}
			}
		}

		if (!ok)
		{
			goto applyfail;
		}
	}

	/* --- v4 tail: power cubes + powerup timers (frames left) --- */
	{
		client_persistant_t *pers4 = &game.clients[0].pers;
		gclient_t *pcl = &game.clients[0];
		uint16_t t4[5];
		int cubes, quad, invuln, breath, enviro;

		vmu_get_u16v(buf, &pos, len, t4, 5, &ok);

		if (!ok)
		{
			goto applyfail;
		}

		cubes = (int)t4[0];
		quad = (int)t4[1];
		invuln = (int)t4[2];
		breath = (int)t4[3];
		enviro = (int)t4[4];

		/* world-only backtrack keeps the live player state */
		if (full)
		{
			if ((cubes < 0) || (cubes > 9999))
			{
				cubes = 0;
			}

			pers4->power_cubes = cubes;
			pcl->quad_framenum = (quad > 0) ?
				(float)(level.framenum + quad) : 0.0f;
			pcl->invincible_framenum = (invuln > 0) ?
				(float)(level.framenum + invuln) : 0.0f;
			pcl->breather_framenum = (breath > 0) ?
				(float)(level.framenum + breath) : 0.0f;
			pcl->enviro_framenum = (enviro > 0) ?
				(float)(level.framenum + enviro) : 0.0f;
		}
	}

	/* --- v5 tail: spawned explosives + moved trains --- */
	{
		int xn, k;

		xn = (int)vmu_get_u16(buf, &pos, len, &ok);

		for (k = 0; ok && (k < xn); k++)
		{
			int lump = (int)vmu_get_u16(buf, &pos, len, &ok);

			if (!ok)
			{
				break;
			}

			if ((lump < 0) || (lump >= VMU_SpawnLumpCount()))
			{
				continue;
			}

			if (byspawn[lump] < 0)
			{
				continue;
			}

			{
				edict_t *xent = &g_edicts[byspawn[lump]];

				if (xent->inuse && xent->classname &&
					(((strcmp(xent->classname,
						"func_explosive") == 0) ||
					(strcmp(xent->classname,
						"func_wall") == 0)) &&
					(xent->spawnflags & 1) &&
					(xent->solid != SOLID_BSP)))
				{
					/* same as func_explosive_spawn /
					   func_wall spawn logic */
					xent->solid = SOLID_BSP;
					xent->svflags &= ~SVF_NOCLIENT;

					if (!(xent->spawnflags & 2))
					{
						xent->use = NULL;
					}

					KillBox(xent);
					SV_LinkEdict(xent);
				}
			}
		}

		if (!ok)
		{
			goto applyfail;
		}
	}

	{
		int tn, k;

		tn = (int)vmu_get_u16(buf, &pos, len, &ok);

		for (k = 0; ok && (k < tn); k++)
		{
			int lump, stopped, e2;
			float ox, oy, oz, dx, dy, dz;
			edict_t *tent = NULL;
			edict_t *corner = NULL;

			lump = (int)vmu_get_u16(buf, &pos, len, &ok);
			ox = vmu_get_f32(buf, &pos, len, &ok);
			oy = vmu_get_f32(buf, &pos, len, &ok);
			oz = vmu_get_f32(buf, &pos, len, &ok);
			dx = vmu_get_f32(buf, &pos, len, &ok);
			dy = vmu_get_f32(buf, &pos, len, &ok);
			dz = vmu_get_f32(buf, &pos, len, &ok);
			stopped = (int)vmu_get_u8(buf, &pos, len, &ok);

			if (!ok)
			{
				break;
			}

			if ((lump < 0) || (lump >= VMU_SpawnLumpCount()))
			{
				continue;
			}

			if (byspawn[lump] < 0)
			{
				continue;
			}

			tent = &g_edicts[byspawn[lump]];

			if (!tent->inuse || !tent->classname ||
				(strcmp(tent->classname, "func_train") != 0))
			{
				continue;
			}

			/* re-anchor the resume target to the saved corner */
			for (e2 = 0; e2 < num_edicts; e2++)
			{
				edict_t *cent = &g_edicts[e2];

				if (!cent->inuse || !cent->classname)
				{
					continue;
				}

				if (strcmp(cent->classname, "path_corner") != 0)
				{
					continue;
				}

				if ((cent->s.origin[0] == dx) &&
					(cent->s.origin[1] == dy) &&
					(cent->s.origin[2] == dz))
				{
					corner = cent;
					break;
				}
			}

			if (!corner)
			{
				continue;
			}

			tent->s.origin[0] = ox;
			tent->s.origin[1] = oy;
			tent->s.origin[2] = oz;
			VectorCopy(tent->s.origin, tent->s.old_origin);
			tent->target_ent = corner;
			tent->target = corner->target;

			if (stopped)
			{
				tent->spawnflags &= ~TRAIN_START_ON;
				VectorClear(tent->velocity);
				tent->think = NULL;
				tent->nextthink = 0.0f;
			}
			else
			{
				train_resume(tent);
			}

			if (MV(tent)->sound_middle)
			{
				tent->s.sound = MV(tent)->sound_middle;
			}

			SV_LinkEdict(tent);
		}

		if (!ok)
		{
			goto applyfail;
		}
	}

	/* --- v6 tail: lasers, goals, moving movers (resume) --- */
	{
		int ln, k, fgoals;

		ln = (int)vmu_get_u16(buf, &pos, len, &ok);

		for (k = 0; ok && (k < ln); k++)
		{
			int lump = (int)vmu_get_u16(buf, &pos, len, &ok);
			int on = (int)vmu_get_u8(buf, &pos, len, &ok);

			if (!ok)
			{
				break;
			}

			if ((lump < 0) || (lump >= VMU_SpawnLumpCount()))
			{
				continue;
			}

			if (byspawn[lump] < 0)
			{
				continue;
			}

			{
				edict_t *lent = &g_edicts[byspawn[lump]];

				if (!lent->inuse || !lent->classname ||
					(strcmp(lent->classname,
						"target_laser") != 0))
				{
					continue;
				}

				if (on)
				{
					target_laser_on(lent);
				}
				else
				{
					target_laser_off(lent);
				}
			}
		}

		if (!ok)
		{
			goto applyfail;
		}

		fgoals = (int)vmu_get_u16(buf, &pos, len, &ok);

		if (ok)
		{
			if (fgoals > 999)
			{
				fgoals = 0;
			}

			level.found_goals = fgoals;
		}

		{
			int mn = (int)vmu_get_u16(buf, &pos, len, &ok);

			for (k = 0; ok && (k < mn); k++)
			{
				int lump = (int)vmu_get_u16(buf, &pos, len,
					&ok);
				int dir = (int)vmu_get_u8(buf, &pos, len,
					&ok);
				float ox = vmu_get_f32(buf, &pos, len, &ok);
				float oy = vmu_get_f32(buf, &pos, len, &ok);
				float oz = vmu_get_f32(buf, &pos, len, &ok);
				edict_t *ment;
				int m;

				if (!ok)
				{
					break;
				}

				if ((lump < 0) ||
					(lump >= VMU_SpawnLumpCount()))
				{
					continue;
				}

				if (byspawn[lump] < 0)
				{
					continue;
				}

				ment = &g_edicts[byspawn[lump]];

				if (!ment->inuse || !ment->classname ||
					!ment->move_data)
				{
					continue;
				}

				/* invalidate the deferred snap: motion
				   resumes instead of teleporting */
				for (m = 0; m < nmovelist; m++)
				{
					if (movelist[m] == lump)
					{
						movelist[m] = -1;
						break;
					}
				}

				/* resume from the saved spot, not from rest */
				ment->s.origin[0] = ox;
				ment->s.origin[1] = oy;
				ment->s.origin[2] = oz;
				VectorCopy(ment->s.origin, ment->s.old_origin);

				if (!strcmp(ment->classname,
					"func_door_rotating"))
				{
					AngleMove_Calc(ment, dir ?
						door_hit_top :
						door_hit_bottom);
				}
				else if (dir)
				{
					if (!strcmp(ment->classname,
						"func_plat"))
					{
						/* go_down ends at end_origin */
						MV(ment)->state = STATE_DOWN;
						Move_Calc(ment,
							MV(ment)->end_origin,
							plat_hit_bottom);
					}
					else
					{
						MV(ment)->state = STATE_UP;
						Move_Calc(ment,
							MV(ment)->end_origin,
							door_hit_top);
					}
				}
				else
				{
					if (!strcmp(ment->classname,
						"func_plat"))
					{
						/* go_up ends at start_origin */
						MV(ment)->state = STATE_UP;
						Move_Calc(ment,
							MV(ment)->start_origin,
							plat_hit_top);
					}
					else
					{
						MV(ment)->state = STATE_DOWN;
						Move_Calc(ment,
							MV(ment)->start_origin,
							door_hit_bottom);
					}
				}

				/* portals open when motion starts,
				   like door_use does */
				if (!strcmp(ment->classname, "func_door") ||
					!strcmp(ment->classname,
						"func_door_rotating"))
				{
					door_use_areaportals(ment, dir);
				}

				if (MV(ment)->sound_middle)
				{
					ment->s.sound =
						MV(ment)->sound_middle;
				}
			}

			if (!ok)
			{
				goto applyfail;
			}
		}
	}

	/* --- deferred mover snaps (stuck at an end pose) --- */
	{
		int k;

		for (k = 0; k < nmovelist; k++)
		{
			int lump = movelist[k];
			edict_t *ent;
			moveinfo_t *mv;
			vec3_t a, b;
			int to_end;

			if ((lump < 0) || (lump >= VMU_SpawnLumpCount()))
			{
				continue;
			}

			if (byspawn[lump] < 0)
			{
				continue;
			}

			ent = &g_edicts[byspawn[lump]];

			if (!ent->inuse || !ent->classname || !ent->move_data)
			{
				continue;
			}

			mv = MV(ent);

			/* the mask bit is authoritative: it was set because
			   the mover was away from rest. Rest is pos1 except
			   for untargeted plats (pos2). */
			if (strcmp(ent->classname, "func_door_rotating") == 0)
			{
				VectorCopy(mv->start_angles, a);
				VectorCopy(mv->end_angles, b);
				to_end = 1;
			}
			else if (strcmp(ent->classname, "func_button") == 0)
			{
				VectorCopy(mv->start_origin, a);
				VectorCopy(mv->end_origin, b);
				to_end = 1;
			}
			else if ((strcmp(ent->classname, "func_plat") == 0) &&
				!ent->targetname)
			{
				VectorCopy(mv->start_origin, a);
				VectorCopy(mv->end_origin, b);
				to_end = 0;
			}
			else
			{
				VectorCopy(mv->start_origin, a);
				VectorCopy(mv->end_origin, b);
				to_end = 1;
			}

			if (strcmp(ent->classname, "func_door_rotating") == 0)
			{
				if (to_end)
				{
					VectorCopy(b, ent->s.angles);
				}
				else
				{
					VectorCopy(a, ent->s.angles);
				}
			}
			else
			{
				if (to_end)
				{
					VectorCopy(b, ent->s.origin);
				}
				else
				{
					VectorCopy(a, ent->s.origin);
				}

				VectorCopy(ent->s.origin, ent->s.old_origin);
			}

			MV(ent)->state = to_end ? STATE_TOP : STATE_BOTTOM;
			ent->nextthink = 0.0f;

			/* doors gate areaportals: a snapped-open door
			   with a closed portal renders void behind it */
			if ((strcmp(ent->classname, "func_door") == 0) ||
				(strcmp(ent->classname,
					"func_door_rotating") == 0))
			{
				door_use_areaportals(ent, to_end);
			}

			SV_LinkEdict(ent);
		}
	}

	Com_DPrintf("%s: applied full=%d inuse=%d org=(%.0f %.0f %.0f)\n",
		__func__, full, (int)g_edicts[1].inuse,
		g_edicts[1].s.origin[0], g_edicts[1].s.origin[1], g_edicts[1].s.origin[2]);
	Z_Free(byspawn);
	Z_Free(kept);
	Z_Free(movelist);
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

	if (movelist)
	{
		Z_Free(movelist);
	}

	if (err && !err[0])
	{
		Q_strlcpy(err, "payload truncated", errlen);
	}

	return false;
}

/* Live-state census for debugging restores (safe anywhere, no files).
   Shows whether the player shell is sane and how many monsters the
   spawn map knows about vs how many are alive. */
