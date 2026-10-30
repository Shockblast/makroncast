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
 * MKV1 writer: G_BuildVMUSave (live state -> payload).
 *
 * Split from savegame.c (MKV1 VMU checkpoint block).
 *
 * =======================================================================
 */

#include "../../common/header/common.h" // YQ2ARCH
#include "../../common/header/vmu.h"
#include "../header/local.h"
#include "savegame_vmu.h"

static qboolean
VMU_IsMonsterEdict(const edict_t *ent)
{
	if (!ent || !ent->inuse || !ent->classname)
	{
		return false;
	}

	if ((strncmp(ent->classname, "monster_", 8) != 0) &&
		(strcmp(ent->classname, "misc_insane") != 0))
	{
		return false;
	}

	/* live or finished dead (corpse restores as decoration, no AI).
	   Still-dying monsters (think scheduled) are skipped: freezing
	   a mid-death frame looks wrong, and vanishing matches a kill.
	   Finished corpses keep a stale think with nextthink == 0. */
	if ((ent->health <= 0) && (ent->nextthink != 0))
	{
		return false;
	}

	return true;
}

/*
 * Build the MKV1 v2 payload for the current map from live state.
 * Returns true on success (outlen = bytes used). On failure returns
 * false with a human-readable message in err.
 */
qboolean
G_BuildVMUSave(unsigned char *buf, unsigned cap, unsigned *outlen, char *err,
	unsigned errlen)
{
	edict_t *player;
	client_persistant_t *pers;
	size_t pos = 0;
	size_t crcpos;
	int ok = 1;
	int i, mid, sk, nitems;
	int moncount = 0;
	size_t moncountpos, entcountpos;
	uint16_t u16;
	uint8_t *seen = NULL;

	if (!buf || (cap < VMU_BASE_SIZE) || !outlen)
	{
		if (err)
		{
			Q_strlcpy(err, "bad buffer", errlen);
		}

		return false;
	}

	if (!game.clients || (game.maxclients != 1))
	{
		if (err)
		{
			Q_strlcpy(err, "VMU saves are single-player only", errlen);
		}

		return false;
	}

	player = &g_edicts[1];

	if (!player->inuse || !player->client)
	{
		if (err)
		{
			Q_strlcpy(err, "no live player", errlen);
		}

		return false;
	}

	pers = &player->client->pers;

	if (pers->health <= 0)
	{
		if (err)
		{
			Q_strlcpy(err, "can't save while dead", errlen);
		}

		return false;
	}

	mid = vmu_map_id(level.mapname);

	if (mid < 0)
	{
		if (err)
		{
			Com_sprintf(err, errlen, "map '%s' has no VMU id",
				level.mapname);
		}

		return false;
	}

	if (!VMU_SpawnReady())
	{
		if (err)
		{
			Q_strlcpy(err, "no spawn map (reload the map)", errlen);
		}

		return false;
	}

	nitems = itemlist_len;

	if ((nitems <= 0) || (nitems > VMU_MAX_INVENTORY))
	{
		if (err)
		{
			Com_sprintf(err, errlen, "bad item count %d", nitems);
		}

		return false;
	}

	if (strlen(game.spawnpoint) >= VMU_SPAWNPOINT_LEN)
	{
		if (err)
		{
			Q_strlcpy(err, "spawnpoint name too long", errlen);
		}

		return false;
	}

	/* --- base header --- */
	vmu_put_u8(buf, &pos, cap, (uint8_t)VMU_MAGIC_0, &ok);
	vmu_put_u8(buf, &pos, cap, (uint8_t)VMU_MAGIC_1, &ok);
	vmu_put_u8(buf, &pos, cap, (uint8_t)VMU_MAGIC_2, &ok);
	vmu_put_u8(buf, &pos, cap, (uint8_t)VMU_MAGIC_3, &ok);
	vmu_put_u8(buf, &pos, cap, (uint8_t)VMU_VERSION, &ok);
	crcpos = pos;
	vmu_put_u16(buf, &pos, cap, 0, &ok);

	if (skill)
	{
		sk = (int)skill->value;
	}
	else
	{
		sk = (int)Cvar_VariableValue("skill");
	}

	if (sk < 0)
	{
		sk = 0;
	}

	if (sk > 3)
	{
		sk = 3;
	}

	vmu_put_u8(buf, &pos, cap, (uint8_t)(sk & 3), &ok);
	vmu_put_u8(buf, &pos, cap, (uint8_t)mid, &ok);
	vmu_put_u8(buf, &pos, cap, (uint8_t)(game.serverflags & 0xFF), &ok);

	if (game.serverflags & ~0xFF)
	{
		Com_DPrintf("%s: serverflags truncated (0x%x)\n", __func__,
			game.serverflags);
	}

	u16 = (uint16_t)pers->health;

	if (pers->health > 255)
	{
		u16 = 255;
	}

	vmu_put_u8(buf, &pos, cap, (uint8_t)u16, &ok);

	u16 = (uint16_t)pers->max_health;

	if (pers->max_health > 255)
	{
		u16 = 255;
	}

	if (pers->max_health < 1)
	{
		u16 = 100;
	}

	vmu_put_u8(buf, &pos, cap, (uint8_t)u16, &ok);

	if (pers->weapon)
	{
		int wi = ITEM_INDEX(pers->weapon);

		if ((wi < 0) || (wi > 255))
		{
			wi = 0;
		}

		vmu_put_u8(buf, &pos, cap, (uint8_t)wi, &ok);
	}
	else
	{
		vmu_put_u8(buf, &pos, cap, 0, &ok);
	}

	vmu_put_u16(buf, &pos, cap, (uint16_t)nitems, &ok);

	{
		char sp[VMU_SPAWNPOINT_LEN];

		memset(sp, 0, sizeof(sp));
		Q_strlcpy(sp, game.spawnpoint, sizeof(sp));
		vmu_put_bytes(buf, &pos, cap, sp, sizeof(sp), &ok);
	}

	for (i = 0; i < nitems; i++)
	{
		int v = pers->inventory[i];

		if (v < 0)
		{
			v = 0;
		}

		if (v > 65535)
		{
			v = 65535;
		}

		vmu_put_u16(buf, &pos, cap, (uint16_t)v, &ok);
	}

	/* --- live monsters --- */
	moncountpos = pos;
	vmu_put_u16(buf, &pos, cap, 0, &ok);

	for (i = 0; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];
		int sidx, mtype, h;
		uint8_t mflags;

		if (!VMU_IsMonsterEdict(ent))
		{
			continue;
		}

		sidx = VMU_SpawnIndex(i);

		if (sidx < 0)
		{
			/* spawner-created: escape record with type id */
			mtype = vmu_monster_id(ent->classname) + 1;

			if (mtype <= 0)
			{
				Com_DPrintf("%s: unknown monster '%s', skipped\n",
					__func__, ent->classname ? ent->classname : "?");
				continue;
			}

			vmu_put_u16(buf, &pos, cap, (uint16_t)VMU_SPAWN_NONE, &ok);
			vmu_put_u8(buf, &pos, cap, (uint8_t)mtype, &ok);
		}
		else
		{
			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			vmu_put_u8(buf, &pos, cap, 0, &ok);
		}

		h = ent->health;

		if (h < 0)
		{
			h = 0;
		}

		if (h > 65535)
		{
			h = 65535;
		}

		vmu_put_u16(buf, &pos, cap, (uint16_t)h, &ok);
		vmu_put_f32(buf, &pos, cap, ent->s.origin[0], &ok);
		vmu_put_f32(buf, &pos, cap, ent->s.origin[1], &ok);
		vmu_put_f32(buf, &pos, cap, ent->s.origin[2], &ok);
		vmu_put_f32(buf, &pos, cap, ent->s.angles[1], &ok);

		mflags = 0;

		if (ent->enemy == player)
		{
			mflags |= VMU_MFLAG_AGGRO;
		}

		if (ent->health <= 0)
		{
			mflags |= VMU_MFLAG_DEAD;
		}

		vmu_put_u8(buf, &pos, cap, mflags, &ok);

		/* current animation frame (live resumes mid-anim,
		   corpses keep their death pose) */
		if ((ent->s.frame < 0) || (ent->s.frame > 65535))
		{
			vmu_put_u16(buf, &pos, cap, 0, &ok);
		}
		else
		{
			vmu_put_u16(buf, &pos, cap,
				(uint16_t)ent->s.frame, &ok);
		}

		moncount++;
	}

	if (!ok)
	{
		goto toosmall;
	}

	/* patch monster count */
	{
		uint8_t *p = buf + moncountpos;

		p[0] = (uint8_t)(moncount & 0xFF);
		p[1] = (uint8_t)((moncount >> 8) & 0xFF);
	}

	/* --- statemask: walk live edicts, mark seen, emit live deltas --- */
	seen = Z_TagMalloc((VMU_SpawnLumpCount() + 7) / 8, TAG_SAVEGAME);

	if (!seen)
	{
		goto toosmall;
	}

	memset(seen, 0, (VMU_SpawnLumpCount() + 7) / 8);

	/* live pass: mark seen; live movers set their bit inline
	   (edict known: no reverse lookup, no O(n^2)) */
	for (i = 0; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];
		int sidx;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(i);

		if (sidx < 0)
		{
			continue;
		}

		seen[sidx >> 3] |= (uint8_t)(1 << (sidx & 7));
	}

	/* entcount + zeroed mask; bits set inline below */
	entcountpos = pos;
	vmu_put_u16(buf, &pos, cap, (uint16_t)VMU_SpawnLumpCount(), &ok);

	{
		size_t maskpos = pos;
		int nbytes, b;

		nbytes = (VMU_SpawnLumpCount() + 7) / 8;

		for (b = 0; b < nbytes; b++)
		{
			vmu_put_u8(buf, &pos, cap, 0, &ok);
		}

		if (!ok)
		{
			goto toosmall;
		}

		/* single pass over lump indices would need a reverse map;
		   instead fold the mover check into the live walk above by
		   re-walking live edicts (each knows its spawn idx) */
		for (i = 0; i < num_edicts; i++)
		{
			edict_t *ent = &g_edicts[i];
			int sidx;

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(i);

			if (sidx < 0)
			{
				continue;
			}

			if ((VMU_SpawnClass(sidx) == VMU_CLS_MOVER) ||
				(VMU_SpawnClass(sidx) == VMU_CLS_BUTTON))
			{
				int moved = 0;

				/* Rest pose per class (START_OPEN-safe: the spawn
				   functions normalize pos1 to the rest pose):
				   linear door rest = pos1, rotating rest = pos1
				   angles, plat rest = pos1 iff targeted else pos2. */
				if (strcmp(ent->classname, "func_button") == 0)
				{
					/* only stuck-forever buttons (wait -1) hold
					   state; timed ones reset like a fresh spawn */
					if ((ent->wait < 0) &&
						VectorCompare(ent->s.origin, ent->pos2))
					{
						moved = 1;
					}
				}
				else if (strcmp(ent->classname, "func_plat") == 0)
				{
					if (ent->targetname)
					{
						moved = !VectorCompare(ent->s.origin,
							ent->pos1);
					}
					else
					{
						moved = !VectorCompare(ent->s.origin,
							ent->pos2);
					}
				}
				else if (strcmp(ent->classname,
						"func_door_rotating") == 0)
				{
					moved = !VectorCompare(ent->s.angles,
						ent->pos1);
				}
				else
				{
					moved = !VectorCompare(ent->s.origin,
						ent->pos1);
				}

				if (moved)
				{
					buf[maskpos + (sidx >> 3)] |=
						(uint8_t)(1 << (sidx & 7));
				}
			}
		}

		/* gone-consumed entities (freed by pickup/fire/destroy) */
		for (i = 0; i < VMU_SpawnLumpCount(); i++)
		{
			uint8_t cls = VMU_SpawnClass(i);
			int isseen = (seen[i >> 3] >> (i & 7)) & 1;

			if (isseen)
			{
				continue;
			}

			if ((cls == VMU_CLS_TRIGGER) || (cls == VMU_CLS_ITEM) ||
				(cls == VMU_CLS_WALL))
			{
				buf[maskpos + (i >> 3)] |= (uint8_t)(1 << (i & 7));
			}
		}

		(void)entcountpos;
	}

	/* --- kind-2: damaged-but-alive walls/explosives --- */
	{
		size_t k2pos;
		int k2n = 0;
		int e;

		k2pos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx, h;

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if ((strcmp(ent->classname, "func_wall") != 0) &&
				(strcmp(ent->classname, "func_explosive") != 0) &&
				(strcmp(ent->classname, "misc_explobox") != 0))
			{
				continue;
			}

			/* health 0 = indestructible wall: nothing to store.
			   Damaged walls and live explosives always carry
			   their exact health (no max is tracked). */
			if (ent->health <= 0)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(e);

			if (sidx < 0)
			{
				continue;
			}

			h = ent->health;

			if (h < 0)
			{
				h = 0;
			}

			if (h > 65535)
			{
				h = 65535;
			}

			vmu_put_u8(buf, &pos, cap, 2, &ok);
			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			vmu_put_u16(buf, &pos, cap, (uint16_t)h, &ok);
			k2n++;
		}

		if (ok)
		{
			buf[k2pos] = (uint8_t)(k2n & 0xFF);
			buf[k2pos + 1] = (uint8_t)((k2n >> 8) & 0xFF);
		}
	}

	/* --- kind-5: player-dropped items (no spawn index) --- */
	{
		size_t k5pos;
		int k5n = 0;
		int e;

		k5pos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx = VMU_SpawnIndex(e);
			int iid;

			if (!ent->inuse || !ent->classname || !ent->item)
			{
				continue;
			}

			if (sidx >= 0)
			{
				continue;
			}

			iid = ITEM_INDEX(ent->item);

			if ((iid < 0) || (iid > 255))
			{
				continue;
			}

			vmu_put_u8(buf, &pos, cap, 5, &ok);
			vmu_put_u8(buf, &pos, cap, (uint8_t)iid, &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[0], &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[1], &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[2], &ok);
			k5n++;
		}

		if (ok)
		{
			buf[k5pos] = (uint8_t)(k5n & 0xFF);
			buf[k5pos + 1] = (uint8_t)((k5n >> 8) & 0xFF);
		}
	}

	/* --- player tail --- */
	{
		uint8_t pflags = 0;

		vmu_put_f32(buf, &pos, cap, player->s.origin[0], &ok);
		vmu_put_f32(buf, &pos, cap, player->s.origin[1], &ok);
		vmu_put_f32(buf, &pos, cap, player->s.origin[2], &ok);
		vmu_put_f32(buf, &pos, cap, player->client->v_angle[0], &ok);
		vmu_put_f32(buf, &pos, cap, player->client->v_angle[1], &ok);

		if (player->groundentity)
		{
			pflags |= 1;	/* onground */
			pflags |= 2;	/* exact-respawn allowed */
		}

		if (player->client->ps.pmove.pm_flags & PMF_DUCKED)
		{
			pflags |= 4;	/* ducking (bit 3 was free) */
		}

		vmu_put_u8(buf, &pos, cap, pflags, &ok);
	}

	/* --- v3 tail: ammo caps, secrets, used counters --- */
	{
		uint16_t caps[6];
		int ci, e, cn = 0;
		size_t cpos;
		int raw[6];

		raw[0] = pers->max_bullets;
		raw[1] = pers->max_shells;
		raw[2] = pers->max_rockets;
		raw[3] = pers->max_grenades;
		raw[4] = pers->max_cells;
		raw[5] = pers->max_slugs;

		for (ci = 0; ci < 6; ci++)
		{
			if ((raw[ci] < 1) || (raw[ci] > 9999))
			{
				caps[ci] = 0;
			}
			else
			{
				caps[ci] = (uint16_t)raw[ci];
			}
		}

		vmu_put_u16v(buf, &pos, cap, caps, 6, &ok);

		if ((level.found_secrets < 0) || (level.found_secrets > 999))
		{
			vmu_put_u16(buf, &pos, cap, 0, &ok);
		}
		else
		{
			vmu_put_u16(buf, &pos, cap,
				(uint16_t)level.found_secrets, &ok);
		}

		cpos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx, cnt;

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if (strcmp(ent->classname, "trigger_counter") != 0)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(e);

			if (sidx < 0)
			{
				continue;
			}

			cnt = ent->count;

			if ((cnt < 1) || (cnt > 9999))
			{
				continue;
			}

			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			vmu_put_u16(buf, &pos, cap, (uint16_t)cnt, &ok);
			cn++;
		}

		if (ok)
		{
			buf[cpos] = (uint8_t)(cn & 0xFF);
			buf[cpos + 1] = (uint8_t)((cn >> 8) & 0xFF);
		}
	}

	/* --- v4 tail: power cubes + powerup timers (frames left) --- */
	{
		gclient_t *pcl = player->client;
		uint16_t tail[5];
		int prem[4];
		int v = pers->power_cubes;

		if ((v < 0) || (v > 9999))
		{
			v = 0;
		}

		tail[0] = (uint16_t)v;
		prem[0] = (int)(pcl->quad_framenum - level.framenum);
		prem[1] = (int)(pcl->invincible_framenum - level.framenum);
		prem[2] = (int)(pcl->breather_framenum - level.framenum);
		prem[3] = (int)(pcl->enviro_framenum - level.framenum);

		for (v = 0; v < 4; v++)
		{
			if ((prem[v] < 0) || (prem[v] > 65535))
			{
				tail[v + 1] = 0;
			}
			else
			{
				tail[v + 1] = (uint16_t)prem[v];
			}
		}

		vmu_put_u16v(buf, &pos, cap, tail, 5, &ok);
	}

	/* --- v5 tail: spawned explosives + moved trains --- */
	{
		int e, cn = 0, tn = 0;
		size_t xpos, tpos;

		xpos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx;

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if (strcmp(ent->classname, "func_explosive") != 0 &&
				strcmp(ent->classname, "func_wall") != 0)
			{
				continue;
			}

			if (!(ent->spawnflags & 1))
			{
				continue;
			}

			if (ent->solid != SOLID_BSP)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(e);

			if (sidx < 0)
			{
				continue;
			}

			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			cn++;
		}

		if (ok)
		{
			buf[xpos] = (uint8_t)(cn & 0xFF);
			buf[xpos + 1] = (uint8_t)((cn >> 8) & 0xFF);
		}

		tpos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx, stopped;
			vec3_t dest;

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if (strcmp(ent->classname, "func_train") != 0)
			{
				continue;
			}

			if (!ent->think && !ent->nextthink)
			{
				continue;
			}

			/* stale spawner think (never left the start pose):
			   a fresh spawn replays it identically */
			if (ent->think == func_train_find)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(e);

			if (sidx < 0)
			{
				continue;
			}

			if (ent->target_ent && ent->target_ent->inuse)
			{
				VectorCopy(ent->target_ent->s.origin, dest);
			}
			else
			{
				VectorCopy(ent->s.origin, dest);
			}

			stopped = (!ent->nextthink &&
				!(ent->spawnflags & TRAIN_START_ON)) ? 1 : 0;

			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[0], &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[1], &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[2], &ok);
			vmu_put_f32(buf, &pos, cap, dest[0], &ok);
			vmu_put_f32(buf, &pos, cap, dest[1], &ok);
			vmu_put_f32(buf, &pos, cap, dest[2], &ok);
			vmu_put_u8(buf, &pos, cap, (uint8_t)stopped, &ok);
			tn++;
		}

		if (ok)
		{
			buf[tpos] = (uint8_t)(tn & 0xFF);
			buf[tpos + 1] = (uint8_t)((tn >> 8) & 0xFF);
		}
	}

	/* --- v6 tail: lasers, goals, moving movers --- */
	{
		int e, ln = 0, mn = 0;
		size_t lpos, mpos;

		lpos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx;

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if (strcmp(ent->classname, "target_laser") != 0)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(e);

			if (sidx < 0)
			{
				continue;
			}

			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			vmu_put_u8(buf, &pos, cap,
				(ent->spawnflags & 1) ? 1 : 0, &ok);
			ln++;
		}

		if (ok)
		{
			buf[lpos] = (uint8_t)(ln & 0xFF);
			buf[lpos + 1] = (uint8_t)((ln >> 8) & 0xFF);
		}

		if ((level.found_goals < 0) || (level.found_goals > 999))
		{
			vmu_put_u16(buf, &pos, cap, 0, &ok);
		}
		else
		{
			vmu_put_u16(buf, &pos, cap,
				(uint16_t)level.found_goals, &ok);
		}

		mpos = pos;
		vmu_put_u16(buf, &pos, cap, 0, &ok);

		for (e = 0; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];
			int sidx, dir = -1;

			if (!ent->inuse || !ent->classname || !ent->move_data)
			{
				continue;
			}

			if (strcmp(ent->classname, "func_button") == 0)
			{
				continue;
			}

			if ((strcmp(ent->classname, "func_door") != 0) &&
				(strcmp(ent->classname,
					"func_door_rotating") != 0) &&
				(strcmp(ent->classname, "func_plat") != 0))
			{
				continue;
			}

			/* only mid-travel movers (at-rest ones snap); the
			   velocity proves motion, the endfunc the direction */
			if (VectorLength(ent->velocity) <= 0)
			{
				continue;
			}

			sidx = VMU_SpawnIndex(e);

			if (sidx < 0)
			{
				continue;
			}

			if (!strcmp(ent->classname, "func_plat"))
			{
				if (MV(ent)->endfunc == plat_hit_top)
				{
					dir = 0;
				}
				else if (MV(ent)->endfunc == plat_hit_bottom)
				{
					dir = 1;
				}
			}
			else if (MV(ent)->endfunc == door_hit_top)
			{
				dir = 1;
			}
			else if (MV(ent)->endfunc == door_hit_bottom)
			{
				dir = 0;
			}

			if (dir < 0)
			{
				continue;
			}

			vmu_put_u16(buf, &pos, cap, (uint16_t)sidx, &ok);
			vmu_put_u8(buf, &pos, cap, (uint8_t)dir, &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[0], &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[1], &ok);
			vmu_put_f32(buf, &pos, cap, ent->s.origin[2], &ok);
			mn++;
		}

		if (ok)
		{
			buf[mpos] = (uint8_t)(mn & 0xFF);
			buf[mpos + 1] = (uint8_t)((mn >> 8) & 0xFF);
		}
	}

	if (!ok)
	{
		goto toosmall;
	}

	/* pad to a 512-byte multiple with zeros (KOS stores data_len
	   block-aligned; padding keeps the CRC deterministic everywhere) */
	while ((pos & 511) != 0)
	{
		vmu_put_u8(buf, &pos, cap, 0, &ok);

		if (!ok)
		{
			goto toosmall;
		}
	}

	/* checksum over everything after the crc field (incl. padding) */
	{
		uint16_t crc = vmu_fletcher16(buf + 7, pos - 7);

		buf[crcpos] = (uint8_t)(crc & 0xFF);
		buf[crcpos + 1] = (uint8_t)((crc >> 8) & 0xFF);
	}

	Z_Free(seen);
	*outlen = pos;
	return true;

toosmall:
	if (seen)
	{
		Z_Free(seen);
	}

	if (err)
	{
		Q_strlcpy(err, "payload buffer too small", errlen);
	}

	return false;
}

/* ========================================================== */
/* MKV1 restore (counterpart of G_BuildVMUSave)                */
/* ========================================================== */

