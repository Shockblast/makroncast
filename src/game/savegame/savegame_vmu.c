/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: tracking edict <-> lump + dispatch.
 *
 * The mapping is built during SpawnEntities (parse order = lump
 * index). Arrays are STATIC sized by VMU_MAX_LUMP (upper bound of
 * entities in a lump; power2, the worst map, has 1658): tracking
 * lives and dies with the level, with zero heap traffic on the hot
 * spawn path. Out-of-range indices are ignored with a warning
 * (graceful, never crash).
 *
 * In-game frees invalidate nothing: build only reads live edicts.
 * In-game spawns (projectiles, spawner monsters) are born lump-less
 * via the G_Spawn hook.
 */

#include "savegame_vmu.h"

extern void target_lightramp_use(edict_t *self, edict_t *other, edict_t *activator);
extern void target_lightramp_think(edict_t *self);
extern void light_use(edict_t *self, edict_t *other, edict_t *activator);

/* Bound: worst lump size plus margin. */
#define VMU_MAX_LUMP 2048

static uint16_t vmu_spawn_idx[VMU_MAX_LUMP];
static const char *vmu_spawn_class[VMU_MAX_LUMP];
static uint8_t vmu_spawn_flags[VMU_MAX_LUMP];
static uint16_t vmu_spawn_hp[VMU_MAX_LUMP];
/* Trigger-spawns woken live, per lump (set on the wake think, cleared
   per map): lets the build tell a consumed spawn (gibbed after waking:
   mask it gone) from a never-engaged one (fresh waits dormant). */
static uint8_t vmu_spawn_woke[(VMU_MAX_LUMP + 7) / 8];
static int vmu_ready = 0;
static int vmu_lump_count = 0;

/* Light styles rewritten since spawn (256-bit set, 0-255). Only the
   two runtime writers mark here (target_lightramp_think, light_use);
   spawn writes (worldspawn presets, SP_light defaults) run after the
   clear in VMU_SpawnBegin and never mark. */
static uint8_t vmu_style_dirty[32];

void
VMU_MarkLightstyle(int style)
{
	if ((style < 0) || (style > 255))
	{
		return;
	}

	vmu_style_dirty[style >> 3] |= (uint8_t)(1 << (style & 7));
}

int
VMU_LightstyleDirtyNext(int from)
{
	int s;

	for (s = (from < 0) ? 0 : from; s < 256; s++)
	{
		if (vmu_style_dirty[s >> 3] & (uint8_t)(1 << (s & 7)))
		{
			return s;
		}
	}

	return -1;
}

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
		strcmp(classname, "trigger_counter") == 0 ||
		strcmp(classname, "trigger_key") == 0 ||
		strcmp(classname, "target_crosslevel_target") == 0 ||
		strcmp(classname, "target_crosslevel_trigger") == 0 ||
		strcmp(classname, "target_secret") == 0 ||
		/* boss1's fake Makron: decorative prop whose Use_Boss3
		   frees it on trigger; health is 0, so it must stay out
		   of the monster path (see VMU_IsMonsterClass). Present
		   = no record (fresh copy stays); absent = freed. */
		strcmp(classname, "monster_boss3_stand") == 0)
	{
		/* one-shot (fired = gone): secrets free themselves
		   on fire (use_target_secret), so missing counts
		   as fired; without the bit every load resurrects
		   the secret live and it can double-count (waste3
		   t117 reached 5/4). */
		return VMUCLS_TRIG1;
	}

	/* decorative bodies: deadsoldiers (gibbed, never freed by
	   their die) and map-placed gibs (shot away via gib_die) */
	if (strcmp(classname, "misc_deadsoldier") == 0 ||
		strcmp(classname, "misc_gib_arm") == 0 ||
		strcmp(classname, "misc_gib_leg") == 0 ||
		strcmp(classname, "misc_gib_head") == 0)
	{
		return VMUCLS_BODY;
	}

	if (strcmp(classname, "target_laser") == 0)
	{
		return VMUCLS_LASER;
	}

	if (strcmp(classname, "func_areaportal") == 0)
	{
		/* stateful window (Use_Areaportal toggles count):
		   door-driven ones never touch count (doors set
		   server state directly), so only relay/explosive
		   toggled ones mark. */
		return VMUCLS_PORTAL;
	}

	/* buttons: pressed state is spent (wait -1 never comes back
	   on its own, so a fresh copy would wrongly re-arm it) */
	if (strcmp(classname, "func_button") == 0)
	{
		return VMUCLS_BUTTON;
	}

	if (strcmp(classname, "trigger_multiple") == 0)
	{
		/* repeatable relays: TRIGGERED ones start dormant
		   (solid NOT, use = trigger_enable); armed ones
		   need the bit or the next load disarms them with
		   the armer already spent (bunk1 t165 elevator). */
		return VMUCLS_TRIG;
	}

	if (strcmp(classname, "func_object") == 0)
	{
		/* falling rock (e.g. the mine4 crusher): origin
		   rides in k6 (corner 0xFFFF, flags bit2); missing
		   means killtarget-freed (free the fresh copy). */
		return VMUCLS_OBJECT;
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
	if (!classname)
	{
		return false;
	}

	/* Decorative prop, not an AI monster: SP_monster_commander_body
	   leaves health and gib_health at 0 (lab), so the monster build
	   rule (health <= gib_health) would mark it gibbed and the apply
	   would free the fresh copy on every load. Keep its mkvl type id
	   stable for old payloads, but never save/cull it as a monster;
	   old mask bits/records for it then become harmless on load. */
	if (strcmp(classname, "monster_commander_body") == 0)
	{
		return false;
	}

	/* Decorative prop, not an AI monster: boss1's fake Makron has
	   health/gib_health 0 and just cycles frames until Use_Boss3
	   frees it. As a monster the build would mark it gibbed and
	   the apply would free the fresh copy on every load (it must
	   stay until its trigger fires). Treated as TRIG1 instead. */
	if (strcmp(classname, "monster_boss3_stand") == 0)
	{
		return false;
	}

	return (qboolean)(mkvl_monster_id(classname) >= 0);
}

qboolean
VMU_IsExplodingBoss(const char *classname)
{
	if (!classname)
	{
		return false;
	}

	return (qboolean)((strcmp(classname, "monster_supertank") == 0) ||
		(strcmp(classname, "monster_boss2") == 0) ||
		(strcmp(classname, "monster_jorg") == 0));
}

/* Elevator or not: func_plat* always, plus func_door with a
   dominant vertical travel (like the t4 lift). Stay-open gates
   (wait -1, e.g. the base3 key door) are NOT lifts: they never
   auto-return, so a backtrack entry must keep them open instead
   of resetting them shut (progress would be lost with no way
   back). Used on backtrack loads so lifts reset instead of
   resuming mid-shaft. */
qboolean
VMU_IsLift(const edict_t *ent)
{
	vec3_t d;
	float dx, dy, dz;

	if (!ent || !ent->move_data)
	{
		return false;
	}

	if (ent->wait == -1)
	{
		return false;
	}

	/* func_water is renamed func_door by SP_func_water but has no
	   blocked callback: it is a liquid volume, not a lift (base3
	   t22, fact2 t275, fact3 t7/t8 carry wait != -1 and must keep
	   their moved state on backtrack instead of resetting). */
	if (!ent->blocked)
	{
		return false;
	}

	if (strncmp(ent->classname, "func_plat", 9) == 0)
	{
		return true;
	}

	if (strcmp(ent->classname, "func_door") != 0)
	{
		return false;
	}

	VectorSubtract(MV(ent)->end_origin, MV(ent)->start_origin, d);
	dx = d[0] * d[0];
	dy = d[1] * d[1];
	dz = d[2] * d[2];

	return (qboolean)((dz > dx) && (dz > dy));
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
		vmu_spawn_hp[i] = 0;
	}

	Mem_Zero(vmu_style_dirty, sizeof(vmu_style_dirty));
	Mem_Zero(vmu_spawn_woke, sizeof(vmu_spawn_woke));
	vmu_lump_count = 0;
	vmu_ready = 1;

	/* always exists (the dev menu toggles it without writing) */
	Cvar_Get("vmu_debug", "0", 0);
}

qboolean
VMU_Debug(void)
{
	return (qboolean)(Cvar_VariableValue("vmu_debug") != 0);
}

void
VMU_MarkWoken(int lumpidx)
{
	if ((lumpidx < 0) || (lumpidx >= VMU_MAX_LUMP))
	{
		return;
	}

	vmu_spawn_woke[lumpidx >> 3] |= (uint8_t)(1 << (lumpidx & 7));
}

int
VMU_WasWoken(int lumpidx)
{
	if ((lumpidx < 0) || (lumpidx >= VMU_MAX_LUMP))
	{
		return 0;
	}

	return (vmu_spawn_woke[lumpidx >> 3] & (uint8_t)(1 << (lumpidx & 7))) ? 1 : 0;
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
	const gitem_t *w;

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

	Com_Printf("VMU impl v%d: lump %d live %d monsters %d items %d\n",
		VMU_IMPL_VERSION, vmu_lump_count, live, mons, items);
	Com_Printf("VMU: pers hp %d/%d weapon %d skill %d serverflags %02x autosaved %d\n",
		game.clients[0].pers.health, game.clients[0].pers.max_health,
		game.clients[0].pers.weapon ?
			(int)ITEM_INDEX(game.clients[0].pers.weapon) : 0,
		(int)Cvar_VariableValue("skill"), game.serverflags & 0xFF,
		game.autosaved ? 1 : 0);
	Com_Printf("VMU: level secrets %d/%d goals %d/%d kills %d/%d\n",
		level.found_secrets, level.total_secrets,
		level.found_goals, level.total_goals,
		level.killed_monsters, level.total_monsters);

	/* gun-identity check: which view model the server thinks
	   the gun is (client guninfo must show the same index). */
	w = game.clients[0].pers.weapon;

	Com_Printf("VMU: gunitem %s view %s idx %d (ps.gunindex %d)\n",
		w ? w->classname : "(none)",
		(w && w->view_model) ? w->view_model : "(none)",
		(w && w->view_model) ? SV_ModelIndex(w->view_model) : -1,
		game.clients[0].ps.gunindex);
}

/* Audit: what would a save right now LOSE? Builds the real payload
   and cross-checks it against the live world: absent lumps with no
   mask bit (would resurrect), toggled timers/speakers with no k10
   record, engaged trains / fired objects with no k6 record, and
   scheduled NONE-class edicts (transients the format ignores).
   Covered-by-design cases stay silent: monsters (culled via kept),
   never-engaged trigger-spawns (fresh matches), both covered in
   SPEC §3. Run it after playing each map: `vmu_audit`. */
int
G_VMU_Audit(void)
{
	static uint8_t abuf[MKVL_MAX_PAYLOAD];
	static int16_t aseen[VMU_MAX_LUMP];
	static uint8_t k6have[(VMU_MAX_LUMP + 7) / 8];
	static uint8_t k8have[(VMU_MAX_LUMP + 7) / 8];
	static uint8_t k10have[(VMU_MAX_LUMP + 7) / 8];
	static uint8_t k11have[32];
	mkvl_save_t s;
	size_t len;
	int i, e, lumpcount, maskbits, dirty;
	int shown;

	if (!vmu_ready)
	{
		Com_Printf("VMU audit: no spawn tracking.\n");
		return -1;
	}

	if (!G_VMU_CanBuild())
	{
		Com_Printf("VMU audit: no live player, nothing to audit.\n");
		return -1;
	}

	lumpcount = vmu_lump_count;

	if ((lumpcount <= 0) || (lumpcount > VMU_MAX_LUMP))
	{
		Com_Printf("VMU audit: bad lump count.\n");
		return -1;
	}

	for (i = 0; i < VMU_MAX_LUMP; i++)
	{
		aseen[i] = -1;
	}

	for (e = 1; e < num_edicts; e++)
	{
		int sidx = VMU_SpawnIndex(e);

		if ((sidx >= 0) && (sidx < lumpcount) && g_edicts[e].inuse)
		{
			aseen[sidx] = (int16_t)e;
		}
	}

	Mem_Zero(&s, sizeof(s));
	len = G_BuildVMUSave(abuf, sizeof(abuf));

	if (!len)
	{
		Com_Printf("VMU audit: build failed (payload full or table overflow?).\n");
		return -1;
	}

	if (mkvl_parse(abuf, len, &s) != 0)
	{
		Com_Printf("VMU audit: self-parse failed.\n");
		return -1;
	}

	maskbits = 0;

	for (i = 0; i < lumpcount; i++)
	{
		if (s.mask[i >> 3] & (uint8_t)(1 << (i & 7)))
		{
			maskbits++;
		}
	}

	Mem_Zero(k6have, sizeof(k6have));
	Mem_Zero(k8have, sizeof(k8have));
	Mem_Zero(k10have, sizeof(k10have));
	Mem_Zero(k11have, sizeof(k11have));

	for (i = 0; i < s.k6count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k6 +
			(size_t)i * MKVL_K6REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx;

		if (base[0] != 6)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K6REC_SIZE, &isok);
		mkvl_get_u8(base, &q, MKVL_K6REC_SIZE, &isok);

		if (isok && (idx >= 0) && (idx < lumpcount))
		{
			k6have[idx >> 3] |= (uint8_t)(1 << (idx & 7));
		}
	}

	for (i = 0; i < s.k8count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k8 +
			(size_t)i * MKVL_K8REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx;

		if (base[0] != 8)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K8REC_SIZE, &isok);

		if (isok && (idx >= 0) && (idx < lumpcount))
		{
			k8have[idx >> 3] |= (uint8_t)(1 << (idx & 7));
		}
	}

	for (i = 0; i < s.k10count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k10 +
			(size_t)i * MKVL_K10REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int idx;

		if (base[0] != 10)
		{
			continue;
		}

		idx = (int)mkvl_get_u16(base, &q, MKVL_K10REC_SIZE, &isok);
		mkvl_get_u8(base, &q, MKVL_K10REC_SIZE, &isok);

		if (isok && (idx >= 0) && (idx < lumpcount))
		{
			k10have[idx >> 3] |= (uint8_t)(1 << (idx & 7));
		}
	}

	for (i = 0; i < s.k11count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k11 +
			(size_t)i * MKVL_K11REC_SIZE;
		size_t q = 1;
		int isok = 1;
		int style;

		if (base[0] != 11)
		{
			continue;
		}

		style = (int)mkvl_get_u8(base, &q, MKVL_K11REC_SIZE, &isok);
		mkvl_get_u8(base, &q, MKVL_K11REC_SIZE, &isok);

		if (isok && (style >= 0) && (style < 256))
		{
			k11have[style >> 3] |= (uint8_t)(1 << (style & 7));
		}
	}

	Com_Printf("VMU audit %s: lump %d payload %d B (mons %d mask %d k2 %d k5 %d k6 %d k7 %d k8 %d k9 %d k10 %d k11 %d)\n",
		level.mapname, lumpcount, (int)len, s.moncount, maskbits,
		s.k2count, s.k5count, s.k6count, s.k7count, s.k8count,
		s.k9count, s.k10count, s.k11count);

	dirty = 0;

	/* A. absent lumps with no mask bit: fresh would resurrect them.
	   Monsters ride the kept-cull, never the mask; never-engaged
	   trigger-spawn walls/items match fresh as-is (SPEC §3).
	   Lump 0 is the worldspawn (no edict by construction). */
	for (i = 1; i < lumpcount; i++)
	{
		const char *cn = vmu_spawn_class[i];
		int sflags;

		if ((aseen[i] >= 0) || !cn)
		{
			continue;
		}

		if (s.mask[i >> 3] & (uint8_t)(1 << (i & 7)))
		{
			continue;
		}

		if (VMU_IsMonsterClass(cn))
		{
			continue;
		}

		sflags = vmu_spawn_flags[i];

		if (((strcmp(cn, "func_wall") == 0) ||
			(strcmp(cn, "func_explosive") == 0)) &&
			(sflags & 1) && !(sflags & 4))
		{
			continue;
		}

		if (VMU_Classify(cn) == VMUCLS_ITEM)
		{
			continue;
		}

		/* point targets freed by design before gameplay starts:
		   info_null frees itself in SP, info_notnull is consumed
		   by turret_breach_finish_init a frame later (it computes
		   the muzzle offset from it, then frees it). Fresh matches
		   (settle re-frees it before apply), so no bit needed. */
		if ((strcmp(cn, "info_null") == 0) ||
			(strcmp(cn, "info_notnull") == 0))
		{
			continue;
		}

		/* spawn spots for other modes (freed at spawn when the
		   mode is off: deathmatch spots without deathmatch, coop
		   spots without coop). Fresh spawns free them too. */
		if (((strcmp(cn, "info_player_deathmatch") == 0) &&
			!deathmatch->value) ||
			((strcmp(cn, "info_player_coop") == 0) &&
			!coop->value))
		{
			continue;
		}

		/* killtarget-freed mover/button/laser without a k8
		   record (the build files absent ones in k8, never in
		   the mask: its bit means moved/pressed/toggled). */
		if ((VMU_Classify(cn) == VMUCLS_DOOR) ||
			(VMU_Classify(cn) == VMUCLS_BUTTON) ||
			(VMU_Classify(cn) == VMUCLS_LASER))
		{
			if (!(k8have[i >> 3] & (uint8_t)(1 << (i & 7))))
			{
				Com_Printf("VMU audit UNSAVED-GONE lump %d %s (will resurrect)\n",
					i, cn);
				dirty++;
			}

			continue;
		}

		Com_Printf("VMU audit UNSAVED-GONE lump %d %s (will resurrect)\n",
			i, cn);
		dirty++;
	}

	/* B. toggled timers/speakers with no k10 record. */
	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];
		int sidx;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || (sidx >= lumpcount))
		{
			continue;
		}

		if (strcmp(ent->classname, "func_timer") == 0)
		{
			int running = (ent->nextthink != 0) ? 1 : 0;
			int spawn_on = (vmu_spawn_flags[sidx] & 1) ? 1 : 0;

			if (((running ? 1 : 0) != (spawn_on ? 1 : 0)) &&
				!(k10have[sidx >> 3] & (uint8_t)(1 << (sidx & 7))))
			{
				Com_Printf("VMU audit UNSAVED-TOGGLE lump %d func_timer %s\n",
					sidx, running ? "running" : "stopped");
				dirty++;
			}
		}
		else if (strcmp(ent->classname, "target_speaker") == 0)
		{
			if (vmu_spawn_flags[sidx] & 3)
			{
				int sounding = (ent->s.sound != 0) ? 1 : 0;
				int spawn_on =
					(vmu_spawn_flags[sidx] & 1) ? 1 : 0;

				if (((sounding ? 1 : 0) != (spawn_on ? 1 : 0)) &&
					!(k10have[sidx >> 3] &
					(uint8_t)(1 << (sidx & 7))))
				{
					Com_Printf("VMU audit UNSAVED-TOGGLE lump %d target_speaker %s\n",
						sidx, sounding ? "on" : "off");
					dirty++;
				}
			}
		}
		else if (strcmp(ent->classname, "trigger_multiple") == 0)
		{
			if ((vmu_spawn_flags[sidx] & 4) &&
				(ent->solid == SOLID_TRIGGER) &&
				!(k10have[sidx >> 3] &
				(uint8_t)(1 << (sidx & 7))))
			{
				Com_Printf("VMU audit UNSAVED-TOGGLE lump %d trigger_multiple armed\n",
					sidx);
				dirty++;
			}
		}
		else if (strcmp(ent->classname, "trigger_hurt") == 0)
		{
			if (vmu_spawn_flags[sidx] & 2)
			{
				int live_on = (ent->solid == SOLID_TRIGGER) ? 1 : 0;
				int spawn_on = (vmu_spawn_flags[sidx] & 1) ? 0 : 1;

				if (((live_on ? 1 : 0) != (spawn_on ? 1 : 0)) &&
					!(k10have[sidx >> 3] &
					(uint8_t)(1 << (sidx & 7))))
				{
					Com_Printf("VMU audit UNSAVED-TOGGLE lump %d trigger_hurt %s\n",
						sidx, live_on ? "on" : "off");
					dirty++;
				}
			}
		}
		else if (strcmp(ent->classname, "light") == 0)
		{
			int live_off = (ent->spawnflags & 1) ? 1 : 0;
			int spawn_off = (vmu_spawn_flags[sidx] & 1) ? 1 : 0;

			if ((live_off != spawn_off) &&
				!(k10have[sidx >> 3] &
				(uint8_t)(1 << (sidx & 7))))
			{
				Com_Printf("VMU audit UNSAVED-TOGGLE lump %d light off %d\n",
					sidx, live_off);
				dirty++;
			}
		}
	}

	/* C. scheduled NONE-class edicts (transients the format skips:
	   earthquake shakes, etc.). Timers live in B; DelayedUse has
	   no lump (k9 covers it); mid-flight lightramps are covered
	   too (k11 carries the END char). Informational. */
	shown = 0;

	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];
		int sidx;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || (sidx >= lumpcount))
		{
			continue;
		}

		if ((ent->nextthink == 0) ||
			(VMU_Classify(ent->classname) != VMUCLS_NONE) ||
			(strcmp(ent->classname, "func_timer") == 0) ||
			(strcmp(ent->classname, "func_clock") == 0) ||
			(strcmp(ent->classname, "target_lightramp") == 0) ||
			(strcmp(ent->classname, "target_explosion") == 0) ||
			(strcmp(ent->classname, "target_earthquake") == 0) ||
			(strcmp(ent->classname, "misc_satellite_dish") == 0) ||
			(strcmp(ent->classname, "misc_banner") == 0) ||
			(strcmp(ent->classname, "misc_eastertank") == 0) ||
			(strcmp(ent->classname, "misc_easterchick") == 0) ||
			(strcmp(ent->classname, "misc_easterchick2") == 0) ||
			(strcmp(ent->classname, "monster_commander_body") == 0) ||
			(((strcmp(ent->classname, "misc_viper") == 0) ||
			(strcmp(ent->classname, "misc_strogg_ship") == 0)) &&
			(k6have[sidx >> 3] & (uint8_t)(1 << (sidx & 7)))))
		{
			continue;
		}

		if (shown < 10)
		{
			Com_Printf("VMU audit scheduled lump %d %s\n",
				sidx, ent->classname);
		}

		shown++;
	}

	if (shown > 10)
	{
		Com_Printf("VMU audit scheduled: ... %d more\n", shown - 10);
	}

	/* D. engaged trains / fired objects with no k6 record. */
	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];
		int sidx;

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || (sidx >= lumpcount))
		{
			continue;
		}

		if ((strcmp(ent->classname, "func_train") == 0) ||
			(strcmp(ent->classname, "misc_viper") == 0) ||
			(strcmp(ent->classname, "misc_strogg_ship") == 0))
		{
			if (ent->target_ent &&
				!(k6have[sidx >> 3] & (uint8_t)(1 << (sidx & 7))))
			{
				Com_Printf("VMU audit UNSAVED-TRAIN lump %d %s engaged, no k6\n",
					sidx, ent->classname);
				dirty++;
			}
		}
		else if (strcmp(ent->classname, "func_object") == 0)
		{
			if (!((vmu_spawn_flags[sidx] & 1) &&
				(ent->solid == SOLID_NOT)) &&
				!(k6have[sidx >> 3] & (uint8_t)(1 << (sidx & 7))))
			{
				Com_Printf("VMU audit UNSAVED-OBJECT lump %d fired, no k6\n",
					sidx);
				dirty++;
			}
		}
	}

	/* E. rewritten light styles with no k11 record. */
	for (i = VMU_LightstyleDirtyNext(0);
		i >= 0; i = VMU_LightstyleDirtyNext(i + 1))
	{
		if (!(k11have[i >> 3] & (uint8_t)(1 << (i & 7))))
		{
			Com_Printf("VMU audit UNSAVED-STYLE style %d (no k11)\n", i);
			dirty++;
		}
	}

	Com_Printf("VMU audit: %s (%d issues)\n",
		dirty ? "DIRTY" : "CLEAN", dirty);

	return dirty;
}

/* Selftest setup (vmu_selftest phase 1): drops a quad at the player,
   stops one running START_ON timer, silences one sounding
   looped-on speaker and fires one lightramp (or toggles one
   switchable light), then checks the artifact carries them
   (k5 >= 1, k10/k11 == toggles made). All synchronous: no physics
   runs between the drop and the build. Returns 1 on success. */
int
G_VMU_TestSetup(float *qorg, int *timer_lump, int *speaker_lump,
	int *style_idx, char *style_text, int *k5n, int *k10n, int *k11n)
{
	static uint8_t tbuf[MKVL_MAX_PAYLOAD];
	mkvl_save_t s;
	edict_t *player;
	gitem_t *it;
	edict_t *dropped;
	size_t len;
	int e, sidx, want10, want11;
	edict_t *cand;

	if (!vmu_ready || !G_VMU_CanBuild())
	{
		return 0;
	}

	if (!qorg || !timer_lump || !speaker_lump || !style_idx ||
		!style_text || !k5n || !k10n || !k11n)
	{
		return 0;
	}

	player = &g_edicts[1];
	*timer_lump = -1;
	*speaker_lump = -1;
	*style_idx = -1;
	style_text[0] = 0;

	it = FindItemByClassname("item_quad");

	if (!it)
	{
		return 0;
	}

	dropped = Drop_Item(player, it);

	if (!dropped || !dropped->inuse)
	{
		return 0;
	}

	qorg[0] = dropped->s.origin[0];
	qorg[1] = dropped->s.origin[1];
	qorg[2] = dropped->s.origin[2];

	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (strcmp(ent->classname, "func_timer") != 0)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || !(vmu_spawn_flags[sidx] & 1) ||
			(ent->nextthink == 0))
		{
			continue;
		}

		ent->nextthink = 0;
		*timer_lump = sidx;
		break;
	}

	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (strcmp(ent->classname, "target_speaker") != 0)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || !(vmu_spawn_flags[sidx] & 1) ||
			(ent->s.sound == 0))
		{
			continue;
		}

		ent->s.sound = 0;
		*speaker_lump = sidx;
		break;
	}

	/* fire one lightramp with a resolvable target (marks its style
	   dirty); else toggle one switchable light. A ramp whose target
	   resolves to nothing would free itself: pre-check first so the
	   test never manufactures an UNSAVED-GONE. */
	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];
		edict_t *tgt;

		if (!ent->inuse || !ent->classname || !ent->target)
		{
			continue;
		}

		if (strcmp(ent->classname, "target_lightramp") != 0)
		{
			continue;
		}

		tgt = NULL;

		while ((tgt = G_Find(tgt, FOFS(targetname), ent->target)) != NULL)
		{
			if (strcmp(tgt->classname, "light") == 0)
			{
				break;
			}
		}

		if (!tgt)
		{
			continue;
		}

		target_lightramp_use(ent, NULL, player);
		cand = ent->enemy;

		if (cand && cand->inuse)
		{
			*style_idx = cand->style;

			/* mid-ramp save: rewind the start half a period
			   and run the frame think once. Same code path
			   as live frames (timestamp math + mark), so the
			   build sees a genuinely in-flight ramp. The
			   artifact carries the END char (k11 completes
			   in-flight ramps instead of freezing them). */
			if (ent->speed > 0.0f)
			{
				int endc = (int)('a' + ent->movedir[1]);

				ent->timestamp = level.time - ent->speed * 0.5f;
				target_lightramp_think(ent);

				if ((endc >= 'a') && (endc <= 'z'))
				{
					style_text[0] = (char)endc;
					style_text[1] = 0;
				}
			}
		}

		break;
	}

	if (*style_idx < 0)
	{
		for (e = 1; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if (strcmp(ent->classname, "light") != 0)
			{
				continue;
			}

			light_use(ent, NULL, NULL);
			*style_idx = ent->style;
			break;
		}
	}

	if (*style_idx >= 0 && !style_text[0])
	{
		Q_strlcpy(style_text, SV_VMU_GetLightstyle(*style_idx),
			MKVL_K11_TEXT);
	}

	Mem_Zero(&s, sizeof(s));
	len = G_BuildVMUSave(tbuf, sizeof(tbuf));

	if (!len || (mkvl_parse(tbuf, len, &s) != 0))
	{
		return 0;
	}

	*k5n = (int)s.k5count;
	*k10n = (int)s.k10count;
	*k11n = (int)s.k11count;
	want10 = ((*timer_lump >= 0) ? 1 : 0) +
		((*speaker_lump >= 0) ? 1 : 0);
	want11 = (*style_idx >= 0) ? 1 : 0;

	if ((s.k5count < 1) || (s.k10count != want10) ||
		(s.k11count != want11))
	{
		return 0;
	}

	return 1;
}

/* Selftest verify (phase 3, runs in PostSpawn after the test load
   applied): the dropped quad is back near the setup origin, the
   timer is parked, the speaker silent, the light style restored,
   and the audit is clean. Returns 1 on PASS. */
int
G_VMU_TestVerify(const float *qorg, int timer_lump, int speaker_lump,
	int style_idx, const char *style_text, char *msg, size_t msglen)
{
	int e, found, timer_ok, speaker_ok, style_ok, audit;
	float dx, dy, dz;

	if (!msg || !msglen)
	{
		return 0;
	}

	msg[0] = 0;

	if (!vmu_ready || !qorg)
	{
		Q_strlcpy(msg, "no tracking", msglen);
		return 0;
	}

	found = 0;

	for (e = 1; e < num_edicts; e++)
	{
		edict_t *ent = &g_edicts[e];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		if (VMU_SpawnIndex(e) >= 0)
		{
			continue;
		}

		if (strcmp(ent->classname, "item_quad") != 0)
		{
			continue;
		}

		dx = ent->s.origin[0] - qorg[0];
		dy = ent->s.origin[1] - qorg[1];
		dz = ent->s.origin[2] - qorg[2];

		if ((dx * dx + dy * dy + dz * dz) <= (96.0f * 96.0f))
		{
			found = 1;
			break;
		}
	}

	timer_ok = (timer_lump < 0);

	if (timer_lump >= 0)
	{
		for (e = 1; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if ((VMU_SpawnIndex(e) == timer_lump) &&
				(strcmp(ent->classname, "func_timer") == 0) &&
				(ent->nextthink == 0))
			{
				timer_ok = 1;
				break;
			}
		}
	}

	speaker_ok = (speaker_lump < 0);

	if (speaker_lump >= 0)
	{
		for (e = 1; e < num_edicts; e++)
		{
			edict_t *ent = &g_edicts[e];

			if (!ent->inuse || !ent->classname)
			{
				continue;
			}

			if ((VMU_SpawnIndex(e) == speaker_lump) &&
				(strcmp(ent->classname, "target_speaker") == 0) &&
				(ent->s.sound == 0))
			{
				speaker_ok = 1;
				break;
			}
		}
	}

	style_ok = (style_idx < 0);

	if ((style_idx >= 0) && style_text)
	{
		style_ok = (strcmp(SV_VMU_GetLightstyle(style_idx),
			style_text) == 0);
	}

	audit = G_VMU_Audit();

	Com_Printf("VMU selftest verify: quad %s timer %s speaker %s style %s audit %d\n",
		found ? "back" : "MISSING", timer_ok ? "parked" : "BAD",
		speaker_ok ? "silent" : "BAD",
		style_ok ? "restored" : "BAD", audit);

	if (found && timer_ok && speaker_ok && style_ok && (audit == 0))
	{
		Q_strlcpy(msg, "roundtrip exact", msglen);
		return 1;
	}

	Q_strlcpy(msg, "state mismatch (see verify line)", msglen);
	return 0;
}

void
VMU_SpawnRecord(int edictnum, int lumpidx, const char *classname,
	int spawnflags, int spawnhealth)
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
	/* low 3 bits: SP_func_wall forces TRIGGER_SPAWN (bit 0) on
	   every non-plain wall, so bit 0 alone can't tell a
	   trigger-spawned OFF wall from a START_ON one (e.g. jail3
	   t72: 2054 -> 2055 at runtime). TOGGLE (bit 1) + START_ON
	   (bit 2) disambiguate them; bit 0 keeps its meaning for
	   doors (START_OPEN), lasers, fans and trains. */
	vmu_spawn_flags[lumpidx] = (uint8_t)(spawnflags & 7);
	vmu_spawn_hp[lumpidx] = (uint16_t)(spawnhealth & 0xFFFF);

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

/* Classic loads (ReadLevel) Mem_Zero the edicts and re-read them from
   disk, bypassing SpawnEntities: the string arena (TAG_LEVEL) is freed
   and reused, so every tracked classname pointer dangles into unrelated
   strings (audit garbage + poisoned builds). Re-point from the live
   edicts; NULL the lumps with no live edict (audit/build skip NULL
   instead of lying). Flags/hp/idx survive untouched (plain values,
   same map, same slots). */
void
G_VMU_RepairAfterLoad(void)
{
	int i, e;
	edict_t *ent;
	int sidx;

	if (!vmu_ready)
	{
		return;
	}

	for (i = 0; i < VMU_MAX_LUMP; i++)
	{
		vmu_spawn_class[i] = NULL;
	}

	/* wake history belongs to the wiped timeline: without this a stale
	   woken bit would cull a never-engaged trigger-spawn. */
	Mem_Zero(vmu_spawn_woke, sizeof(vmu_spawn_woke));

	for (e = 1; e < num_edicts; e++)
	{
		ent = &g_edicts[e];

		if (!ent->inuse || !ent->classname)
		{
			continue;
		}

		sidx = VMU_SpawnIndex(e);

		if ((sidx < 0) || (sidx >= VMU_MAX_LUMP))
		{
			continue;
		}

		vmu_spawn_class[sidx] = ent->classname;
	}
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

int
VMU_SpawnHealth(int lumpidx)
{
	if (!vmu_ready || (lumpidx < 0) || (lumpidx >= VMU_MAX_LUMP))
	{
		return 0;
	}

	return (int)vmu_spawn_hp[lumpidx];
}
