/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: payload build from live edicts.
 *
 * Rules (SPEC §2-3, MKVL v0 format):
 *  - live monsters -> records (Tier 1 + aggro bit);
 *    dead/missing -> no record (apply culls them).
 *  - dead BossExplode bosses (supertank/boss2/jorg) -> no record
 *    + mask bit (gone for good: their death always ends gone,
 *    a corpse record would resurrect a body live never has).
 *  - bit i <=> lump i in non-spawn state (open doors,
 *    consumed/destroyed, toggled laser).
 *  - damaged-not-destroyed walls -> k2; player drops -> k5.
 *  - player: exact respawn only if onground (else entry).
 */

#include "savegame_vmu.h"

extern void barrel_explode(edict_t *self);
extern void BossExplode(edict_t *self);
extern void door_secret_use(edict_t *self, edict_t *other, edict_t *activator);
extern void train_next(edict_t *self);
extern void Think_Delay(edict_t *self);
extern void target_lightramp_think(edict_t *self);
extern void commander_body_drop(edict_t *self);
extern void commander_body_think(edict_t *self);

/* Build scratch (permanent BSS). It must not live in the managed heap:
   Zone runs near-full on DC during map loads (power2 peak ~2543/2560 KiB),
   so a 24 KiB transient allocation failed there and silently turned every
   transition stash / manual save into "build failed" (lost backtrack). */
typedef struct
{
	uint8_t mask[(2048 + 7) / 8];
	mkvl_mon_t mons[320];
	mkvl_k2_t k2[MKVL_MAX_K2];
	mkvl_k5_t k5[MKVL_MAX_K5];
	mkvl_k6_t k6[MKVL_MAX_K6];
	mkvl_k7_t k7[MKVL_MAX_K7];
	mkvl_k8_t k8[MKVL_MAX_K8];
	mkvl_k9_t k9[MKVL_MAX_K9];
	mkvl_k10_t k10[MKVL_MAX_K10];
	mkvl_k11_t k11[MKVL_MAX_K11];
	mkvl_k12_t k12[MKVL_MAX_K12];
	mkvl_k13_t k13[MKVL_MAX_K13];
	mkvl_k14_t k14[MKVL_MAX_K14];
	mkvl_k15_t k15[MKVL_MAX_K15];
	mkvl_k16_t k16[MKVL_MAX_K16];
	mkvl_k17_t k17[MKVL_MAX_K17];
	mkvl_k18_t k18[MKVL_MAX_K18];
	mkvl_k19_t k19[MKVL_MAX_K19];
	mkvl_k20_t k20[MKVL_MAX_K20];
	mkvl_k21_t k21[MKVL_MAX_K21];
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

	/* secret doors run on offsets from rest (0,0,0) and are
	   renamed to func_door by their SP: origin==pos1 never
	   holds for them, so an untouched secret would always
	   read as moved. Their use function survives the rename. */
	if (ent->use == door_secret_use)
	{
		return (qboolean)!VectorCompare(ent->s.origin, vec3_origin);
	}

	/* rest: linear = pos1; rotating = pos1 angles;
	   targeted plat = pos1, untargeted = pos2 (SPEC §3). */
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

/* mover bit iff displaced from rest and not already heading back:
   a mid-close save resolves to fresh (silent); completing the close
   in the apply would visibly reopen it. START_OPEN doors rest open,
   so their home-bound direction is inverted. Sets the mask directly
   (trace included); secrets keep their own rest test in door_moved. */
static void
VMU_MoverBit(edict_t *ent, int sidx)
{
	int so = 0;
	int st;
	int moved;

	if (!ent || !ent->classname || !ent->move_data)
	{
		return;
	}

	if ((strcmp(ent->classname, "func_door") == 0) ||
		(strcmp(ent->classname, "func_door_rotating") == 0))
	{
		so = VMU_SpawnFlags(sidx) & 1;
	}

	moved = door_moved(ent) ? 1 : 0;
	st = MV(ent)->state;

	if (moved && (((st == VMU_MSTATE_DOWN) && !so) ||
		((st == VMU_MSTATE_UP) && so)))
	{
		moved = 0;
	}

	if (moved)
	{
		vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
	}

	if (VMU_Debug())
	{
		Com_Printf("VMU dbg build: lump %d %s secret %d org %.0f %.0f %.0f pos1 %.0f %.0f %.0f moved %d st %d so %d\n",
			sidx, ent->classname,
			(ent->use == door_secret_use) ? 1 : 0,
			ent->s.origin[0], ent->s.origin[1],
			ent->s.origin[2], ent->pos1[0], ent->pos1[1],
			ent->pos1[2], moved, st, so);
	}
}

/* mid-travel mover (state UP/DOWN): exact spot + dest side, so the
   apply resumes the same leg from the same point (PC-like) instead
   of snapping to an end. Secrets excluded (scripted 5-step cycle,
   completed by the mask path). Plats run inverted (UP goes home to
   start). Returns true when a k7 slot was taken (mask bit skipped);
   on a full table returns false so the caller falls back to the bit. */
static qboolean
VMU_MoverK7(edict_t *ent, int sidx, int *nk7)
{
	int st, dest, is_rot, is_plat;

	if (!ent || !ent->move_data || (sidx < 0) || !nk7)
	{
		return false;
	}

	st = MV(ent)->state;

	if ((st != VMU_MSTATE_UP) && (st != VMU_MSTATE_DOWN))
	{
		return false;
	}

	if (ent->use == door_secret_use)
	{
		return false;
	}

	is_rot = (strcmp(ent->classname, "func_door_rotating") == 0);
	is_plat = (strncmp(ent->classname, "func_plat", 9) == 0);

	if (st == VMU_MSTATE_UP)
	{
		dest = is_plat ? 0 : 1;
	}
	else
	{
		dest = is_plat ? 1 : 0;
	}

	if (*nk7 >= MKVL_MAX_K7)
	{
		return false;
	}

	vmub.k7[*nk7].spawn_idx = (uint16_t)sidx;
	vmub.k7[*nk7].dest = (uint8_t)dest;

	if (is_rot)
	{
		vmub.k7[*nk7].origin[0] = ent->s.angles[0];
		vmub.k7[*nk7].origin[1] = ent->s.angles[1];
		vmub.k7[*nk7].origin[2] = ent->s.angles[2];
	}
	else
	{
		vmub.k7[*nk7].origin[0] = ent->s.origin[0];
		vmub.k7[*nk7].origin[1] = ent->s.origin[1];
		vmub.k7[*nk7].origin[2] = ent->s.origin[2];
	}

	(*nk7)++;

	if (VMU_Debug())
	{
		Com_Printf("VMU dbg build: k7 lump %d %s st %d dest %d pos %.0f %.0f %.0f\n",
			sidx, ent->classname, st, dest,
			vmub.k7[*nk7 - 1].origin[0],
			vmub.k7[*nk7 - 1].origin[1],
			vmub.k7[*nk7 - 1].origin[2]);
	}

	return true;
}

/* Build abort line: a failed save must name its table, or the next
   audit is a guessing game (the security supertank event tripped an
   unknown cap at ~4 KB). Loud on purpose: every abort is a lost save. */
static void
VMU_BuildAbort(const char *table, size_t n, size_t cap)
{
	Com_Printf("VMU build abort: %s full (%u >= %u) on %s\n",
		table ? table : "?", (unsigned)n, (unsigned)cap,
		level.mapname[0] ? level.mapname : "?");
}

static size_t
VMU_BuildInner(uint8_t *buf, size_t cap)
{
	mkvl_save_t s;
	gclient_t *cl;
	edict_t *player;
	edict_t *target;
	gitem_t *weap;
	int i, nmon, nk2, nk5, nk6, nk7, nk8, nk9, nk10, nk11, nk12;
	int nk13, nk14, nk15, nk16, nk17, nk18, nk19, nk20, nk21;
	int itemcount, lumpcount;
	int tidx, waiting, finished, spawn_hp, spawn_flags, is_wall, sflags;
	size_t need;
	const char *dbgcn;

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
		Com_Printf("VMU build abort: bad lumpcount %d on %s\n",
			lumpcount, level.mapname[0] ? level.mapname : "?");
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
	/* direct index: the blaster (always owned, never in the world)
	   has no pickup, and a pickup gate would veto it */
	if (weap)
	{
		int wi = (int)ITEM_INDEX(weap);

		s.weapon = ((wi > 0) && (wi < itemlist_len)) ? (uint8_t)wi : 0;
	}
	else
	{
		s.weapon = 0;
	}

	/* game.num_items is unused (always 0): the item table is
	   static, itemlist_len rules (SPEC §2). */
	itemcount = itemlist_len;

	if ((itemcount <= 0) || (itemcount > MKVL_MAX_INVENTORY))
	{
		Com_Printf("VMU build abort: bad itemcount %d on %s\n",
			itemcount, level.mapname[0] ? level.mapname : "?");
		return 0;
	}

	s.caps[0] = (uint16_t)cl->pers.max_bullets;
	s.caps[1] = (uint16_t)cl->pers.max_shells;
	s.caps[2] = (uint16_t)cl->pers.max_rockets;
	s.caps[3] = (uint16_t)cl->pers.max_grenades;
	s.caps[4] = (uint16_t)cl->pers.max_cells;
	s.caps[5] = (uint16_t)cl->pers.max_slugs;

	/* level discoveries and kills (totals are recounted
	   in SpawnEntities) */
	s.secrets = (uint16_t)level.found_secrets;
	s.goals = (uint16_t)level.found_goals;
	s.kills = (uint16_t)level.killed_monsters;

	s.itemcount = (uint16_t)itemcount;

	if (strlen(game.spawnpoint) >= MKVL_SPAWNPOINT_LEN)
	{
		Com_Printf("VMU build abort: spawnpoint too long on %s\n",
			level.mapname[0] ? level.mapname : "?");
		return 0;
	}

	strcpy(s.spawnpoint, game.spawnpoint);

	for (i = 0; i < itemcount; i++)
	{
		s.inventory[i] = (uint16_t)(cl->pers.inventory[i] & 0xFFFF);
	}

	/* --- census: lump -> edictnum --- */
	for (i = 0; i < lumpcount; i++)
	{
		vmub.seen[i] = -1;
	}

	nmon = 0;
	nk2 = 0;
	nk5 = 0;
	nk6 = 0;
	nk7 = 0;
	nk8 = 0;
	nk9 = 0;
	nk10 = 0;
	nk11 = 0;
	nk12 = 0;
	nk13 = 0;
	nk14 = 0;
	nk15 = 0;
	nk16 = 0;
	nk17 = 0;
	nk18 = 0;
	nk19 = 0;
	nk20 = 0;
	nk21 = 0;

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

			/* misc_viper / misc_strogg_ship ride the train run
			   once used (their use swaps in train_use and they
			   fly path_corners like a func_train): the k6
			   block below handles them. */
			if ((!strcmp(ent->classname, "misc_viper")) ||
				(!strcmp(ent->classname, "misc_strogg_ship")))
			{
				cls = VMUCLS_TRAIN;
			}
		}
		else
		{
			/* spawner/temporal: only monsters matter */
			if (!VMU_IsMonsterClass(ent->classname))
			{
				continue;
			}

			cls = VMUCLS_MON;
		}

		switch (cls)
		{
		case VMUCLS_MON:
			if (ent->svflags & SVF_NOCLIENT)
			{
				break;	/* dormant: not really in the world */
			}

			if ((ent->health <= 0) && VMU_IsExplodingBoss(ent->classname))
			{
				/* BossExplode finale (supertank/boss2/jorg): the
				   death move always ends with BossExplode ->
				   ThrowHead, which recycles the edict into the
				   head gib and frees it. No corpse ever remains
				   live (e.g. the security supertank: anim,
				   explosions, gibs, then nothing), so record
				   none and mark the lump gone instead: a corpse
				   record here would resurrect a permanent body
				   on load that live never has. The bit (not the
				   missing record) carries it because the cull
				   keeps dormant fresh copies, which would
				   otherwise re-wake at full health. */
				if (sidx >= 0)
				{
					vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
				}

				break;
			}

			if (nmon >= 320)
			{
				VMU_BuildAbort("mons", (size_t)nmon, 320);
				return 0;
			}

			vmub.mons[nmon].spawn_idx = (sidx >= 0) ?
				(uint16_t)sidx : MKVL_SPAWN_NONE;
			vmub.mons[nmon].cls = (sidx >= 0) ? 0 :
				(uint8_t)(mkvl_monster_id(ent->classname) + 1);

			if (ent->health <= 0)
			{
				if (ent->health <= ent->gib_health)
				{
					/* gibbed/vaporized: gone for good (same die
					   threshold: health <= gib_health gibs, no
					   corpse left). No record, but the lump still
					   needs the mask bit: the husk is live (seen),
					   so the absentee rule never runs for it, and
					   a dormant fresh copy would survive the cull
					   (which skips dormant) and resurrect
					   re-trippable (city1 trigger hovers farmed
					   kills this way). The cull keeps active fresh
					   copies gone as before. */
					if (sidx >= 0)
					{
						vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
					}

					break;
				}

				/* corpse, not gib (gibbed leave no record:
				   the cull keeps them gone) */
				vmub.mons[nmon].health = 0;

				/* MIDDEATH only while the death move is still
				   running (frame < lastframe of currentmove):
				   a settled corpse keeps a stale think/
				   nextthink forever, which would replay the
				   death anim on EVERY load instead of once. */
				vmub.mons[nmon].mflags = (uint8_t)(MKVL_MFLAG_DEAD |
					(((MI(ent)->currentmove != NULL) &&
					(ent->s.frame <
						MI(ent)->currentmove->lastframe)) ?
						MKVL_MFLAG_MIDDEATH : 0));
			}
			else
			{
				vmub.mons[nmon].health = (uint16_t)(ent->health > 0xFFFF ?
					0xFFFF : ent->health);
				vmub.mons[nmon].mflags =
					(uint8_t)((ent->enemy == player) ? MKVL_MFLAG_AGGRO : 0);
			}

			vmub.mons[nmon].origin[0] = ent->s.origin[0];
			vmub.mons[nmon].origin[1] = ent->s.origin[1];
			vmub.mons[nmon].origin[2] = ent->s.origin[2];
			vmub.mons[nmon].yaw = ent->s.angles[YAW];
			vmub.mons[nmon].frame = (uint16_t)ent->s.frame;
			vmub.mons[nmon].skin = (uint16_t)ent->s.skinnum;
			nmon++;
			break;

		case VMUCLS_DOOR:
			if (sidx < 0)
			{
				break;
			}

			/* spinner (func_rotating, unlike rotating doors): its
			   angles wrap forever, so position is meaningless;
			   only spinning vs stopped matters. START_ON spins
			   from spawn, the rest wait for their use; a
			   mismatch against spawn gets the bit and the apply
			   toggles once. Never K7/MoverBit: those would snap
			   a spinner to zero angles with a linear-door think
			   (the mine1 fans vanished that way). */
			if (strcmp(ent->classname, "func_rotating") == 0)
			{
				int spawn_on = VMU_SpawnFlags(sidx) & 1;
				int live_on = VectorCompare(ent->avelocity,
					vec3_origin) ? 0 : 1;

				if (live_on != spawn_on)
				{
					vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
				}

				if (VMU_Debug())
				{
					Com_Printf("VMU dbg build: lump %d %s fan %s (spawn %s)\n",
						sidx, ent->classname,
						live_on ? "spinning" : "stopped",
						spawn_on ? "on" : "off");
				}

				break;
			}

			/* mid-travel: exact position (k7); at an end the
			   bit rule applies (VMU_MoverBit) */
			if (!VMU_MoverK7(ent, sidx, &nk7))
			{
				VMU_MoverBit(ent, sidx);
			}

			break;

		case VMUCLS_BUTTON:
			if (sidx < 0)
			{
				break;
			}

			if (!VMU_MoverK7(ent, sidx, &nk7))
			{
				VMU_MoverBit(ent, sidx);
			}

			break;

		case VMUCLS_TRAIN:
			tidx = -1;
			waiting = 0;
			finished = 0;

			if (sidx < 0)
			{
				break;
			}

			target = ent->target_ent;

			if (!target)
			{
				break;	/* never engaged: fresh waits the same */
			}

			tidx = VMU_SpawnIndex((int)(target - g_edicts));

			if ((tidx < 0) || (tidx >= lumpcount))
			{
				break;
			}

			if (ent->think == train_next)
			{
				waiting = 1;
			}
			else if (ent->nextthink <= 0)
			{
				/* engaged with nothing scheduled: the one-shot
				   run is over (wait -1 end, no toggle). The old
				   spawnflags test never fired: train_next sets
				   START_ON on the first leg while the stale
				   think (Move_Begin/Final) never equals
				   train_next, so every finished train re-ran as
				   rolling on load (the mine4 rock fell again). */
				finished = 1;
			}

			if (nk6 >= MKVL_MAX_K6)
			{
				VMU_BuildAbort("k6", (size_t)nk6, MKVL_MAX_K6);
				return 0;
			}

			vmub.k6[nk6].spawn_idx = (uint16_t)sidx;
			vmub.k6[nk6].flags =
				(uint8_t)((waiting ? 1 : 0) |
					(finished ? 2 : 0));
			vmub.k6[nk6].corner = (uint16_t)tidx;
			vmub.k6[nk6].origin[0] = ent->s.origin[0];
			vmub.k6[nk6].origin[1] = ent->s.origin[1];
			vmub.k6[nk6].origin[2] = ent->s.origin[2];
			vmub.k6[nk6].waitleft = 0.0f;

			if (waiting)
			{
				float left =
					(float)(ent->nextthink - level.time);

				vmub.k6[nk6].waitleft =
					left > 0.0f ? left : 0.0f;
			}

			nk6++;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg build: train lump %d corner %d waiting %d finished %d\n",
					sidx, tidx, waiting, finished);
			}
			break;

		case VMUCLS_OBJECT:
			/* falling rock (func_object, e.g. mine4 *60): the
			   engine has no record for it, so a load respawns
			   it at the ceiling and it falls again. Save the
			   origin in k6 with corner 0xFFFF + flags bit2
			   (static placement, no train resume). Untriggered
			   trigger-spawns need nothing (fresh waits same). */
			if (sidx < 0)
			{
				break;
			}

			if ((VMU_SpawnFlags(sidx) & 1) &&
				(ent->solid == SOLID_NOT))
			{
				break;
			}

			if (nk6 >= MKVL_MAX_K6)
			{
				VMU_BuildAbort("k6", (size_t)nk6, MKVL_MAX_K6);
				return 0;
			}

			vmub.k6[nk6].spawn_idx = (uint16_t)sidx;
			vmub.k6[nk6].flags = 4;
			vmub.k6[nk6].corner = 0xFFFF;
			vmub.k6[nk6].origin[0] = ent->s.origin[0];
			vmub.k6[nk6].origin[1] = ent->s.origin[1];
			vmub.k6[nk6].origin[2] = ent->s.origin[2];
			vmub.k6[nk6].waitleft = 0.0f;
			nk6++;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg build: object lump %d pos %.0f %.0f %.0f\n",
					sidx, ent->s.origin[0], ent->s.origin[1],
					ent->s.origin[2]);
			}
			break;

		case VMUCLS_WALL:
			spawn_hp = (sidx >= 0) ? VMU_SpawnHealth(sidx) : 0;
			spawn_flags = (sidx >= 0) ? VMU_SpawnFlags(sidx) : 0;

			if (sidx < 0)
			{
				break;
			}

			/* START_ON/TOGGLE only mean something on func_wall
			   (explosives share the class with different
			   spawnflag meanings: keep their exact old path). */
			is_wall = (strcmp(ent->classname, "func_wall") == 0);

			/* live but doomed (fuse lit): same as destroyed
			   once it runs out. ONLY barrel_explode counts:
			   resting misc_explobox keeps M_droptofloor
			   forever and live turret_breach keeps its
			   think; a broad think != NULL would wipe all
			   intact barrels/breaches on every load. */
			if (ent->think == barrel_explode)
			{
				vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
				break;
			}

			/* trigger-spawned and currently solid: a fresh
			   copy would be non-solid (invisible), so make
			   the apply respawn it */
			if ((spawn_flags & 1) && (ent->solid != SOLID_NOT) &&
				(!is_wall || !(spawn_flags & 4)))
			{
				vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
				break;
			}

			if (is_wall && (spawn_flags & 4))
			{
				/* START_ON wall toggled off (one-shot or
				   TOGGLE): fresh spawns solid, so the OFF
				   state needs the bit (the apply restores
				   it instead of freeing; without it every
				   load resurrects the field, e.g. jail3
				   t72). A solid wall with cleared use marks
				   too: only a previous apply could have
				   cleared it (SP always sets it, one-shot
				   fire leaves it OFF), so it is old damage
				   and the apply repairs it to OFF. */
				if ((ent->solid == SOLID_NOT) ||
					(ent->use == NULL))
				{
					vmub.mask[sidx / 8] |=
						(uint8_t)(1u << (sidx % 8));
					break;
				}
			}

			/* damaged-not-destroyed: k2 exception, no bit.
			   Compared against SPAWN health (exploboxes have
			   no max_health set) */
			if ((ent->health > 0) &&
				(spawn_hp > 0) && (ent->health < spawn_hp))
			{
				if (nk2 >= MKVL_MAX_K2)
				{
					VMU_BuildAbort("k2", (size_t)nk2, MKVL_MAX_K2);
					return 0;
				}

				vmub.k2[nk2].spawn_idx = (uint16_t)sidx;
				vmub.k2[nk2].health = (uint16_t)ent->health;
				nk2++;
			}
			/* destroyed = missing: covered by the absentee
			   pass below */
			break;

		case VMUCLS_TRIG1:
			if (sidx < 0)
			{
				break;
			}

			/* fired-but-not-yet-freed (1-frame race): the free
			   is already scheduled, the trigger is consumed.
			   trigger_key never frees itself: firing clears its
			   use, so a live one with use == NULL is spent
			   (one-shot key gate, e.g. the base3 t138 door). */
			if (ent->think == G_FreeEdict ||
				((strcmp(ent->classname, "trigger_key") == 0) &&
				(ent->use == NULL)))
			{
				vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
				break;
			}

			/* TRIGGERED trigger_once armed at save: like
			   trigger_multiple it starts dormant and its armer
			   is often a spent one-shot (city2 *87 bigredoor
			   is armed by the crosslevel target, freed once
			   fired; city3 *86 by the spent t163 key slot;
			   power2 *22, *34, *35 by the crosslevel target).
			   Without the k10 state the load frees the armer
			   and leaves the fresh trigger dormant forever. */
			if ((strcmp(ent->classname, "trigger_once") == 0) &&
				(VMU_SpawnFlags(sidx) & 4) &&
				(ent->solid == SOLID_TRIGGER))
			{
				if (nk10 >= MKVL_MAX_K10)
				{
					VMU_BuildAbort("k10", (size_t)nk10, MKVL_MAX_K10);
					return 0;
				}

				vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
				vmub.k10[nk10].state = 1;
				nk10++;

				if (VMU_Debug())
				{
					Com_Printf("VMU dbg build: k10 trigger_once lump %d armed\n",
						sidx);
				}
			}
			break;

		case VMUCLS_LASER:
			if (sidx >= 0)
			{
				int live_on = (ent->spawnflags & 1) ? 1 : 0;
				int spawn_on = VMU_SpawnFlags(sidx) & 1;

				if (live_on != spawn_on)
				{
					vmub.mask[sidx / 8] |=
						(uint8_t)(1u << (sidx % 8));
				}
			}
			break;

		case VMUCLS_PORTAL:
			if (sidx < 0)
			{
				break;
			}

			/* areaportals spawn closed (count 0, Use_Areaportal
			   toggles): an open one needs the bit or the next
			   load shuts it for good while its one-shot opener
			   (explosive, relay...) is already spent, e.g. the
			   cool1 t157 black window. */
			if (ent->count)
			{
				vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
			}
			break;

		case VMUCLS_TRIG:
			if (sidx < 0)
			{
				break;
			}

			/* TRIGGER_SPAWN multiples start dormant (solid
			   NOT, use = trigger_enable); an armed one stays
			   live and touchable. The armed state rides k10
			   (explicit state): the mask bit already means
			   gone (missing) and the apply frees on it, so a
			   shared bit would re-arm a should-be-gone trigger
			   (e.g. train redkeygate/trig1, killtarget-freed
			   by their relays, resurrected armed otherwise). */
			if ((VMU_SpawnFlags(sidx) & 4) &&
				(ent->solid == SOLID_TRIGGER))
			{
				if (nk10 >= MKVL_MAX_K10)
				{
					VMU_BuildAbort("k10", (size_t)nk10, MKVL_MAX_K10);
					return 0;
				}

				vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
				vmub.k10[nk10].state = 1;
				nk10++;

				if (VMU_Debug())
				{
					Com_Printf("VMU dbg build: k10 trigger lump %d armed\n",
						sidx);
				}
			}
			break;

		case VMUCLS_BODY:
			if (sidx < 0)
			{
				break;
			}

			/* gibbed deadsoldier: misc_deadsoldier_die throws
			   gibs at health <= -80 but never frees the edict,
			   so a destroyed body is still live here. Same
			   "gibbed = gone" rule as gibbed monsters: mark it
			   and the apply frees the fresh copy. Map-placed
			   misc_gib_* have no intermediate state (gib_die
			   frees them outright), so only the absentee pass
			   below applies to them. */
			if ((strcmp(ent->classname, "misc_deadsoldier") == 0) &&
				(ent->health <= -80))
			{
				vmub.mask[sidx / 8] |= (uint8_t)(1u << (sidx % 8));
			}
			break;

		case VMUCLS_ITEM:
			if (sidx < 0)
			{
				break;
			}

			/* trigger-spawned item revealed but not picked up:
			   fresh spawns hidden (SOLID_NOT + use intact),
			   so the revealed state needs a k8 record (the
			   mask bit is taken: missing means picked up).
			   Without it every load hides it again with the
			   relay already spent, e.g. ware2 power cubes. */
			if ((VMU_SpawnFlags(sidx) & 1) &&
				(ent->solid != SOLID_NOT))
			{
				if (nk8 >= MKVL_MAX_K8)
				{
					VMU_BuildAbort("k8", (size_t)nk8, MKVL_MAX_K8);
					return 0;
				}

				vmub.k8[nk8].spawn_idx = (uint16_t)sidx;
				nk8++;
			}
			break;

		default:
			break;
		}

		/* toggles (k10): timer on/off + looped-speaker sounding
		   differ from spawn. The mask bit can't carry them:
		   it already means gone (missing) and the apply frees
		   on it, so a toggled-live lump would load wrong
		   (e.g. a silenced ambience restarts, a stopped timer
		   refires). k10 carries the explicit live state. */
		if ((sidx >= 0) && (sidx < lumpcount))
		{
			if (strcmp(ent->classname, "func_timer") == 0)
			{
				int running = (ent->nextthink != 0) ? 1 : 0;
				int spawn_on = (VMU_SpawnFlags(sidx) & 1) ? 1 : 0;

				if (running != spawn_on)
				{
					if (nk10 >= MKVL_MAX_K10)
					{
						VMU_BuildAbort("k10", (size_t)nk10, MKVL_MAX_K10);
						return 0;
					}

					vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
					vmub.k10[nk10].state = (uint8_t)running;
					nk10++;

					if (VMU_Debug())
					{
						Com_Printf("VMU dbg build: k10 timer lump %d %s\n",
							sidx, running ? "running" : "stopped");
					}
				}
			}
			else if (strcmp(ent->classname, "target_speaker") == 0)
			{
				if (VMU_SpawnFlags(sidx) & 3)
				{
					int sounding = (ent->s.sound != 0) ? 1 : 0;
					int spawn_on =
						(VMU_SpawnFlags(sidx) & 1) ? 1 : 0;

					if (sounding != spawn_on)
					{
						if (nk10 >= MKVL_MAX_K10)
						{
							VMU_BuildAbort("k10", (size_t)nk10, MKVL_MAX_K10);
							return 0;
						}

						vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
						vmub.k10[nk10].state = (uint8_t)sounding;
						nk10++;

						if (VMU_Debug())
						{
							Com_Printf("VMU dbg build: k10 speaker lump %d %s\n",
								sidx, sounding ? "on" : "off");
						}
					}
				}
			}
			else if (strcmp(ent->classname, "trigger_hurt") == 0)
			{
				/* TOGGLE hurt flipped by its lever (e.g. fact1 t77
				   lava field): fresh always spawns the spawn state
				   (a parse-time trigger_always hits nothing, its
				   targets spawn later), so a flipped-live field
				   needs the explicit state. Non-TOGGLE ones never
				   change (SP gives them no use); killtarget-freed
				   ones ride the mask. */
				if (VMU_SpawnFlags(sidx) & 2)
				{
					int live_on =
						(ent->solid == SOLID_TRIGGER) ? 1 : 0;
					int spawn_on =
						(VMU_SpawnFlags(sidx) & 1) ? 0 : 1;

					if (live_on != spawn_on)
					{
						if (nk10 >= MKVL_MAX_K10)
						{
							VMU_BuildAbort("k10", (size_t)nk10, MKVL_MAX_K10);
							return 0;
						}

						vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
						vmub.k10[nk10].state = (uint8_t)live_on;
						nk10++;

						if (VMU_Debug())
						{
							Com_Printf("VMU dbg build: k10 hurt lump %d %s\n",
								sidx, live_on ? "on" : "off");
						}
					}
				}
			}
			else if (strcmp(ent->classname, "trigger_counter") == 0)
			{
				/* absolute remaining count (spawn default is 2 unless
				   the map sets "count"; max seen is 4): a partial
				   counter has no other record, and a fresh spawn
				   always resets to the map default. Fired ones
				   (think already G_FreeEdict) keep the old mask
				   path. Without the count, leaving with one key
				   inserted and coming back with the other can
				   never complete the counter (city2 t184). */
				if (ent->think != G_FreeEdict)
				{
					if (nk10 >= MKVL_MAX_K10)
					{
						VMU_BuildAbort("k10", (size_t)nk10, MKVL_MAX_K10);
						return 0;
					}

					vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
					vmub.k10[nk10].state = (uint8_t)(ent->count & 0xFF);
					nk10++;

					if (VMU_Debug())
					{
						Com_Printf("VMU dbg build: k10 counter lump %d left %d\n",
							sidx, ent->count);
					}
				}
			}
			else if (strcmp(ent->classname, "light") == 0)
			{
				/* targeted switchable light: restore the
				   START_OFF bit so the next light_use toggle
				   isn't inverted (visual style lives in k11). */
				int live_off = (ent->spawnflags & 1) ? 1 : 0;
				int spawn_off = (VMU_SpawnFlags(sidx) & 1) ? 1 : 0;

				if (live_off != spawn_off)
				{
					if (nk10 >= MKVL_MAX_K10)
					{
						VMU_BuildAbort("k10", (size_t)nk10,
							MKVL_MAX_K10);
						return 0;
					}

					vmub.k10[nk10].spawn_idx = (uint16_t)sidx;
					vmub.k10[nk10].state = (uint8_t)live_off;
					nk10++;

					if (VMU_Debug())
					{
						Com_Printf("VMU dbg build: k10 light lump %d off %d\n",
							sidx, live_off);
					}
				}
			}
			else if (strcmp(ent->classname, "target_lightramp") == 0)
			{
				/* ramp direction (TOGGLE swaps after a leg);
				   an active ramp is completed to END by k11,
				   so store the already-swapped direction.
				   Parking nextthink=0 on apply also cancels any
				   trigger_always restart in the settle frames. */
				int active = ((ent->think == target_lightramp_think) &&
					(ent->nextthink != 0) && ent->enemy);
				float mv[3];

				mv[0] = ent->movedir[0];
				mv[1] = ent->movedir[1];
				mv[2] = ent->movedir[2];

				if (active && (ent->spawnflags & 1))
				{
					float tmp = mv[0];

					mv[0] = mv[1];
					mv[1] = tmp;
					mv[2] = -mv[2];
				}

				if (nk17 >= MKVL_MAX_K17)
				{
					VMU_BuildAbort("k17", (size_t)nk17,
						MKVL_MAX_K17);
					return 0;
				}

				vmub.k17[nk17].spawn_idx = (uint16_t)sidx;
				vmub.k17[nk17].movedir[0] = mv[0];
				vmub.k17[nk17].movedir[1] = mv[1];
				vmub.k17[nk17].movedir[2] = mv[2];
				nk17++;
			}
			else if ((strcmp(ent->classname, "misc_satellite_dish") == 0) ||
				(strcmp(ent->classname, "misc_banner") == 0) ||
				(strcmp(ent->classname, "misc_eastertank") == 0) ||
				(strcmp(ent->classname, "misc_easterchick") == 0) ||
				(strcmp(ent->classname, "misc_easterchick2") == 0))
			{
				int active = (ent->nextthink != 0);

				if (nk18 >= MKVL_MAX_K18)
				{
					VMU_BuildAbort("k18", (size_t)nk18,
						MKVL_MAX_K18);
					return 0;
				}

				vmub.k18[nk18].spawn_idx = (uint16_t)sidx;
				vmub.k18[nk18].flags = (uint8_t)(active ? 1 : 0);
				vmub.k18[nk18].frame =
					(uint16_t)(ent->s.frame & 0xFFFF);
				vmub.k18[nk18].waitleft = active ?
					(float)(ent->nextthink - level.time) : 0.0f;
				if (vmub.k18[nk18].waitleft < 0.0f)
				{
					vmub.k18[nk18].waitleft = 0.0f;
				}
				nk18++;
			}
			else if (strcmp(ent->classname, "monster_commander_body") == 0)
			{
				uint8_t cflags = 0;

				if ((ent->think == commander_body_drop) &&
					(ent->nextthink != 0))
				{
					cflags |= 1;
				}

				if ((ent->think == commander_body_think) &&
					(ent->nextthink != 0))
				{
					cflags |= 2;
				}

				if (ent->movetype == MOVETYPE_TOSS)
				{
					cflags |= 4;
				}

				if (nk19 >= MKVL_MAX_K19)
				{
					VMU_BuildAbort("k19", (size_t)nk19,
						MKVL_MAX_K19);
					return 0;
				}

				vmub.k19[nk19].spawn_idx = (uint16_t)sidx;
				vmub.k19[nk19].flags = cflags;
				vmub.k19[nk19].frame =
					(uint16_t)(ent->s.frame & 0xFFFF);
				vmub.k19[nk19].origin[0] = ent->s.origin[0];
				vmub.k19[nk19].origin[1] = ent->s.origin[1];
				vmub.k19[nk19].origin[2] = ent->s.origin[2];
				vmub.k19[nk19].velocity[0] = ent->velocity[0];
				vmub.k19[nk19].velocity[1] = ent->velocity[1];
				vmub.k19[nk19].velocity[2] = ent->velocity[2];
				vmub.k19[nk19].waitleft = (cflags & 3) ?
					(float)(ent->nextthink - level.time) : 0.0f;
				if (vmub.k19[nk19].waitleft < 0.0f)
				{
					vmub.k19[nk19].waitleft = 0.0f;
				}
				nk19++;
			}
			else if (strcmp(ent->classname, "target_explosion") == 0)
			{
				if ((ent->think != NULL) && (ent->nextthink != 0))
				{
					if (nk20 >= MKVL_MAX_K20)
					{
						VMU_BuildAbort("k20", (size_t)nk20,
							MKVL_MAX_K20);
						return 0;
					}

					vmub.k20[nk20].spawn_idx = (uint16_t)sidx;
					vmub.k20[nk20].actplayer =
						(uint8_t)((ent->activator &&
						ent->activator->inuse &&
						ent->activator->client) ? 1 : 0);
					vmub.k20[nk20].waitleft =
						(float)(ent->nextthink - level.time);
					if (vmub.k20[nk20].waitleft < 0.0f)
					{
						vmub.k20[nk20].waitleft = 0.0f;
					}
					nk20++;
				}
			}
			else if (strcmp(ent->classname, "target_earthquake") == 0)
			{
				if ((ent->sounds != 0) && (ent->nextthink != 0))
				{
					if (nk21 >= MKVL_MAX_K21)
					{
						VMU_BuildAbort("k21", (size_t)nk21,
							MKVL_MAX_K21);
						return 0;
					}

					vmub.k21[nk21].spawn_idx = (uint16_t)sidx;
					vmub.k21[nk21].actplayer =
						(uint8_t)((ent->activator &&
						ent->activator->inuse &&
						ent->activator->client) ? 1 : 0);
					vmub.k21[nk21].waitleft =
						ent->wait - level.time;
					vmub.k21[nk21].midleft =
						ent->delay - level.time;
					nk21++;
				}
			}
			else if (strcmp(ent->classname, "misc_viper_bomb") == 0)
			{
				/* armed/in-flight bomb: fresh copy spawns
				   dormant, so save origin/velocity/dir + launch
				   phase (prethink animation) to resume it. */
				if ((ent->use == NULL) &&
					(ent->solid != SOLID_NOT))
				{
					float ph = ent->timestamp - level.time;

					if (ph > 0.0f)
					{
						ph = 0.0f;
					}

					if (ph < -1.0f)
					{
						ph = -1.0f;
					}

					if (nk13 >= MKVL_MAX_K13)
					{
						VMU_BuildAbort("k13", (size_t)nk13,
							MKVL_MAX_K13);
						return 0;
					}

					Mem_Zero(&vmub.k13[nk13],
						sizeof(vmub.k13[nk13]));
					vmub.k13[nk13].actplayer =
						(uint8_t)((ent->activator &&
						ent->activator->inuse &&
						ent->activator->client) ? 1 : 0);
					vmub.k13[nk13].spawn_idx = (uint16_t)sidx;
					vmub.k13[nk13].origin[0] = ent->s.origin[0];
					vmub.k13[nk13].origin[1] = ent->s.origin[1];
					vmub.k13[nk13].origin[2] = ent->s.origin[2];
					vmub.k13[nk13].velocity[0] = ent->velocity[0];
					vmub.k13[nk13].velocity[1] = ent->velocity[1];
					vmub.k13[nk13].velocity[2] = ent->velocity[2];
					if (MV(ent))
					{
						vmub.k13[nk13].dir[0] = MV(ent)->dir[0];
						vmub.k13[nk13].dir[1] = MV(ent)->dir[1];
						vmub.k13[nk13].dir[2] = MV(ent)->dir[2];
					}
					vmub.k13[nk13].phase = ph;
					nk13++;
				}
			}
			else if (strcmp(ent->classname, "func_clock") == 0)
			{
				/* countdown clocks (biggun/fact3): save count,
				   running phase, activator and use availability;
				   scheduled-free counts as gone. */
				if (ent->think == G_FreeEdict)
				{
					vmub.mask[sidx / 8] |=
						(uint8_t)(1u << (sidx % 8));
				}
				else
				{
					int running = (ent->nextthink != 0);
					int hp = ent->health;

					if (hp < 0)
					{
						hp = 0;
					}
					else if (hp > 0xFFFF)
					{
						hp = 0xFFFF;
					}

					if (nk14 >= MKVL_MAX_K14)
					{
						VMU_BuildAbort("k14", (size_t)nk14,
							MKVL_MAX_K14);
						return 0;
					}

					Mem_Zero(&vmub.k14[nk14],
						sizeof(vmub.k14[nk14]));
					vmub.k14[nk14].spawn_idx = (uint16_t)sidx;
					vmub.k14[nk14].flags = (uint8_t)(
						(running ? 1 : 0) |
						((ent->activator &&
						ent->activator->inuse &&
						ent->activator->client) ? 2 : 0) |
						(ent->use ? 4 : 0));
					vmub.k14[nk14].health = (uint16_t)hp;
					vmub.k14[nk14].waitleft = running ?
						(float)(ent->nextthink - level.time) :
						0.0f;
					if (vmub.k14[nk14].waitleft < 0.0f)
					{
						vmub.k14[nk14].waitleft = 0.0f;
					}
					nk14++;
				}
			}
			else if (strcmp(ent->classname, "target_character") == 0)
			{
				/* target_string display frames (clock readout) */
				if (nk15 >= MKVL_MAX_K15)
				{
					VMU_BuildAbort("k15", (size_t)nk15,
						MKVL_MAX_K15);
					return 0;
				}

				vmub.k15[nk15].spawn_idx = (uint16_t)sidx;
				vmub.k15[nk15].frame =
					(uint16_t)(ent->s.frame & 0xFFFF);
				nk15++;
			}
			else if (strcmp(ent->classname, "func_killbox") == 0)
			{
				/* killbox decrements count per use; when it
				   reaches 0 its free is already scheduled. */
				if (ent->think == G_FreeEdict)
				{
					vmub.mask[sidx / 8] |=
						(uint8_t)(1u << (sidx % 8));
				}
				else
				{
					int cnt = ent->count;

					if (cnt < -32768)
					{
						cnt = -32768;
					}
					else if (cnt > 32767)
					{
						cnt = 32767;
					}

					if (nk16 >= MKVL_MAX_K16)
					{
						VMU_BuildAbort("k16", (size_t)nk16,
							MKVL_MAX_K16);
						return 0;
					}

					vmub.k16[nk16].spawn_idx = (uint16_t)sidx;
					vmub.k16[nk16].count = (int16_t)cnt;
					nk16++;
				}
			}
		}
	}

	/* --- absent: consumed/destroyed/removed --- */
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
		case VMUCLS_BODY:
		case VMUCLS_OBJECT:
		case VMUCLS_TRIG:
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
			break;

		case VMUCLS_TRAIN:
			/* killtarget-freed train (e.g. ware1 t43 cut by
			   its relay): trains never unspawn themselves,
			   so missing means removed. Live engaged ones
			   ride k6, never the mask. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
			break;

		case VMUCLS_WALL:
			sflags = VMU_SpawnFlags(i);
			is_wall = (strcmp(cn, "func_wall") == 0);

			/* trigger-spawned walls vanish by design when
			   untriggered; a missing one here means
			   destroyed (a never-spawned one needs no bit,
			   fresh copies already lack it; START_ON only
			   applies to func_wall, explosives keep the
			   exact old test) */
			if (!((sflags & 1) && (!is_wall || !(sflags & 4))))
			{
				vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
			}
			break;

		default:
			break;
		}

		if (VMU_IsExplodingBoss(cn))
		{
			/* died live: BossExplode -> ThrowHead recycled the
			   edict into the head gib and freed it, so the lump
			   is absent. No corpse ever remains: mark it gone
			   (a dormant one is present, never absent). */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (strcmp(cn, "func_timer") == 0)
		{
			/* killtarget-freed timer (e.g. the mine1 t162
			   ambience timer stopped by the t77 button):
			   resurrected running on load otherwise. Timers
			   never unspawn themselves, so missing means
			   removed. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (strcmp(cn, "trigger_hurt") == 0)
		{
			/* killtarget-freed hurt field (e.g. the mine1 kp1
			   acid damage drained by ventilation): resurrected
			   as invisible damage on load otherwise. Hurts
			   never unspawn themselves, so missing means
			   removed. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (strcmp(cn, "trigger_push") == 0)
		{
			/* PUSH_ONCE frees itself on touch (trigger_push_touch
			   -> G_FreeEdict); the rest never unspawn themselves,
			   so missing means fired (ware1 t104) or killtarget-
			   freed. Without the bit every load resurrects the
			   push. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (VMU_IsMonsterClass(cn) && VMU_WasWoken(i))
		{
			/* consumed trigger-spawn (woken live, gibbed: no corpse
			   record and no live edict). Without the bit every
			   load respawns it dormant into a still-armed trigger
			   zone and the next touch re-fires the whole sequence
			   (city1 hovers farmed the kill counter this way). */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (strcmp(cn, "misc_blackhole") == 0)
		{
			/* one-shot teleporter flash (misc_blackhole_use frees
			   it on the first teleport through): missing means
			   consumed. Without the bit every load replays it. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (strcmp(cn, "misc_viper_bomb") == 0)
		{
			/* dropped bomb (misc_viper_bomb_use arms it, touch
			   explodes via BecomeExplosion2 which frees it):
			   missing means exploded. Without the bit every
			   load restocks it. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if ((strcmp(cn, "misc_viper") == 0) ||
			(strcmp(cn, "misc_strogg_ship") == 0))
		{
			/* killtarget-freed flyby (e.g. strike t146 cut by
			   its relay): vipers/ships never unspawn themselves,
			   so missing means removed. Live engaged ones ride
			   k6 (shared train path via the cls override above). */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if (strcmp(cn, "point_combat") == 0)
		{
			/* pathtarget killtarget-freed point (G_UseTargets
			   from point_combat_touch): never unspawns itself
			   otherwise, so missing means removed. */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if ((strcmp(cn, "func_clock") == 0) ||
			(strcmp(cn, "func_killbox") == 0) ||
			(strcmp(cn, "monster_commander_body") == 0))
		{
			/* finished one-shot clock / spent killbox / freed
			   commander body (stateful live ones ride
			   k14/k16/k19). */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}

		if ((VMU_Classify(cn) == VMUCLS_DOOR) ||
			(VMU_Classify(cn) == VMUCLS_BUTTON) ||
			(VMU_Classify(cn) == VMUCLS_LASER))
		{
			/* killtarget-freed mover/button/laser (e.g. fact1
			   t23 cut by its relay, biggun t76 x5, city2
			   trap_gun, power2 t359, strike podkill; train
			   trigbut; boss1/jail1/mine3 lasers): none of them
			   unspawn themselves otherwise, so missing means
			   removed. k8, not mask: the mask bit already
			   means moved/pressed/toggled (the apply snaps or
			   flips), and fresh always respawns the entity, so
			   one bit can't say state vs free. */
			if (nk8 >= MKVL_MAX_K8)
			{
				VMU_BuildAbort("k8", (size_t)nk8, MKVL_MAX_K8);
				return 0;
			}

			vmub.k8[nk8].spawn_idx = (uint16_t)i;
			nk8++;
		}

		if ((strcmp(cn, "target_speaker") == 0) ||
			(strcmp(cn, "trigger_relay") == 0) ||
			(strcmp(cn, "light") == 0) ||
			((strncmp(cn, "target_", 7) == 0) &&
			(VMU_Classify(cn) == VMUCLS_NONE)))
		{
			/* killtarget-freed infrastructure (e.g. the mine4
			   drill speakers cut by the rock relay, relays
			   spent by relays in city1/ware1, the lab t277
			   light bank cut by its t58 relay): none of these
			   unspawn themselves (relay use just forwards,
			   targets stay), so missing means removed. The
			   TRIG1/LASER targets keep their own rules
			   (excluded via the NONE test above). */
			vmub.mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}
	}

	/* --- player drops (k5): floor items without lump --- */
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

		/* classname lookup (never FindItem: that matches the
		   display pickup_name, e.g. "Quad Damage", so every
		   dropped item was silently skipped and the mine4
		   tank quad never rode along). */
		it = FindItemByClassname(ent->classname);

		if (!it)
		{
			continue;
		}

		if (nk5 >= MKVL_MAX_K5)
		{
			VMU_BuildAbort("k5", (size_t)nk5, MKVL_MAX_K5);
			return 0;
		}

		vmub.k5[nk5].item = (uint8_t)ITEM_INDEX(it);
		vmub.k5[nk5].origin[0] = ent->s.origin[0];
		vmub.k5[nk5].origin[1] = ent->s.origin[1];
		vmub.k5[nk5].origin[2] = ent->s.origin[2];
		nk5++;
	}

	/* --- pending delayed uses: in-flight relay/timer delays.
	   Without records their fire time is lost on load (a pressed
	   button whose toggles fire at +1/+10s would never toggle).
	   Simple ones (only target + delay: security's laser relay
	   loops keep ~60 pending) take compact k12 records (cap 96);
	   killtarget/message ones stay in full k9 (cap 16). */
	for (i = 1; i < num_edicts; i++)
	{
		edict_t *ent = &g_edicts[i];
		size_t tl, kl, ml;
		float wl;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if ((strcmp(ent->classname, "DelayedUse") != 0) ||
			(ent->think != Think_Delay))
		{
			continue;
		}

		if (!ent->target || ((tl = strlen(ent->target)) == 0) ||
			(tl > 31))
		{
			continue;
		}

		kl = ent->killtarget ? strlen(ent->killtarget) : 0;
		ml = ent->message ? strlen(ent->message) : 0;

		if ((kl > 31) || (ml > 127))
		{
			continue;
		}

		wl = (float)(ent->nextthink - level.time);

		if ((kl == 0) && (ml == 0))
		{
			if (nk12 >= MKVL_MAX_K12)
			{
				Com_DPrintf("%s: k12 lleno, se ignora el resto\n",
					__func__);
				continue;
			}

			Mem_Zero(&vmub.k12[nk12], sizeof(vmub.k12[nk12]));
			vmub.k12[nk12].actplayer = (uint8_t)((ent->activator &&
				ent->activator->inuse && ent->activator->client) ?
				1 : 0);
			Q_strlcpy(vmub.k12[nk12].target, ent->target,
				sizeof(vmub.k12[nk12].target));
			vmub.k12[nk12].waitleft = wl > 0.0f ? wl : 0.0f;
			nk12++;
			continue;
		}

		if (nk9 >= MKVL_MAX_K9)
		{
			Com_DPrintf("%s: k9 lleno, se ignora el resto\n",
				__func__);
			break;
		}

		Mem_Zero(&vmub.k9[nk9], sizeof(vmub.k9[nk9]));
		vmub.k9[nk9].actplayer = (uint8_t)((ent->activator &&
			ent->activator->inuse && ent->activator->client) ?
			1 : 0);
		Q_strlcpy(vmub.k9[nk9].target, ent->target,
			sizeof(vmub.k9[nk9].target));
		Q_strlcpy(vmub.k9[nk9].killtarget,
			ent->killtarget ? ent->killtarget : "",
			sizeof(vmub.k9[nk9].killtarget));
		Q_strlcpy(vmub.k9[nk9].message,
			ent->message ? ent->message : "",
			sizeof(vmub.k9[nk9].message));
		vmub.k9[nk9].waitleft = wl > 0.0f ? wl : 0.0f;
		nk9++;
	}

	/* --- light styles (k11): live CS_LIGHTS strings rewritten
	   since spawn (lightramp runs, switchable-light toggles).
	   Without records every load resets the lighting to the
	   spawn defaults (e.g. the ware1 bank stays lit). A ramp
	   caught mid-flight records its END char instead of the
	   mid value: the one-shot upstream is spent and vanilla
	   would only complete it, so freezing mid-way would leave
	   the bank half-lit forever. */
	for (i = VMU_LightstyleDirtyNext(0);
		i >= 0; i = VMU_LightstyleDirtyNext(i + 1))
	{
		const char *live;
		size_t slen;
		int e, end;
		char endtext[2];

		if (nk11 >= MKVL_MAX_K11)
		{
			VMU_BuildAbort("k11", (size_t)nk11, MKVL_MAX_K11);
			return 0;
		}

		end = -1;

		for (e = 1; e < num_edicts; e++)
		{
			edict_t *rent = &g_edicts[e];

			if (!rent->inuse || !rent->classname ||
				(rent->think != target_lightramp_think) ||
				(rent->nextthink == 0) || !rent->enemy)
			{
				continue;
			}

			if (strcmp(rent->classname, "target_lightramp") != 0)
			{
				continue;
			}

			if (rent->enemy->style == i)
			{
				end = (int)('a' + rent->movedir[1]);

				if ((end < 'a') || (end > 'z'))
				{
					end = -1;
					break;
				}

				break;
			}
		}

		if (end >= 0)
		{
			endtext[0] = (char)end;
			endtext[1] = 0;
			live = endtext;
		}
		else
		{
			live = SV_VMU_GetLightstyle(i);
		}

		if (!live)
		{
			continue;
		}

		slen = strlen(live);

		if (slen >= MKVL_K11_TEXT)
		{
			return 0;
		}

		vmub.k11[nk11].style = (uint8_t)i;
		vmub.k11[nk11].len = (uint8_t)slen;
		Mem_Zero(vmub.k11[nk11].text, sizeof(vmub.k11[nk11].text));

		if (slen > 0)
		{
			memcpy(vmub.k11[nk11].text, live, slen);
		}

		nk11++;

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg build: k11 style %d '%s'\n",
				i, live);
		}
	}

	s.moncount = (uint16_t)nmon;
	s.mons = vmub.mons;
	s.entcount = (uint16_t)lumpcount;
	s.mask = vmub.mask;
	s.k2count = (uint16_t)nk2;
	s.k2 = vmub.k2;
	s.k5count = (uint16_t)nk5;
	s.k5 = vmub.k5;
	s.k6count = (uint16_t)nk6;
	s.k6 = vmub.k6;
	s.k7count = (uint16_t)nk7;
	s.k7 = vmub.k7;
	s.k8count = (uint16_t)nk8;
	s.k8 = vmub.k8;
	s.k9count = (uint16_t)nk9;
	s.k9 = vmub.k9;
	s.k10count = (uint16_t)nk10;
	s.k10 = vmub.k10;
	s.k11count = (uint16_t)nk11;
	s.k11 = vmub.k11;
	s.k12count = (uint16_t)nk12;
	s.k12 = vmub.k12;
	s.k13count = (uint16_t)nk13;
	s.k13 = vmub.k13;
	s.k14count = (uint16_t)nk14;
	s.k14 = vmub.k14;
	s.k15count = (uint16_t)nk15;
	s.k15 = vmub.k15;
	s.k16count = (uint16_t)nk16;
	s.k16 = vmub.k16;
	s.k17count = (uint16_t)nk17;
	s.k17 = vmub.k17;
	s.k18count = (uint16_t)nk18;
	s.k18 = vmub.k18;
	s.k19count = (uint16_t)nk19;
	s.k19 = vmub.k19;
	s.k20count = (uint16_t)nk20;
	s.k20 = vmub.k20;
	s.k21count = (uint16_t)nk21;
	s.k21 = vmub.k21;

	/* --- player --- */
	s.porigin[0] = player->s.origin[0];
	s.porigin[1] = player->s.origin[1];
	s.porigin[2] = player->s.origin[2];
	s.pitch = player->client->v_angle[PITCH];
	s.yaw = player->client->v_angle[YAW];
	s.pflags = (uint8_t)(((player->groundentity != NULL) ?
		MKVL_PFLAG_ONGROUND : 0) | MKVL_PFLAG_EXACT |
		((cl->ps.pmove.pm_flags & PMF_DUCKED) ? MKVL_PFLAG_DUCKED : 0) |
		((player->flags & FL_GODMODE) ? MKVL_PFLAG_GOD : 0) |
		((player->flags & FL_NOTARGET) ? MKVL_PFLAG_NOTARGET : 0) |
		((player->flags & FL_POWER_ARMOR) ? MKVL_PFLAG_POWERARMOR : 0) |
		((player->movetype == MOVETYPE_NOCLIP) ? MKVL_PFLAG_NOCLIP : 0));

	if (VMU_Debug())
	{
		for (i = 0; i < lumpcount; i++)
		{
			if (!(vmub.mask[i / 8] & (uint8_t)(1 << (i % 8))))
			{
				continue;
			}

			dbgcn = VMU_SpawnClassName(i);
			Com_Printf("VMU dbg build: bit %d %s\n",
				i, dbgcn ? dbgcn : "?");
		}
	}

	/* payload ceiling (not a table): name it too, or the next
	   security-scale event is a guessing game again. */
	need = mkvl_payload_len(&s);

	if ((need == 0) || (need > cap))
	{
		Com_Printf("VMU build abort: payload %u > cap %u on %s (mons %d k2 %d k5 %d k6 %d k7 %d k8 %d k9 %d k10 %d k11 %d k12 %d k13 %d k14 %d k15 %d k16 %d k17 %d k18 %d k19 %d k20 %d k21 %d)\n",
			(unsigned)need, (unsigned)cap,
			level.mapname[0] ? level.mapname : "?",
			nmon, nk2, nk5, nk6, nk7, nk8, nk9, nk10, nk11, nk12,
			nk13, nk14, nk15, nk16, nk17, nk18, nk19, nk20, nk21);
		return 0;
	}

	if (mkvl_build(buf, cap, &s) == 0)
	{
		Com_Printf("VMU build abort: serializer rejected payload %u on %s\n",
			(unsigned)need, level.mapname[0] ? level.mapname : "?");
		return 0;
	}

	return need;
}

/* Public entry: scratch is static (no zone allocation to fail under
   map-load pressure). Non-reentrant, same non-fatal contract. */
size_t
G_BuildVMUSave(uint8_t *buf, size_t cap)
{
	return VMU_BuildInner(buf, cap);
}
