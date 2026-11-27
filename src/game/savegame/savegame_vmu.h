/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: private game-side interface.
 */

#ifndef MK_SAVEGAME_VMU_H
#define MK_SAVEGAME_VMU_H

#include "../header/local.h"

/* Entity classification for the dispatch (SPEC §3). */
typedef enum
{
	VMUCLS_NONE = 0,	/* no savable state */
	VMUCLS_DOOR,		/* door/rotating/plat (snap to end) */
	VMUCLS_TRAIN,		/* reset to start, no bit */
	VMUCLS_WALL,		/* wall/explosive/explobox/breach (broken = free) */
	VMUCLS_ITEM,		/* picked up = free */
	VMUCLS_TRIG1,		/* once/counter (fired = gone) */
	VMUCLS_BODY,		/* decorative bodies/gibs (gibbed = gone) */
	VMUCLS_BUTTON,		/* buttons (depressed = spent, not freed) */
	VMUCLS_MON,		/* records */
	VMUCLS_LASER,		/* differs from spawn */
	VMUCLS_PORTAL,		/* differs from spawn */
	VMUCLS_TRIG,		/* armed trigger_multiple (dormant at spawn) */
	VMUCLS_OBJECT		/* func_object rock (origin saved via k6) */
} vmucls_t;

vmucls_t VMU_Classify(const char *classname);
qboolean VMU_IsMonsterClass(const char *classname);
/* BossExplode finale (supertank/boss2/jorg): their death move always
   ends with BossExplode -> ThrowHead, which recycles the edict into
   the head gib and frees it. No corpse ever remains live. */
qboolean VMU_IsExplodingBoss(const char *classname);
qboolean VMU_IsLift(const edict_t *ent);
qboolean VMU_Debug(void);	/* trazas save/apply (cvar vmu_debug) */

/* mover states, same values as g_func.c (TOP 0 BOTTOM 1 UP 2 DOWN 3) */
#define VMU_MSTATE_TOP 0
#define VMU_MSTATE_BOTTOM 1
#define VMU_MSTATE_UP 2
#define VMU_MSTATE_DOWN 3

/* train spawnflags, same value as g_func.c (TRAIN_START_ON 1) */
#define VMU_TRAIN_START_ON 1

/* Edict <-> lump tracking is built from live edicts (savegame_vmu.c).
   Classic loads (ReadLevel) are the exception: they Mem_Zero the
   edicts and re-read them from disk without going through
   SpawnEntities, so a repair pass re-points them here. */
void G_VMU_RepairAfterLoad(void);
void VMU_SpawnBegin(void);	/* after the TAG_LEVEL wipe */
void VMU_SpawnFree(void);
/* Woken-trigger-spawn tracking (runtime set, cleared per map): an absent
   lump with the bit set was woken live and gibbed (gone for good);
   without it a missing trigger-spawn is just never-engaged. */
void VMU_MarkWoken(int lumpidx);
int VMU_WasWoken(int lumpidx);
void VMU_SpawnRecord(int edictnum, int lumpidx, const char *classname,
	int spawnflags, int spawnhealth);
void VMU_SpawnClear(int edictnum);	/* in-game G_Spawn: no lump */
qboolean VMU_SpawnReady(void);
int VMU_SpawnIndex(int edictnum);	/* -1 = no lump (spawner/temp) */
int VMU_SpawnLumpCount(void);
const char *VMU_SpawnClassName(int lumpidx);
int VMU_SpawnFlags(int lumpidx);	/* spawnflags at spawn time (laser) */
int VMU_SpawnHealth(int lumpidx);	/* health at spawn time (k2 base) */

/* Light-style dirty set (target_lightramp_think / light_use mark
   here; cleared at SpawnBegin; the build records the live strings). */
void VMU_MarkLightstyle(int style);
int VMU_LightstyleDirtyNext(int from);	/* next dirty style >= from, else -1 */

/* Public game-side API (called by the server). */
size_t G_BuildVMUSave(uint8_t *buf, size_t cap);
qboolean G_ApplyVMUSave(const uint8_t *buf, size_t len, int world_only,
	char *err, size_t errlen);
void G_VMU_OnFreshMap(void);	/* resetea autosaved al empezar de cero */

#endif /* MK_SAVEGAME_VMU_H */
