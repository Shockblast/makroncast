/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: payload apply onto a fresh map.
 *
 * The map loads fresh (SpawnEntities) and is mutated here into the
 * saved state: player pers+shell, monsters (pose/cull), per-class
 * mask, k2 (exact health), k5 (drops), player (exact or entry).
 * world_only=1 (backtrack) leaves player pers/position intact.
 */

#include "savegame_vmu.h"
#include "tables/spawnfunc_decs.h"

/* moveinfo states (g_func.c defines them the same: TOP = end, BOTTOM = rest) */
#define VMU_STATE_TOP 0
#define VMU_STATE_BOTTOM 1
#define VMU_STATE_UP 2
#define VMU_STATE_DOWN 3

extern void target_laser_on(edict_t *self);
extern void target_laser_off(edict_t *self);
extern void target_laser_use(edict_t *self, edict_t *other, edict_t *activator);
extern void rotating_use(edict_t *self, edict_t *other, edict_t *activator);
extern void Think_Delay(edict_t *self);
extern void func_wall_use(edict_t *self, edict_t *other, edict_t *activator);
extern void Use_Multi(edict_t *ent, edict_t *other, edict_t *activator);
extern void door_secret_use(edict_t *self, edict_t *other, edict_t *activator);
extern void door_secret_move4(edict_t *self);
extern void button_return(edict_t *self);
extern void button_wait(edict_t *self);
extern void button_done(edict_t *self);
extern void train_next(edict_t *self);
extern void train_wait(edict_t *self);
extern void train_use(edict_t *self, edict_t *other, edict_t *activator);
extern void Move_Calc(edict_t *ent, vec3_t dest, void (*func)(edict_t *));
extern void AngleMove_Calc(edict_t *ent, void (*func)(edict_t *));
extern void door_use_areaportals(edict_t *self, qboolean open);
extern void door_hit_top(edict_t *self);
extern void door_hit_bottom(edict_t *self);
extern void plat_hit_top(edict_t *self);
extern void plat_hit_bottom(edict_t *self);
extern void SelectSpawnPoint(const edict_t *ent, vec3_t origin,
	vec3_t angles);
extern void door_go_down(edict_t *self);
extern void plat_go_up(edict_t *self);
extern void plat_go_down(edict_t *self);
extern void monster_use(edict_t *self, edict_t *other, edict_t *activator);
extern void monster_start_go(edict_t *self);
extern void func_object_touch(edict_t *self, edict_t *other,
	const cplane_t *plane, const csurface_t *surf);
extern void func_timer_think(edict_t *self);
extern void hurt_touch(edict_t *self, edict_t *other,
	const cplane_t *plane, const csurface_t *surf);
extern void misc_viper_bomb_prethink(edict_t *self);
extern void misc_viper_bomb_touch(edict_t *self, edict_t *other,
	const cplane_t *plane, const csurface_t *surf);
extern void misc_satellite_dish_think(edict_t *self);
extern void misc_banner_think(edict_t *ent);
extern void misc_eastertank_think(edict_t *self);
extern void misc_easterchick_think(edict_t *self);
extern void misc_easterchick2_think(edict_t *self);
extern void commander_body_drop(edict_t *self);
extern void commander_body_think(edict_t *self);
extern void target_explosion_explode(edict_t *self);
extern void target_earthquake_restore(edict_t *self, float wait_left,
	float mid_left);

/* spawnflags bit: door waits in both states for a trigger (no auto) */
#define VMU_DOOR_TOGGLE 32

/* Apply scratch (BSS, not zone): backtrack applies right after a map load
   when the DC managed heap is near its peak; a failed zone alloc there
   would reject the restore and leave the map fresh (enemies revived). */
#define VMU_APPLY_LUMP_MAX 2048
static int16_t vmu_apply_byspawn[VMU_APPLY_LUMP_MAX];
static uint8_t vmu_apply_kept[(VMU_APPLY_LUMP_MAX + 7) / 8];

/* Unchain a turret driver without killing it (cull / DEAD-restore path):
   mirrors the unlink half of turret_driver_die. A culled driver must not
   stay linked: the breach keeps owner -> freed edict (use-after-free on
   the next think). A restored corpse must not stay linked either: the
   breach would keep aiming/firing a dead gunner. Drivers are always
   linked by settle (turret_driver_link runs a frame after spawn), so by
   apply time teammaster/target_ent are set; the guards are for foreign
   maps only. */
static void
VMU_DriverUnchain(edict_t *driver)
{
	edict_t *breach, *tm, *ent;
	int guard;

	if (!driver || !driver->inuse)
	{
		return;
	}

	if (strcmp(driver->classname, "turret_driver") != 0)
	{
		return;
	}

	breach = driver->target_ent;
	tm = driver->teammaster;

	if (!breach || !breach->inuse || !tm || !tm->inuse)
	{
		return;
	}

	if (!(driver->flags & FL_TEAMSLAVE))
	{
		return;
	}

	guard = 0;

	for (ent = tm;
		ent && (ent->teamchain != driver) && (guard < MAX_EDICTS);
		ent = ent->teamchain)
	{
		guard++;
	}

	if (ent)
	{
		ent->teamchain = NULL;
	}

	driver->teammaster = NULL;
	driver->flags &= ~FL_TEAMSLAVE;
	breach->owner = NULL;

	if (breach->teammaster && breach->teammaster->inuse)
	{
		breach->teammaster->owner = NULL;
	}
}

/* Spawner: creates a monster by mkvl_monster_names[] id. */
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

	/* G_Spawn clears the tracking: born lump-less on purpose */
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
	qboolean is_rot, is_plat, is_secret;

	if (!mv)
	{
		return;
	}

	is_rot = (strcmp(ent->classname, "func_door_rotating") == 0);
	is_plat = (strncmp(ent->classname, "func_plat", 9) == 0);
	is_secret = (strcmp(ent->classname, "func_door_secret") == 0);

	/* a snap is a teleport: the inherited velocity from the
	   fresh spawn (e.g. the mid-air auto-open by spawn touch
	   when the apply lands) would keep integrating via
	   SV_Physics_Pusher and throw the door off its track.
	   Zeroed: the pending relaunch drives it. */
	VectorClear(ent->velocity);
	VectorClear(ent->avelocity);

	if (is_rot)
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

	if (to_end)
	{
		/* doors/rotating: TOP = open end; plats: BOTTOM = down end */
		mv->state = is_plat ? VMU_STATE_BOTTOM : VMU_STATE_TOP;

		if (!is_plat)
		{
			door_use_areaportals(ent, true);
		}

		/* resume auto-close like door_hit_top does; a killed
		   think would freeze the door open forever */
		if (!is_secret && !is_plat &&
			!(ent->spawnflags & VMU_DOOR_TOGGLE) &&
			(MV(ent)->wait >= 0))
		{
			ent->think = door_go_down;
			ent->nextthink = level.time + MV(ent)->wait;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: %s relaunch close in %.0f\n",
					ent->classname, MV(ent)->wait);
			}
		}
		else if (is_plat && !ent->targetname)
		{
			/* untargeted loopers: resume the cycle upward */
			ent->think = plat_go_up;
			ent->nextthink = level.time + 3.0f;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: %s relaunch plat_go_up\n",
					ent->classname);
			}
		}
		else if (is_plat)
		{
			/* targeted plat snapped down: hold it only if it
			   waits forever (wait -1, e.g. a lift called
			   down); otherwise relaunch upward like
			   plat_hit_bottom does. A killed think would
			   freeze a wait-and-return lift down forever
			   (ware2 elevators rest UP). */
			if (MV(ent)->wait >= 0)
			{
				ent->think = plat_go_up;
				ent->nextthink = level.time + MV(ent)->wait;

				if (VMU_Debug())
				{
					Com_Printf("VMU dbg apply: %s relaunch plat_go_up in %.0f\n",
						ent->classname, MV(ent)->wait);
				}
			}
			else
			{
				ent->think = NULL;
				ent->nextthink = 0.0f;
			}
		}
		else
		{
			ent->think = NULL;
			ent->nextthink = 0.0f;
		}
	}
	else
	{
		mv->state = is_plat ? VMU_STATE_TOP : VMU_STATE_BOTTOM;

		if (!is_plat)
		{
			door_use_areaportals(ent, false);
		}

		if (is_plat && !ent->targetname)
		{
			ent->think = plat_go_down;
			ent->nextthink = level.time + 3.0f;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: %s relaunch plat_go_down\n",
					ent->classname);
			}
		}
		else
		{
			ent->think = NULL;
			ent->nextthink = 0.0f;
		}
	}

	KillBox(ent);
	SV_LinkEdict(ent);
}

/* Rest pose for an unmarked mover (the save says rest): undo any
   settle-frame motion that ran between SpawnEntities and the apply.
   The two G_RunFrame in SV_SpawnServer simulate the fresh map before
   PostSpawn: a spawn touch (e.g. a monster born overlapping the
   trigger field, like base1 lump 250) can set a shut door moving,
   and the apply would otherwise leave it open. k7 (later loop)
   overrides where it applies.
   Plain doors + rotating doors only (no secrets, no plats, no fans:
   plats loop by design, fans auto-spin, the rest can't self-move).
   START_OPEN rests open (pos1 post-swap) with portals open. */
static void
snap_rest(edict_t *ent, int lumpidx)
{
	moveinfo_t *mv = MV(ent);
	int so;

	if (!mv)
	{
		return;
	}

	so = (ent->spawnflags & 1);

	if (strcmp(ent->classname, "func_door_rotating") == 0)
	{
		VectorCopy(mv->start_angles, ent->s.angles);
	}
	else
	{
		VectorCopy(mv->start_origin, ent->s.origin);
		VectorCopy(ent->s.origin, ent->s.old_origin);
	}

	mv->state = VMU_STATE_BOTTOM;
	ent->think = NULL;
	ent->nextthink = 0.0f;
	VectorClear(ent->velocity);
	VectorClear(ent->avelocity);

	if (!(ent->flags & FL_TEAMSLAVE))
	{
		ent->s.sound = 0;
	}

	door_use_areaportals(ent, (qboolean)(so != 0));
	SV_LinkEdict(ent);

	if (VMU_Debug())
	{
		Com_Printf("VMU dbg apply: lump %d %s rest\n",
			lumpidx, ent->classname);
	}
}

/* Exact restore can land the player inside a snapped brush
   (KillBox only clears edicts, never world/brushes): the camera
   ends up inside a wall (fullscreen face). Walk straight up until
   free. Never fall back to entry here: that would look like a
   "returned to start" bug. */
static void
VMU_ResolvePlayerEmbedding(edict_t *pent)
{
	trace_t trace;
	int mask, nudges;

	if (!pent || !pent->inuse || !pent->client)
	{
		return;
	}

	if (pent->movetype == MOVETYPE_NOCLIP)
	{
		return;
	}

	mask = pent->clipmask ? pent->clipmask : MASK_SOLID;
	nudges = 0;

	while (nudges < 16)
	{
		trace = SV_Trace(pent->s.origin, pent->mins, pent->maxs,
			pent->s.origin, pent, mask);

		if (!trace.startsolid)
		{
			break;
		}

		pent->s.origin[2] += 8.0f;
		nudges++;
	}

	if (nudges == 0)
	{
		return;
	}

	VectorCopy(pent->s.origin, pent->s.old_origin);
	pent->client->ps.pmove.origin[2] = (short)(pent->s.origin[2] * 8.0f);
	SV_LinkEdict(pent);

	/* loud: an embedding means save/load put the player inside
	   solid (fullscreen face). The cause hunt needs this line. */
	Com_Printf("VMU: player un-stuck nudged up %d\n", nudges * 8);

	if (trace.startsolid)
	{
		Com_Printf("VMU: player STILL stuck after nudge\n");
	}
}

/* B3 anti-softlock helpers: is there anyone left alive who can
   still fire the named door? A shut START_OPEN door whose openers
   are all exhausted is a dead end no load can ever leave (city3
   t145: the approach once spent itself closing it, the crosslevel
   armer went with the one-shot entry logic). Ordinary doors are
   open when marked (the mask pass already restored them), so B3
   must not snap them back to their shut rest pose. */
static int
VMU_ArmerAlive(const char *targetname)
{
	int e;

	if (!targetname || !targetname[0])
	{
		return 0;
	}

	for (e = 1; e < num_edicts; e++)
	{
		edict_t *a = &g_edicts[e];

		if (!a->inuse || !a->target ||
			(strcmp(a->target, targetname) != 0))
		{
			continue;
		}

		/* pending think (e.g. a crosslevel target about to
		   arm) counts: it will fire. Depth 1, no recursion. */
		if (a->use || a->think)
		{
			return 1;
		}
	}

	return 0;
}

static int
VMU_DoorOpenerAlive(const char *doorname)
{
	int e;

	if (!doorname || !doorname[0])
	{
		return 0;
	}

	for (e = 1; e < num_edicts; e++)
	{
		edict_t *o = &g_edicts[e];

		if (!o->inuse || !o->classname)
		{
			continue;
		}

		if (VMU_IsMonsterClass(o->classname))
		{
			int aims = (o->target &&
					(strcmp(o->target, doorname) == 0)) ||
				(o->deathtarget &&
					(strcmp(o->deathtarget, doorname) == 0));

			/* corpses already fired on death; only the
			   living can still open it (by dying). */
			if (aims && (o->health > 0))
			{
				return 1;
			}

			continue;
		}

		if (!o->target || (strcmp(o->target, doorname) != 0))
		{
			continue;
		}

		/* spent one-shots clear use on fire. */
		if (!o->use && !o->think)
		{
			continue;
		}

		/* A named trigger only fires when something uses it:
		   key slots (fired by a touch volume or relay) and dormant
		   brush triggers (waiting to be armed) count only with a
		   live user behind them. Unnamed relays and timers fire
		   whenever used. */
		if (o->targetname &&
			((strcmp(o->classname, "trigger_once") == 0) ||
			(strcmp(o->classname, "trigger_multiple") == 0)))
		{
			if ((o->solid == SOLID_NOT) &&
				!VMU_ArmerAlive(o->targetname))
			{
				continue;
			}

			return 1;
		}

		if (strcmp(o->classname, "trigger_key") == 0)
		{
			/* keys fire only when used by name; an unnamed one
			   can never be reached. */
			if (!o->targetname || !VMU_ArmerAlive(o->targetname))
			{
				continue;
			}

			return 1;
		}

		return 1;
	}

	return 0;
}

qboolean
G_ApplyVMUSave(const uint8_t *buf, size_t len, int world_only,
	char *err, size_t errlen)
{
	mkvl_save_t s;
	gclient_t *shell_cl;
	client_persistant_t *shell_pers;
	edict_t *shell_pent;
	edict_t *k2ent;
	edict_t *player_pent;
	int16_t *byspawn = vmu_apply_byspawn;
	uint8_t *kept = vmu_apply_kept;
	int i, e, lumpcount, culled = 0, maskfreed = 0;
	int prc, pfov, to_end, sflags, is_wall;
	uint8_t k5_iid;
	float k5_ox, k5_oy, k5_oz;

	if (!buf || !VMU_SpawnReady())
	{
		goto applyfail;
	}

	prc = mkvl_parse(buf, len, &s);

	if (prc != 0)
	{
		if (err && errlen && !err[0])
		{
			if (prc == -3)
			{
				Q_strlcpy(err, "version mismatch (old save)",
					errlen);
			}
			else
			{
				Q_strlcpy(err, "payload truncated",
					errlen);
			}
		}

		goto applyfail;
	}

	/* hard gates: skill and itemlist define the lump */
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

	if ((s.entcount != lumpcount) || (lumpcount <= 0) ||
		(lumpcount > VMU_APPLY_LUMP_MAX))
	{
		if (err && errlen)
		{
			Q_strlcpy(err, "entity count changed", errlen);
		}

		return false;
	}

	for (i = 0; i < lumpcount; i++)
	{
		byspawn[i] = -1;
	}

	Mem_Zero(kept, (lumpcount + 7) / 8);

	for (e = 1; e < num_edicts; e++)
	{
		int sidx = VMU_SpawnIndex(e);

		if ((sidx >= 0) && (sidx < lumpcount) && g_edicts[e].inuse)
		{
			byspawn[sidx] = (int16_t)e;
		}
	}

	/* --- pers (full only; backtrack touches no live state) --- */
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

		/* fresh slate (like PutClientInServer): stale pointers
		   from the previous map would hang the first frame */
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

		if (s.pflags & MKVL_PFLAG_GOD)
		{
			pers->savedFlags |= FL_GODMODE;
		}

		if (s.pflags & MKVL_PFLAG_NOTARGET)
		{
			pers->savedFlags |= FL_NOTARGET;
		}

		if (s.pflags & MKVL_PFLAG_POWERARMOR)
		{
			pers->savedFlags |= FL_POWER_ARMOR;
		}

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

		/* explicit load = the session continues with this state */
		game.autosaved = true;
	}

	/* --- body shell (always: on backtrack the respawn
	   left g_edicts[1] without inuse and ClientConnect needs the
	   body to "take" it. On world-only it uses the live pers. --- */
	shell_cl = &game.clients[0];
	shell_pers = &shell_cl->pers;

	if (shell_pers->health <= 0)
	{
		InitClientPersistant(shell_cl);
		shell_pers = &shell_cl->pers;
	}

	/* body shell (mirror of PutClientInServer, SP) */
	shell_pent = &g_edicts[1];
	shell_pent->client = shell_cl;
	shell_pent->inuse = true;
	shell_pent->classname = "player";
	shell_pent->takedamage = DAMAGE_AIM;
	shell_pent->movetype = MOVETYPE_WALK;
	shell_pent->viewheight = 22;
	shell_pent->mass = 200;
	shell_pent->solid = SOLID_BBOX;
	shell_pent->deadflag = DEAD_NO;
	shell_pent->air_finished = level.time + 12;
	shell_pent->clipmask = MASK_PLAYERSOLID;
	shell_pent->model = "players/male/tris.md2";
	shell_pent->pain = player_pain;
	shell_pent->die = player_die;
	shell_pent->waterlevel = 0;
	shell_pent->watertype = 0;
	shell_pent->svflags = 0;
	shell_pent->flags &= ~FL_NO_KNOCKBACK;
	shell_pent->groundentity = NULL;
	VectorSet(shell_pent->mins, -16, -16, -24);
	VectorSet(shell_pent->maxs, 16, 16, 32);
	VectorClear(shell_pent->velocity);
	shell_pent->s.modelindex = 255;
	shell_pent->s.modelindex2 = 255;
	shell_pent->s.skinnum = 0;
	shell_pent->s.frame = 0;

	Mem_Zero(&shell_cl->ps, sizeof(shell_cl->ps));
	pfov = 90;

	if (shell_cl->pers.userinfo[0])
	{
		pfov = (int)strtol(Info_ValueForKey(
			shell_cl->pers.userinfo, "fov"), (char **)NULL, 10);

		if ((pfov < 1) || (pfov > 160))
		{
			pfov = 90;
		}
	}

	shell_cl->ps.fov = pfov;
	shell_cl->ammo_index = 0;

	if (shell_pers->weapon)
	{
		shell_cl->ps.gunindex = SV_ModelIndex(shell_pers->weapon->view_model);
		shell_cl->ammo_index = GetWeaponAmmoIndex(shell_pers->weapon);
	}

	shell_cl->ps.stats[STAT_HEALTH] = shell_pers->health;

	/* edict vitality from pers (what PutClientInServer
	   does via FetchClientEntData: without it the shell is
	   born with 0 hp and the death code runs on the player) */
	shell_pent->health = shell_pers->health;
	shell_pent->max_health = shell_pers->max_health;
	shell_pent->flags |= shell_pers->savedFlags;

	/* --- monsters: pose + cull --- */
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

		if ((m.mflags & MKVL_MFLAG_DEAD) && VMU_IsExplodingBoss(ent->classname))
		{
			/* pre-fix saves recorded these as corpses (MIDDEATH
			   replay or settled pose); live they always end
			   gone (BossExplode -> ThrowHead recycles the edict
			   into the head gib, then G_FreeEdict). Free the
			   fresh copy instead of posing a body. */
			G_FreeEdict(ent);
			culled++;
			continue;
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
		ent->s.frame = (int)m.frame;
		ent->s.skinnum = (int)m.skin;

		/* trigger-spawned (dormant) fresh copy, but the record says
		   it was out in the world: promote with the vanilla wake
		   delta (solid/movetype/visibility/use + start_go for the
		   think/move). Without this a restored woken monster keeps
		   SVF_NOCLIENT + MOVETYPE_NONE forever (invisible; MIDDEATH
		   replays freeze mid-fall), and only a crosslevel re-wake
		   (backtrack entries) would accidentally fix it. A record
		   exists iff it was awake at save (dormant get none), so
		   this never touches the still-dormant. */
		if ((ent->svflags & SVF_NOCLIENT) &&
			(ent->movetype == MOVETYPE_NONE) &&
			(ent->solid == SOLID_NOT))
		{
			ent->solid = SOLID_BBOX;
			ent->movetype = MOVETYPE_STEP;
			ent->svflags &= ~SVF_NOCLIENT;
			ent->air_finished = level.time + 12;
			ent->use = monster_use;
			monster_start_go(ent);
		}

		if (m.mflags & MKVL_MFLAG_DEAD)
		{
			/* corpse: visible body, no AI (vanilla keeps
			   corpses solid + shootable). Lying box like the
			   *_dead endfuncs (tall standing box would absorb
			   shots that visually miss); TOSS lets it settle */
			ent->health = 0;
			ent->takedamage = DAMAGE_YES;
			ent->solid = SOLID_BBOX;
			ent->movetype = MOVETYPE_TOSS;
			ent->maxs[2] = ent->mins[2] + 16;
			ent->enemy = NULL;
			ent->svflags |= SVF_DEADMONSTER;

			if (m.mflags & MKVL_MFLAG_MIDDEATH)
			{
				/* complete the death synchronously instead of
				   replaying it over frames: the think a replay
				   needs is fragile (a dormant-spawned fresh copy
				   never establishes it, and anything that clears
				   it freezes the corpse mid-anim — then every
				   save re-captures MIDDEATH and every load
				   replays forever, e.g. the security supertank
				   stuck at frame 0). Exploding bosses
				   (supertank/boss2/jorg) never reach here: they
				   are freed above, since live they always end
				   gone (BossExplode -> ThrowHead). die() picks
				   the death move; snap to its end pose and run
				   its endfunc like M_MoveFrame would at the end
				   (skipping the frame actions, so no per-load
				   gib shower). */
				ent->deadflag = DEAD_NO;
				ent->enemy = &g_edicts[1];
				ent->die(ent, &g_edicts[0], &g_edicts[1],
					0, ent->s.origin);

				if (MI(ent)->currentmove)
				{
					ent->s.frame = MI(ent)->currentmove->lastframe;

					if (MI(ent)->currentmove->endfunc)
					{
						MI(ent)->currentmove->endfunc(ent);
					}
				}

				ent->deadflag = DEAD_DEAD;
				ent->think = NULL;
				ent->nextthink = 0.0f;
				SV_LinkEdict(ent);
				continue;
			}

			ent->deadflag = DEAD_DEAD;
			ent->think = NULL;
			ent->nextthink = 0.0f;

			/* unreachable-by-construction (a driver always gibs:
			   gib_health 0), but a chained corpse would keep the
			   breach aiming/firing. die() above unchains itself. */
			VMU_DriverUnchain(ent);

			SV_LinkEdict(ent);
			continue;
		}

		SV_LinkEdict(ent);

		if ((m.mflags & MKVL_MFLAG_AGGRO) && !world_only)
		{
			/* resume the hunt properly: HuntTarget picks the
			   run move (or stand for stand-ground), faces the
			   enemy and plays the sight sound. Just setting
			   enemy left them standing dumb (ai_stand without
			   AI_STAND_GROUND never re-engages). */
			ent->enemy = &g_edicts[1];
			FoundTarget(ent);

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: aggro resume lump %d\n",
					(int)m.spawn_idx);
			}
		}
	}

	/* no record and no corpse: gibbed or missing -> cull */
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
			/* gibbed driver: unchain first or the breach keeps
			   owner -> freed edict (next think uses it). */
			VMU_DriverUnchain(ent);
			G_FreeEdict(ent);
			culled++;
		}
	}

	/* --- per-class mask --- */
	for (i = 0; i < lumpcount; i++)
	{
		const char *cn;
		edict_t *ent;
		int marked;

		marked = (s.mask[i >> 3] & (uint8_t)(1 << (i & 7))) != 0;

		cn = VMU_SpawnClassName(i);

		if (!cn)
		{
			continue;
		}

		if (byspawn[i] < 0)
		{
			/* absent in fresh = impossible (the map brings
			   everything); the bit is for the inverse case */
			continue;
		}

		ent = &g_edicts[byspawn[i]];

		if (!ent->inuse)
		{
			continue;
		}

		/* Unmarked plain door: force rest. The settle frames
		   already simulated the fresh map and a spawn touch
		   (e.g. the soldier born over the base1 lump 250 door
		   trigger) may have set it moving; the save says rest.
		   k7 (later loop) wins where it applies. */
		if (!marked &&
			((strcmp(ent->classname, "func_door") == 0) ||
			(strcmp(ent->classname, "func_door_rotating") == 0)) &&
			(ent->use != door_secret_use) && MV(ent))
		{
			snap_rest(ent, i);
			continue;
		}

		if (!marked)
		{
			continue;
		}

		switch (VMU_Classify(cn))
		{
		case VMUCLS_DOOR:
		/* differs from spawn: snap to the alternate end.
		   Fresh spawns at rest, so the saved "near" position
		   is not in the payload: to_end = 1 is the open/end
		   side (untargeted plats rest at end -> 0).
		   Relaunch lives in snap_door. Backtrack entries leave
		   lifts at rest (fresh spawn pose): the entry is
		   authored expecting them there. */
			to_end = 1;

			if (world_only && VMU_IsLift(ent))
			{
				break;
			}

			/* spinner state differs from spawn (the build only
			   marks them for that): one toggle restores it. No
			   snap, no think surgery, no portals — angles wrap
			   forever on a spinner and the fresh copy already
			   spins (START_ON) or rests correctly. */
			if (strcmp(ent->classname, "func_rotating") == 0)
			{
				if (VMU_Debug())
				{
					Com_Printf("VMU dbg apply: lump %d fan toggle\n",
						i);
				}

				rotating_use(ent, NULL, NULL);
				break;
			}

			/* secret doors run their own cycle on offsets from
			   rest (0,0,0) and are renamed to func_door by
			   their SP, so generic snap (which keys on
			   classname) would force portals open + replay
			   sounds on an unmoved door. Complete the opening
			   instead, then resume the close timer (wait -1
			   holds open). move4..move6 always finish the
			   cycle, so this never leaves a stuck door. */
			if (ent->use == door_secret_use)
			{
				if (VMU_Debug())
				{
					Com_Printf("VMU dbg apply: lump %d secret -> open, wait %.0f\n",
						i, ent->wait);
				}

				VectorCopy(ent->pos2, ent->s.origin);
				VectorCopy(ent->s.origin, ent->s.old_origin);
				door_use_areaportals(ent, true);
				KillBox(ent);
				SV_LinkEdict(ent);

				if (ent->wait == -1)
				{
					ent->think = NULL;
					ent->nextthink = 0.0f;
				}
				else
				{
					ent->think = door_secret_move4;
					ent->nextthink = level.time + ent->wait;
				}

				break;
			}

			/* START_OPEN doors rest open (pos1 post-swap): an
			   away bit means shut. Snap shut with portals
			   closed and no relaunch (vanilla stays shut until
			   used again); relaunching door_go_down here would
			   reopen it by itself after wait seconds. */
			if (((strcmp(ent->classname, "func_door") == 0) ||
				(strcmp(ent->classname, "func_door_rotating") == 0)) &&
				(VMU_SpawnFlags(i) & 1))
			{
				if (VMU_Debug())
				{
					Com_Printf("VMU dbg apply: lump %d %s START_OPEN shut\n",
						i, ent->classname);
				}

				if (strcmp(ent->classname,
					"func_door_rotating") == 0)
				{
					VectorCopy(ent->pos2, ent->s.angles);
				}
				else
				{
					VectorCopy(ent->pos2, ent->s.origin);
					VectorCopy(ent->s.origin,
						ent->s.old_origin);
				}

				MV(ent)->state = VMU_STATE_BOTTOM;
				door_use_areaportals(ent, false);
				KillBox(ent);
				SV_LinkEdict(ent);
				ent->think = NULL;
				ent->nextthink = 0.0f;
				break;
			}

			if ((strncmp(ent->classname, "func_plat", 9) == 0) &&
				!ent->targetname)
			{
				to_end = 0;
			}

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: lump %d %s snap to_end %d\n",
					i, ent->classname, to_end);
			}

			snap_door(ent, to_end);
			break;

		case VMUCLS_ITEM:
		case VMUCLS_TRIG1:
		case VMUCLS_BODY:
		case VMUCLS_TRAIN:
		case VMUCLS_OBJECT:
			G_FreeEdict(ent);
			maskfreed++;
			break;

		case VMUCLS_BUTTON:
			/* pressed at save: complete the press, then resume
			   the return (wait -1 holds: stays down, spent, so
			   a one-shot secret behind it can't be re-earned) */
			VectorCopy(ent->pos2, ent->s.origin);
			VectorCopy(ent->s.origin, ent->s.old_origin);
			MV(ent)->state = VMU_STATE_TOP;
			ent->s.frame = 1;
			ent->s.effects &= ~EF_ANIM01;
			ent->s.effects |= EF_ANIM23;
			SV_LinkEdict(ent);

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: lump %d button spent\n",
					i);
			}

			if (ent->wait == -1)
			{
				ent->think = NULL;
				ent->nextthink = 0.0f;
			}
			else
			{
				ent->think = button_return;
				ent->nextthink = level.time + ent->wait;
			}

			break;

		case VMUCLS_WALL:
			/* trigger-spawned walls marked solid need a
			   respawn (a fresh copy would be non-solid);
			   START_ON func_walls marked OFF restore OFF
			   (fresh spawns solid); plain destroyed ones
			   stay freed */
			sflags = VMU_SpawnFlags(i);
			is_wall = (strcmp(ent->classname,
				"func_wall") == 0);

			if ((sflags & 1) && (!is_wall || !(sflags & 4)))
			{
				ent->solid = (strcmp(ent->classname,
					"misc_explobox") == 0) ?
					SOLID_BBOX : SOLID_BSP;
				ent->svflags &= ~SVF_NOCLIENT;

				if (!(sflags & 2))
				{
					ent->use = NULL;
				}

				KillBox(ent);
				SV_LinkEdict(ent);
			}
			else if (is_wall && (sflags & 4))
			{
				/* OFF at save (or old damage repaired by the
				   build): keep it down instead of freeing.
				   TOGGLE walls stay flippable; one-shots
				   keep use NULL so they can't be re-earned. */
				ent->solid = SOLID_NOT;
				ent->svflags |= SVF_NOCLIENT;

				if (!(sflags & 2))
				{
					ent->use = NULL;
				}
				else if (!ent->use)
				{
					/* damaged by an old build (it cleared
					   use on solid START_ON walls):
					   flippable again, TOGGLE never
					   spends use */
					ent->use = func_wall_use;
				}

				SV_LinkEdict(ent);
			}
			else
			{
				G_FreeEdict(ent);
				maskfreed++;
			}
			break;

		case VMUCLS_LASER:
			/* differs from spawn: toggle once (bit 0 only;
			   the record keeps the low 3 bits for walls,
			   see VMU_SpawnRecord). The apply cancels the
			   pending start, so it restores use (start
			   always sets it); without this a load leaves
			   the laser untoggleable. */
			if (VMU_SpawnFlags(i) & 1)
			{
				target_laser_off(ent);
			}
			else
			{
				target_laser_on(ent);
			}

			ent->use = target_laser_use;
			break;

		case VMUCLS_PORTAL:
			/* open at save (fresh spawns closed and the
			   opener is already spent): reopen without
			   touching use (repeatable toggles keep
			   working). */
			ent->count = 1;
			CM_SetAreaPortalState(ent->style, true);
			break;

		case VMUCLS_TRIG:
			/* missing at save (killtarget-freed: repeatables
			   never unspawn themselves): keep it gone instead
			   of resurrecting it armed. The live armed state
			   rides k10 now (the old mask re-arm would revive
			   a should-be-gone trigger, e.g. the train
			   redkeygate/trig1 pair). */
			G_FreeEdict(ent);
			maskfreed++;
			break;

		default:
			break;
		}

		if (VMU_IsExplodingBoss(cn))
		{
			/* gone-for-good marker (build sets it for dead or
			   freed ones; nothing else ever marks a monster
			   lump): free the fresh copy even if still dormant
			   (the cull keeps dormant copies, which would
			   otherwise re-wake at full health). */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (strcmp(cn, "func_timer") == 0)
		{
			/* killtarget-freed timer (build marks missing ones,
			   timers never unspawn themselves): keep it gone
			   instead of resurrecting it running. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (strcmp(cn, "trigger_hurt") == 0)
		{
			/* killtarget-freed hurt field (build marks missing
			   ones, hurts never unspawn themselves): keep it
			   gone instead of resurrecting invisible damage. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (strcmp(cn, "trigger_push") == 0)
		{
			/* fired PUSH_ONCE or killtarget-freed (build marks
			   missing ones): keep it gone instead of
			   resurrecting the push. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (strcmp(cn, "misc_blackhole") == 0)
		{
			/* consumed one-shot flash (build marks missing
			   ones): keep it gone instead of replaying it. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (strcmp(cn, "misc_viper_bomb") == 0)
		{
			/* exploded bomb (build marks missing ones): keep it
			   gone instead of restocking it. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if ((strcmp(cn, "misc_viper") == 0) ||
			(strcmp(cn, "misc_strogg_ship") == 0))
		{
			/* killtarget-freed flyby (build marks missing
			   ones): keep it gone instead of resurrecting it.
			   Engaged ones ride k6 (below), never the mask. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (strcmp(cn, "point_combat") == 0)
		{
			/* pathtarget killtarget-freed point (build marks
			   missing ones): keep it gone. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if ((strcmp(cn, "func_clock") == 0) ||
			(strcmp(cn, "func_killbox") == 0) ||
			(strcmp(cn, "monster_commander_body") == 0))
		{
			/* finished one-shot clock / spent killbox / freed
			   commander body (stateful live ones ride
			   k14/k16/k19): keep gone. */
			G_FreeEdict(ent);
			maskfreed++;
		}

		if (VMU_IsMonsterClass(cn) && !VMU_IsExplodingBoss(cn))
		{
			/* consumed trigger-spawn (woken live, gibbed, mask
			   bit set): keep it gone instead of resurrecting it
			   dormant into a still-armed trigger zone. Exploding
			   bosses keep their own handler below. Re-stamp the
			   woken bit: it is runtime-only (cleared per map at
			   SpawnBegin), so without this the next save loses
			   the mask and the following load resurrects. */
			VMU_MarkWoken(i);
			G_FreeEdict(ent);
			maskfreed++;
		}

		if ((strcmp(cn, "target_speaker") == 0) ||
			(strcmp(cn, "trigger_relay") == 0) ||
			(strcmp(cn, "light") == 0) ||
			((strncmp(cn, "target_", 7) == 0) &&
			(VMU_Classify(cn) == VMUCLS_NONE)))
		{
			/* killtarget-freed infrastructure (build marks
			   missing ones, none of these unspawn themselves):
			   keep it gone instead of resurrecting it. The
			   TRIG1/LASER targets keep their own rules
			   (excluded via the NONE test above). */
			G_FreeEdict(ent);
			maskfreed++;
		}
	}

	/* --- k2: damaged walls (exact health) --- */
	for (i = 0; i < s.k2count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k2 +
			(size_t)i * MKVL_K2REC_SIZE;
		size_t q = 1;
		int isok = 1;
		uint16_t idx, hp;

		if (base[0] != 2)
		{
			continue;
		}

		idx = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);
		hp = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &isok);

		if (!isok || (idx >= lumpcount) || (byspawn[idx] < 0))
		{
			continue;
		}

		k2ent = &g_edicts[byspawn[idx]];

		if (!k2ent->inuse || !k2ent->classname)
		{
			continue;
		}

		/* any destructible wall class (func_wall,
		   func_explosive, explobox, turret_breach) */
		if (VMU_Classify(k2ent->classname) != VMUCLS_WALL)
		{
			continue;
		}

		k2ent->health = (int)hp;
	}

	/* --- k5: player drops --- */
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
			continue;
		}

		k5_iid = mkvl_get_u8(base, &q,
			MKVL_K5REC_SIZE, &isok);
		k5_ox = mkvl_get_f32(base, &q,
			MKVL_K5REC_SIZE, &isok);
		k5_oy = mkvl_get_f32(base, &q,
			MKVL_K5REC_SIZE, &isok);
		k5_oz = mkvl_get_f32(base, &q,
			MKVL_K5REC_SIZE, &isok);

		if (!isok || (k5_iid == 0) || (k5_iid >= itemlist_len))
		{
			continue;
		}

		it = GetItemByIndex(k5_iid);

		if (!it)
		{
			continue;
		}

		dropped = Drop_Item(&g_edicts[1], it);

		if (!dropped)
		{
			continue;
		}

		dropped->s.origin[0] = k5_ox;
		dropped->s.origin[1] = k5_oy;
		dropped->s.origin[2] = k5_oz;
		VectorCopy(dropped->s.origin, dropped->s.old_origin);
		VectorClear(dropped->velocity);
		dropped->touch = Touch_Item;
		dropped->think = NULL;
		dropped->nextthink = 0.0f;
		dropped->owner = NULL;
		SV_LinkEdict(dropped);
	}

	/* level discoveries (both modes: world state, not player
	   state; totals are recounted by the fresh SpawnEntities) */
	if (s.has_stats)
	{
		level.found_secrets = (int)s.secrets;
		level.found_goals = (int)s.goals;
	}

	if (s.has_kills)
	{
		level.killed_monsters = (int)s.kills;
	}

	/* --- k6: trains (resume their run) --- */
	for (i = 0; i < s.k6count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k6 +
			(size_t)i * MKVL_K6REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, corner, is_train;
		uint8_t flags;
		float ox, oy, oz, wl;
		edict_t *ent, *cent;
		vec3_t dest;

		if (base[0] != 6)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K6REC_SIZE, &isok);
		flags = mkvl_get_u8(base, &q, MKVL_K6REC_SIZE, &isok);
		corner = (int)mkvl_get_u16(base, &q, MKVL_K6REC_SIZE, &isok);
		ox = mkvl_get_f32(base, &q, MKVL_K6REC_SIZE, &isok);
		oy = mkvl_get_f32(base, &q, MKVL_K6REC_SIZE, &isok);
		oz = mkvl_get_f32(base, &q, MKVL_K6REC_SIZE, &isok);
		wl = mkvl_get_f32(base, &q, MKVL_K6REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		/* func_object rock (corner 0xFFFF, flags bit2): static
		   placement, no train resume. Without this the mine4
		   crusher respawns at the ceiling and falls again on
		   every load (func_object has no train state to key
		   on, so the build saves only the origin). */
		if ((flags & 4) && (corner == 0xFFFF))
		{
			edict_t *oent = &g_edicts[byspawn[idx]];

			if (!oent->inuse || !oent->classname ||
				(VMU_Classify(oent->classname) != VMUCLS_OBJECT))
			{
				continue;
			}

			/* trigger-spawn that already fired: fresh waits
			   SOLID_NOT with use intact, so activate it */
			if ((VMU_SpawnFlags(idx) & 1) &&
				(oent->solid == SOLID_NOT))
			{
				oent->solid = SOLID_BSP;
				oent->svflags &= ~SVF_NOCLIENT;
				oent->use = NULL;
				KillBox(oent);
			}

			oent->s.origin[0] = ox;
			oent->s.origin[1] = oy;
			oent->s.origin[2] = oz;
			VectorCopy(oent->s.origin, oent->s.old_origin);
			VectorClear(oent->velocity);
			oent->movetype = MOVETYPE_TOSS;
			oent->solid = SOLID_BSP;
			oent->svflags &= ~SVF_NOCLIENT;
			oent->touch = func_object_touch;
			oent->think = NULL;
			oent->nextthink = 0.0f;
			SV_LinkEdict(oent);

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: object lump %d pos %.0f %.0f %.0f\n",
					idx, ox, oy, oz);
			}

			continue;
		}

		if ((corner < 0) || (corner >= lumpcount) ||
			(byspawn[corner] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];
		cent = &g_edicts[byspawn[corner]];

		if (!ent->inuse || !cent->inuse || !ent->classname ||
			((VMU_Classify(ent->classname) != VMUCLS_TRAIN) &&
			(strcmp(ent->classname, "misc_viper") != 0) &&
			(strcmp(ent->classname, "misc_strogg_ship") != 0)))
		{
			continue;
		}

		/* START_ON is train-only state (vipers/ships never read
		   it); keep it off them so nobody mistakes it for
		   meaning. */
		is_train = (VMU_Classify(ent->classname) == VMUCLS_TRAIN);

		/* engaged viper/ship (fresh spawns dormant): unhide it and
		   hand it the train use, or the k6 resume below parks a
		   ghost the player never sees while the run silently dies. */
		if (!is_train)
		{
			ent->svflags &= ~SVF_NOCLIENT;
			ent->use = train_use;
			SV_LinkEdict(ent);
		}

		/* resume where it was going: the target corner wins */
		ent->s.origin[0] = ox;
		ent->s.origin[1] = oy;
		ent->s.origin[2] = oz;
		VectorCopy(ent->s.origin, ent->s.old_origin);
		ent->target = cent->target;
		ent->target_ent = cent;
		MV(ent)->wait = cent->wait;
		MV(ent)->state = VMU_STATE_TOP;
		ent->activator = &g_edicts[1];
		SV_LinkEdict(ent);

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: train lump %d corner %d%s\n",
				idx, corner,
				(flags & 2) ? " stopped" :
				((flags & 1) ? " waiting" : " rolling"));
		}

		if (flags & 2)
		{
			if (is_train)
			{
				ent->spawnflags &= ~VMU_TRAIN_START_ON;
			}

			ent->think = NULL;
			ent->nextthink = 0.0f;
			ent->s.sound = 0;
		}
		else if (flags & 1)
		{
			if (is_train)
			{
				ent->spawnflags |= VMU_TRAIN_START_ON;
			}

			ent->think = train_next;
			ent->nextthink = level.time + wl;
			ent->s.sound = 0;
		}
		else
		{
			if (is_train)
			{
				ent->spawnflags |= VMU_TRAIN_START_ON;
			}
			if (!(ent->flags & FL_TEAMSLAVE))
			{
				if (MV(ent)->sound_start)
				{
					GAME_StartSound(ent,
						CHAN_NO_PHS_ADD + CHAN_VOICE,
						MV(ent)->sound_start, 1,
						ATTN_STATIC, 0);
				}

				ent->s.sound = MV(ent)->sound_middle;
			}

			VectorSubtract(cent->s.origin, ent->mins, dest);
			VectorCopy(ent->s.origin,
				MV(ent)->start_origin);
			VectorCopy(dest, MV(ent)->end_origin);
			Move_Calc(ent, dest, train_wait);
		}
	}

	/* --- k7: mid-travel movers (resume the leg) --- */
	for (i = 0; i < s.k7count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k7 +
			(size_t)i * MKVL_K7REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, dest;
		float ox, oy, oz;
		edict_t *ent;
		int is_rot, is_plat, is_button;

		if (base[0] != 7)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K7REC_SIZE, &isok);
		dest = (int)mkvl_get_u8(base, &q, MKVL_K7REC_SIZE, &isok);
		ox = mkvl_get_f32(base, &q, MKVL_K7REC_SIZE, &isok);
		oy = mkvl_get_f32(base, &q, MKVL_K7REC_SIZE, &isok);
		oz = mkvl_get_f32(base, &q, MKVL_K7REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0) || ((dest != 0) && (dest != 1)))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname || !MV(ent))
		{
			continue;
		}

		/* backtrack entries leave lifts at rest (fresh spawn
		   pose): the entry is authored expecting them there,
		   and resuming mid-shaft strands or teleports the
		   player (see the base1 t4 case) */
		if (world_only && VMU_IsLift(ent))
		{
			continue;
		}

		is_rot = (strcmp(ent->classname,
			"func_door_rotating") == 0);
		is_plat = (strncmp(ent->classname, "func_plat", 9) == 0);
		is_button = (strcmp(ent->classname, "func_button") == 0);

		if ((!is_rot && !is_plat && !is_button &&
			(strcmp(ent->classname, "func_door") != 0)) ||
			(ent->use == door_secret_use))
		{
			continue;
		}

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k7 lump %d %s dest %d pos %.0f %.0f %.0f\n",
				idx, ent->classname, dest, ox, oy, oz);
		}

		/* same boxes as the original trip: the door
		   pushes (KillBox); if the player is in the way, the
		   vanilla door_blocked resolves it (damage + reverse) */
		if (is_rot)
		{
			ent->s.angles[0] = ox;
			ent->s.angles[1] = oy;
			ent->s.angles[2] = oz;
			MV(ent)->state = dest ? VMU_STATE_UP : VMU_STATE_DOWN;

			if (!(ent->flags & FL_TEAMSLAVE))
			{
				ent->s.sound = MV(ent)->sound_middle;
			}

			AngleMove_Calc(ent,
				dest ? door_hit_top : door_hit_bottom);
		}
		else
		{
			ent->s.origin[0] = ox;
			ent->s.origin[1] = oy;
			ent->s.origin[2] = oz;
			VectorCopy(ent->s.origin, ent->s.old_origin);
			MV(ent)->state = dest ? VMU_STATE_UP : VMU_STATE_DOWN;

			if (!(ent->flags & FL_TEAMSLAVE))
			{
				ent->s.sound = MV(ent)->sound_middle;
			}

			if (is_plat)
			{
				Move_Calc(ent,
					dest ? MV(ent)->end_origin :
						MV(ent)->start_origin,
					dest ? plat_hit_bottom : plat_hit_top);
			}
			else if (is_button)
			{
				Move_Calc(ent,
					dest ? MV(ent)->end_origin :
						MV(ent)->start_origin,
					dest ? button_wait : button_done);
			}
			else
			{
				/* opening or closing: the portal stays
				   open until the end (door_hit_bottom
				   closes it on arrival) */
				door_use_areaportals(ent, true);
				Move_Calc(ent,
					dest ? MV(ent)->end_origin :
						MV(ent)->start_origin,
					dest ? door_hit_top : door_hit_bottom);
			}
		}

		KillBox(ent);
		SV_LinkEdict(ent);
	}

	/* --- B3: shut START_OPEN doors with no viable opener left
	   restore open. START_OPEN rests open (pos1 post-swap), so a
	   marked bit means the mask pass snapped it shut; with every
	   opener exhausted that is a dead end no load can leave
	   (city3 t145), whereas vanilla respawns it fresh-open.
	   Only START_OPEN: for every other door rest is the shut
	   pose, and a marked door was opened by the mask pass above.
	   Snapping those to rest closes them again for good when
	   their one-shot opener is spent (power2's reactor cylinder
	   *97: wait -1, opened by the spent t161 counter chain).
	   Secrets, lifts and shootables keep their own rules below. */
	for (i = 0; i < lumpcount; i++)
	{
		edict_t *ent;
		const char *cn;

		if (!(s.mask[i / 8] & (uint8_t)(1 << (i % 8))))
		{
			continue;
		}

		if (byspawn[i] < 0)
		{
			continue;
		}

		cn = VMU_SpawnClassName(i);

		if (!cn || ((strcmp(cn, "func_door") != 0) &&
			(strcmp(cn, "func_door_rotating") != 0)))
		{
			continue;
		}

		ent = &g_edicts[byspawn[i]];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (ent->use == door_secret_use)
		{
			continue;
		}

		/* func_water is renamed func_door by SP_func_water but has
		   no blocked callback: it is a liquid volume, not a passage
		   door. Its openers may be spent by design (crosslevel
		   targets, counters) and its moved pose is gameplay state
		   (power2 t175 acid raised after the waste3 flag); B3 must
		   not snap it back to rest, which drains/hides the acid. */
		if (!ent->blocked)
		{
			continue;
		}

		if (world_only && VMU_IsLift(ent))
		{
			continue;
		}

		if (!(ent->spawnflags & 1) || !ent->targetname ||
			!ent->targetname[0])
		{
			continue;
		}

		/* in-flight (relaunch scheduled): let the motion finish. */
		if (ent->think)
		{
			continue;
		}

		/* shootable: the player is the opener. */
		if (ent->health > 0)
		{
			continue;
		}

		if (VMU_DoorOpenerAlive(ent->targetname))
		{
			continue;
		}

		snap_rest(ent, i);

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: lump %d %s START_OPEN shut with no opener, restored open\n",
				i, ent->classname);
		}
	}

	/* --- k8: idx-only exceptions (revealed trigger-spawn items,
	   unpicked; killtarget-freed movers, removed) --- */
	for (i = 0; i < s.k8count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k8 +
			(size_t)i * MKVL_K8REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx;
		edict_t *ent;

		if (base[0] != 8)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K8REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if ((VMU_Classify(ent->classname) == VMUCLS_DOOR) ||
			(VMU_Classify(ent->classname) == VMUCLS_BUTTON) ||
			(VMU_Classify(ent->classname) == VMUCLS_LASER))
		{
			/* killtarget-freed mover/button/laser (the build
			   files absent ones here, never in the mask: the
			   bit means moved/pressed/toggled): keep it gone
			   instead of resurrecting it. */
			G_FreeEdict(ent);
			maskfreed++;
			continue;
		}

		if (VMU_Classify(ent->classname) != VMUCLS_ITEM)
		{
			continue;
		}

		/* mirror Use_Item (minus its activator bookkeeping):
		   visible + touchable again, one-shot spent so the
		   relay can't double-fire it. */
		ent->svflags &= ~SVF_NOCLIENT;
		ent->use = NULL;

		if (ent->spawnflags & ITEM_NO_TOUCH)
		{
			ent->solid = SOLID_BBOX;
			ent->touch = NULL;
		}
		else
		{
			ent->solid = SOLID_TRIGGER;
			ent->touch = Touch_Item;
		}

		SV_LinkEdict(ent);
	}

	/* --- k9: pending delayed uses (re-schedule the fire) --- */
	for (i = 0; i < s.k9count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k9 +
			(size_t)i * MKVL_K9REC_SIZE;
		mkvl_k9_t m;
		edict_t *delayed;

		mkvl_decode_k9(base, &m);

		if (!m.target[0])
		{
			continue;
		}

		delayed = G_Spawn();

		if (!delayed)
		{
			continue;
		}

		/* mirror G_UseTargets' DelayedUse: fire target (and
		   killtarget/message) after the remaining delay, with
		   the player as activator when one caused it. Without
		   this a save between press and fire swallows the
		   toggle (e.g. the mine4 laser relays at +1/+10s). */
		delayed->classname = "DelayedUse";
		delayed->think = Think_Delay;
		delayed->nextthink = level.time + m.waitleft;
		delayed->activator = m.actplayer ? &g_edicts[1] : NULL;
		delayed->message = m.message[0] ?
			G_CopyString(m.message) : NULL;
		delayed->target = G_CopyString(m.target);
		delayed->killtarget = m.killtarget[0] ?
			G_CopyString(m.killtarget) : NULL;

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k9 '%s' in %.1f\n",
				m.target, m.waitleft);
		}
	}

	/* --- k12: compact simple delayed uses (target + delay only:
	   security's laser relay loops) --- */
	for (i = 0; i < s.k12count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k12 +
			(size_t)i * MKVL_K12REC_SIZE;
		mkvl_k12_t m;
		edict_t *delayed;

		mkvl_decode_k12(base, &m);

		if (!m.target[0])
		{
			continue;
		}

		delayed = G_Spawn();

		if (!delayed)
		{
			continue;
		}

		delayed->classname = "DelayedUse";
		delayed->think = Think_Delay;
		delayed->nextthink = level.time + m.waitleft;
		delayed->activator = m.actplayer ? &g_edicts[1] : NULL;
		delayed->message = NULL;
		delayed->target = G_CopyString(m.target);
		delayed->killtarget = NULL;

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k12 '%s' in %.1f\n",
				m.target, m.waitleft);
		}
	}

	/* --- k13: active misc_viper_bomb (armed/in-flight) --- */
	for (i = 0; i < s.k13count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k13 +
			(size_t)i * MKVL_K13REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int act, idx, k;
		float org[3], vel[3], dir[3], phase;
		edict_t *ent;

		if (base[0] != 13)
		{
			continue;
		}

		act = (int)mkvl_get_u8(base, &q, MKVL_K13REC_SIZE, &isok);
		idx = (int)mkvl_get_u16(base, &q, MKVL_K13REC_SIZE, &isok);

		for (k = 0; k < 3; k++)
		{
			org[k] = mkvl_get_f32(base, &q, MKVL_K13REC_SIZE, &isok);
		}

		for (k = 0; k < 3; k++)
		{
			vel[k] = mkvl_get_f32(base, &q, MKVL_K13REC_SIZE, &isok);
		}

		for (k = 0; k < 3; k++)
		{
			dir[k] = mkvl_get_f32(base, &q, MKVL_K13REC_SIZE, &isok);
		}

		phase = mkvl_get_f32(base, &q, MKVL_K13REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname || !MV(ent) ||
			(strcmp(ent->classname, "misc_viper_bomb") != 0))
		{
			continue;
		}

		ent->solid = SOLID_BBOX;
		ent->svflags &= ~SVF_NOCLIENT;
		ent->s.effects |= EF_ROCKET;
		ent->use = NULL;
		ent->movetype = MOVETYPE_TOSS;
		ent->prethink = misc_viper_bomb_prethink;
		ent->touch = misc_viper_bomb_touch;
		ent->activator = act ? &g_edicts[1] : NULL;
		ent->s.origin[0] = org[0];
		ent->s.origin[1] = org[1];
		ent->s.origin[2] = org[2];
		VectorCopy(ent->s.origin, ent->s.old_origin);
		ent->velocity[0] = vel[0];
		ent->velocity[1] = vel[1];
		ent->velocity[2] = vel[2];
		MV(ent)->dir[0] = dir[0];
		MV(ent)->dir[1] = dir[1];
		MV(ent)->dir[2] = dir[2];
		ent->timestamp = level.time + phase;
		SV_LinkEdict(ent);

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k13 viper bomb lump %d pos %.0f %.0f %.0f\n",
				idx, org[0], org[1], org[2]);
		}
	}

	/* --- k14: func_clock state (countdown running/stopped) --- */
	for (i = 0; i < s.k14count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k14 +
			(size_t)i * MKVL_K14REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, flags, health;
		float wl;
		edict_t *ent;

		if (base[0] != 14)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K14REC_SIZE, &isok);
		flags = (int)mkvl_get_u8(base, &q, MKVL_K14REC_SIZE, &isok);
		health = (int)mkvl_get_u16(base, &q, MKVL_K14REC_SIZE, &isok);
		wl = mkvl_get_f32(base, &q, MKVL_K14REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "func_clock") != 0))
		{
			continue;
		}

		ent->health = health;
		ent->activator = (flags & 2) ? &g_edicts[1] : NULL;

		if (flags & 1)
		{
			ent->nextthink = level.time + wl;
		}
		else
		{
			ent->nextthink = 0.0f;
		}

		if (!(flags & 4))
		{
			ent->use = NULL;
		}

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k14 clock lump %d hp %d %s\n",
				idx, health, (flags & 1) ? "running" : "stopped");
		}
	}

	/* --- k15: target_character display frames --- */
	for (i = 0; i < s.k15count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k15 +
			(size_t)i * MKVL_K15REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, frame;
		edict_t *ent;

		if (base[0] != 15)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K15REC_SIZE, &isok);
		frame = (int)mkvl_get_u16(base, &q, MKVL_K15REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "target_character") != 0))
		{
			continue;
		}

		ent->s.frame = frame;
	}

	/* --- k16: func_killbox remaining count --- */
	for (i = 0; i < s.k16count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k16 +
			(size_t)i * MKVL_K16REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, cnt;
		edict_t *ent;

		if (base[0] != 16)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K16REC_SIZE, &isok);
		cnt = (int)(int16_t)mkvl_get_u16(base, &q,
			MKVL_K16REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "func_killbox") != 0))
		{
			continue;
		}

		ent->count = cnt;

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k16 killbox lump %d count %d\n",
				idx, cnt);
		}
	}

	/* --- k17: target_lightramp direction/state --- */
	for (i = 0; i < s.k17count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k17 +
			(size_t)i * MKVL_K17REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, k;
		float mv[3];
		edict_t *ent;

		if (base[0] != 17)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K17REC_SIZE, &isok);

		for (k = 0; k < 3; k++)
		{
			mv[k] = mkvl_get_f32(base, &q, MKVL_K17REC_SIZE, &isok);
		}

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "target_lightramp") != 0))
		{
			continue;
		}

		ent->movedir[0] = mv[0];
		ent->movedir[1] = mv[1];
		ent->movedir[2] = mv[2];
		ent->enemy = NULL;
		ent->timestamp = 0.0f;
		ent->nextthink = 0.0f;
	}

	/* --- k18: animated props (satellite/banner/easter) --- */
	for (i = 0; i < s.k18count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k18 +
			(size_t)i * MKVL_K18REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, flags, frame;
		float wl;
		edict_t *ent;

		if (base[0] != 18)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K18REC_SIZE, &isok);
		flags = (int)mkvl_get_u8(base, &q, MKVL_K18REC_SIZE, &isok);
		frame = (int)mkvl_get_u16(base, &q, MKVL_K18REC_SIZE, &isok);
		wl = mkvl_get_f32(base, &q, MKVL_K18REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if ((strcmp(ent->classname, "misc_satellite_dish") != 0) &&
			(strcmp(ent->classname, "misc_banner") != 0) &&
			(strcmp(ent->classname, "misc_eastertank") != 0) &&
			(strcmp(ent->classname, "misc_easterchick") != 0) &&
			(strcmp(ent->classname, "misc_easterchick2") != 0))
		{
			continue;
		}

		ent->s.frame = frame;

		if (flags & 1)
		{
			ent->nextthink = level.time + wl;

			if (strcmp(ent->classname, "misc_satellite_dish") == 0)
			{
				ent->think = misc_satellite_dish_think;
			}
			else if (strcmp(ent->classname, "misc_banner") == 0)
			{
				ent->think = misc_banner_think;
			}
			else if (strcmp(ent->classname, "misc_eastertank") == 0)
			{
				ent->think = misc_eastertank_think;
			}
			else if (strcmp(ent->classname, "misc_easterchick") == 0)
			{
				ent->think = misc_easterchick_think;
			}
			else if (strcmp(ent->classname, "misc_easterchick2") == 0)
			{
				ent->think = misc_easterchick2_think;
			}
		}
		else
		{
			ent->nextthink = 0.0f;
			ent->think = NULL;
		}
	}

	/* --- k19: monster_commander_body (drop/fall/anim) --- */
	for (i = 0; i < s.k19count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k19 +
			(size_t)i * MKVL_K19REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, flags, frame, k;
		float org[3], vel[3], wl;
		edict_t *ent;

		if (base[0] != 19)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K19REC_SIZE, &isok);
		flags = (int)mkvl_get_u8(base, &q, MKVL_K19REC_SIZE, &isok);
		frame = (int)mkvl_get_u16(base, &q, MKVL_K19REC_SIZE, &isok);

		for (k = 0; k < 3; k++)
		{
			org[k] = mkvl_get_f32(base, &q, MKVL_K19REC_SIZE, &isok);
		}

		for (k = 0; k < 3; k++)
		{
			vel[k] = mkvl_get_f32(base, &q, MKVL_K19REC_SIZE, &isok);
		}

		wl = mkvl_get_f32(base, &q, MKVL_K19REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "monster_commander_body") != 0))
		{
			continue;
		}

		ent->s.frame = frame;
		ent->s.origin[0] = org[0];
		ent->s.origin[1] = org[1];
		ent->s.origin[2] = org[2];
		VectorCopy(ent->s.origin, ent->s.old_origin);
		ent->velocity[0] = vel[0];
		ent->velocity[1] = vel[1];
		ent->velocity[2] = vel[2];
		ent->movetype = (flags & 4) ? MOVETYPE_TOSS : MOVETYPE_NONE;
		ent->groundentity = NULL;

		if (flags & 1)
		{
			ent->think = commander_body_drop;
			ent->nextthink = level.time + wl;
		}
		else if (flags & 2)
		{
			ent->think = commander_body_think;
			ent->nextthink = level.time + wl;
		}
		else
		{
			ent->think = NULL;
			ent->nextthink = 0.0f;
		}

		SV_LinkEdict(ent);
	}

	/* --- k20: pending delayed target_explosion --- */
	for (i = 0; i < s.k20count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k20 +
			(size_t)i * MKVL_K20REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, act;
		float wl;
		edict_t *ent;

		if (base[0] != 20)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K20REC_SIZE, &isok);
		act = (int)mkvl_get_u8(base, &q, MKVL_K20REC_SIZE, &isok);
		wl = mkvl_get_f32(base, &q, MKVL_K20REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "target_explosion") != 0))
		{
			continue;
		}

		ent->activator = act ? &g_edicts[1] : ent;
		ent->think = target_explosion_explode;
		ent->nextthink = level.time + wl;
	}

	/* --- k21: active target_earthquake --- */
	for (i = 0; i < s.k21count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k21 +
			(size_t)i * MKVL_K21REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, act;
		float wl, ml;
		edict_t *ent;

		if (base[0] != 21)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K21REC_SIZE, &isok);
		act = (int)mkvl_get_u8(base, &q, MKVL_K21REC_SIZE, &isok);
		wl = mkvl_get_f32(base, &q, MKVL_K21REC_SIZE, &isok);
		ml = mkvl_get_f32(base, &q, MKVL_K21REC_SIZE, &isok);

		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname ||
			(strcmp(ent->classname, "target_earthquake") != 0))
		{
			continue;
		}

		ent->activator = act ? &g_edicts[1] : ent;
		target_earthquake_restore(ent, wl, ml);
	}

	/* --- k10: toggles (explicit on/off state) --- */
	for (i = 0; i < s.k10count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k10 +
			(size_t)i * MKVL_K10REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx, on;
		edict_t *ent;

		if (base[0] != 10)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K10REC_SIZE, &isok);
		on = (int)mkvl_get_u8(base, &q, MKVL_K10REC_SIZE, &isok);

		/* Toggles carry 0/1; counters carry the absolute remaining
		   count (any u8). The branch below dispatches on classname,
		   so no cross-talk is possible. */
		if (!isok || (idx < 0) || (idx >= lumpcount) ||
			(byspawn[idx] < 0))
		{
			continue;
		}

		ent = &g_edicts[byspawn[idx]];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (strcmp(ent->classname, "func_timer") == 0)
		{
			/* explicit state, no toggle: a toggle would fire
			   the targets immediately when turning on (the
			   func_timer_use path runs think at once with no
			   delay). On restores the period wait, off parks. */
			if (on)
			{
				float w = ent->wait > 0.0f ? ent->wait : 1.0f;

				ent->think = func_timer_think;
				ent->nextthink = level.time + w;
				ent->activator = &g_edicts[1];
			}
			else
			{
				ent->nextthink = 0.0f;
			}

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: k10 timer lump %d %s\n",
					idx, on ? "running" : "stopped");
			}
		}
		else if (strcmp(ent->classname, "target_speaker") == 0)
		{
			ent->s.sound = on ? ent->noise_index : 0;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: k10 speaker lump %d %s\n",
					idx, on ? "on" : "off");
			}
		}
		else if (strcmp(ent->classname, "trigger_hurt") == 0)
		{
			/* explicit on/off (fresh always spawns the spawn
			   state): set solid + relink. Enabling also runs
			   one immediate damage pass like hurt_use does,
			   for whoever stands inside at load. */
			if (on)
			{
				int n, num;
				edict_t *touch[MAX_EDICTS], *hurtme;

				ent->solid = SOLID_TRIGGER;
				num = SV_AreaEdicts(ent->absmin, ent->absmax,
					touch, MAX_EDICTS, AREA_SOLID);

				for (n = 0; n < num; n++)
				{
					hurtme = touch[n];
					hurt_touch(ent, hurtme, NULL, NULL);
				}
			}
			else
			{
				ent->solid = SOLID_NOT;
			}

			SV_LinkEdict(ent);

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: k10 hurt lump %d %s\n",
					idx, on ? "on" : "off");
			}
		}
		else if ((strcmp(ent->classname, "trigger_multiple") == 0) ||
			(strcmp(ent->classname, "trigger_once") == 0))
		{
			/* armed at save (dormant at spawn): re-arm the
			   touch field (fresh spawns dormant with the
			   armer already spent, e.g. bunk1 t165
			   elevator, city2 *87 bigredoor). Idempotent:
			   touching it again just re-fires its targets. */
			ent->solid = SOLID_TRIGGER;
			ent->use = Use_Multi;
			SV_LinkEdict(ent);

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: k10 %s lump %d armed\n",
					ent->classname, idx);
			}
		}
		else if (strcmp(ent->classname, "trigger_counter") == 0)
		{
			/* absolute remaining count (fresh always respawns
			   at the map default). Without it a save between
			   the first and the last input resets the counter
			   and the sequence can never complete. */
			ent->count = on;

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: k10 counter lump %d left %d\n",
					idx, on);
			}
		}
		else if (strcmp(ent->classname, "light") == 0)
		{
			/* state = live START_OFF bit; the style string is
			   restored later by k11. Without this the next
			   light_use toggle after load is inverted. */
			if (on)
			{
				ent->spawnflags |= 1;
			}
			else
			{
				ent->spawnflags &= ~1;
			}

			if (VMU_Debug())
			{
				Com_Printf("VMU dbg apply: k10 light lump %d off %d\n",
					idx, on);
			}
		}
	}

	/* --- k11: light styles (exact strings) --- */
	for (i = 0; i < s.k11count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k11 +
			(size_t)i * MKVL_K11REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int style, slen;
		char text[MKVL_K11_TEXT];

		if (base[0] != 11)
		{
			continue;
		}

		style = (int)mkvl_get_u8(base, &q, MKVL_K11REC_SIZE, &isok);
		slen = (int)mkvl_get_u8(base, &q, MKVL_K11REC_SIZE, &isok);

		if (!isok || (slen < 0) || (slen >= MKVL_K11_TEXT) ||
			(q + (size_t)slen > MKVL_K11REC_SIZE))
		{
			continue;
		}

		memcpy(text, base + q, (size_t)slen);
		text[slen] = 0;

		/* mid-flight ramps arrive here already completed
		   (the build records the END char): set and park, no
		   resume needed. Re-mark the dirty set: without it the
		   style looks clean and the next save drops it. */
		GAME_Configstring(CS_LIGHTS + style, text);
		VMU_MarkLightstyle(style);

		if (VMU_Debug())
		{
			Com_Printf("VMU dbg apply: k11 style %d '%s'\n",
				style, text);
		}
	}

	/* --- player: exact or entry --- */
	player_pent = &g_edicts[1];

	if (world_only)
	{
		/* Backtrack re-entry: vanilla transition placement
		   at the entry spot (game.spawnpoint from the
		   map$spot). The shell short-circuits
		   ClientBegin->PutClientInServer (body already
		   inuse), so without this the player stays at the
		   shell origin (map origin) instead of the entry. */
		PutClientInServer(player_pent);
		VMU_ResolvePlayerEmbedding(player_pent);
		goto done;
	}

	if (s.pflags & MKVL_PFLAG_EXACT)
	{
		player_pent->s.origin[0] = s.porigin[0];
		player_pent->s.origin[1] = s.porigin[1];
		player_pent->s.origin[2] = s.porigin[2];
		VectorCopy(player_pent->s.origin, player_pent->s.old_origin);
		player_pent->s.angles[PITCH] = 0.0f;
		player_pent->s.angles[YAW] = s.yaw;
		player_pent->s.angles[ROLL] = 0.0f;
		VectorCopy(player_pent->s.angles, player_pent->client->ps.viewangles);
		VectorCopy(player_pent->s.angles, player_pent->client->v_angle);
		player_pent->client->v_angle[PITCH] = s.pitch;
		player_pent->client->ps.viewangles[PITCH] = s.pitch;
		player_pent->client->ps.pmove.origin[0] = (short)(s.porigin[0] * 8.0f);
		player_pent->client->ps.pmove.origin[1] = (short)(s.porigin[1] * 8.0f);
		player_pent->client->ps.pmove.origin[2] = (short)(s.porigin[2] * 8.0f);

		for (i = 0; i < 3; i++)
		{
			player_pent->client->ps.pmove.delta_angles[i] =
				ANGLE2SHORT(player_pent->client->ps.viewangles[i]);
		}
	}
	else
	{
		vec3_t spawn_origin, spawn_angles;

		SelectSpawnPoint(player_pent, spawn_origin, spawn_angles);
		VectorCopy(spawn_origin, player_pent->s.origin);
		player_pent->s.origin[2] += 1.0f;
		VectorCopy(player_pent->s.origin, player_pent->s.old_origin);
		player_pent->s.angles[PITCH] = 0.0f;
		player_pent->s.angles[YAW] = spawn_angles[YAW];
		player_pent->s.angles[ROLL] = 0.0f;
		VectorCopy(player_pent->s.angles, player_pent->client->ps.viewangles);
		VectorCopy(player_pent->s.angles, player_pent->client->v_angle);
		player_pent->client->ps.pmove.origin[0] =
			(short)(player_pent->s.origin[0] * 8.0f);
		player_pent->client->ps.pmove.origin[1] =
			(short)(player_pent->s.origin[1] * 8.0f);
		player_pent->client->ps.pmove.origin[2] =
			(short)(player_pent->s.origin[2] * 8.0f);

		for (i = 0; i < 3; i++)
		{
			player_pent->client->ps.pmove.delta_angles[i] =
				ANGLE2SHORT(player_pent->client->ps.viewangles[i]);
		}
	}

	if (s.pflags & MKVL_PFLAG_NOCLIP)
	{
		/* testing: keep flying through walls; KillBox
		   would telefrag the player out of geometry */
		player_pent->movetype = MOVETYPE_NOCLIP;
	}
	else if (!KillBox(player_pent))
	{
		Com_DPrintf("%s: spawn spot blocked\n", __func__);
	}

	SV_LinkEdict(player_pent);

	VMU_ResolvePlayerEmbedding(player_pent);

	player_pent->client->newweapon = player_pent->client->pers.weapon;
	ChangeWeapon(player_pent);

	if (s.pflags & MKVL_PFLAG_DUCKED)
	{
		player_pent->client->ps.pmove.pm_flags |= PMF_DUCKED;
	}

done:
	Com_Printf("VMU: applied %s (mons %d culled %d mask %d k2 %d k5 %d k6 %d k7 %d k10 %d k11 %d).\n",
		world_only ? "world-only" : "full", s.moncount, culled,
		maskfreed, s.k2count, s.k5count, s.k6count, s.k7count,
		s.k10count, s.k11count);
	Com_DPrintf("%s: applied world_only=%d org=(%.0f %.0f %.0f)\n",
		__func__, world_only, g_edicts[1].s.origin[0],
		g_edicts[1].s.origin[1], g_edicts[1].s.origin[2]);

	return true;

applyfail:
	if (err && errlen && !err[0])
	{
		Q_strlcpy(err, "payload truncated", errlen);
	}

	return false;
}
