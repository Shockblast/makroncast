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
	VMUCLS_MON,		/* records */
	VMUCLS_LASER		/* differs from spawn */
} vmucls_t;

vmucls_t VMU_Classify(const char *classname);
qboolean VMU_IsMonsterClass(const char *classname);

/* Edict <-> lump-index identity (built during SpawnEntities). */
void VMU_SpawnBegin(void);	/* after the TAG_LEVEL wipe */
void VMU_SpawnFree(void);
void VMU_SpawnRecord(int edictnum, int lumpidx, const char *classname,
	int spawnflags);
void VMU_SpawnClear(int edictnum);	/* in-game G_Spawn: no lump */
qboolean VMU_SpawnReady(void);
int VMU_SpawnIndex(int edictnum);	/* -1 = no lump (spawner/temp) */
int VMU_SpawnLumpCount(void);
const char *VMU_SpawnClassName(int lumpidx);
int VMU_SpawnFlags(int lumpidx);	/* spawnflags at spawn time (laser) */

/* Public game-side API (called by the server). */
size_t G_BuildVMUSave(uint8_t *buf, size_t cap);
qboolean G_ApplyVMUSave(const uint8_t *buf, size_t len, int world_only,
	char *err, size_t errlen);
void G_VMU_OnFreshMap(void);	/* resetea autosaved al empezar de cero */

#endif /* MK_SAVEGAME_VMU_H */
