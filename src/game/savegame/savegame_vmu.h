/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU checkpoint saves: private game-side interface.
 */

#ifndef MK_SAVEGAME_VMU_H
#define MK_SAVEGAME_VMU_H

#include "../header/local.h"

/* Clasificación de entidades para el dispatch (SPEC §3). */
typedef enum
{
	VMUCLS_NONE = 0,	/* sin estado guardable */
	VMUCLS_DOOR,		/* door/rotating/plat (snap al extremo) */
	VMUCLS_TRAIN,		/* reset al inicio, sin bit */
	VMUCLS_WALL,		/* wall/explosive/explobox/breach (roto = free) */
	VMUCLS_ITEM,		/* recogido = free */
	VMUCLS_TRIG1,		/* once/counter (disparado = gone) */
	VMUCLS_MON,		/* records */
	VMUCLS_LASER		/* difiere del spawn */
} vmucls_t;

vmucls_t VMU_Classify(const char *classname);
qboolean VMU_IsMonsterClass(const char *classname);

/* Identidad edict <-> índice del lump (construido en SpawnEntities). */
void VMU_SpawnBegin(void);	/* tras el wipe de TAG_LEVEL */
void VMU_SpawnFree(void);
void VMU_SpawnRecord(int edictnum, int lumpidx, const char *classname,
	int spawnflags);
void VMU_SpawnClear(int edictnum);	/* G_Spawn en partida: sin lump */
qboolean VMU_SpawnReady(void);
int VMU_SpawnIndex(int edictnum);	/* -1 = sin lump (spawner/temporal) */
int VMU_SpawnLumpCount(void);
const char *VMU_SpawnClassName(int lumpidx);
int VMU_SpawnFlags(int lumpidx);	/* spawnflags al spawnear (láser) */

/* API pública game-side (la llama el server). */
size_t G_BuildVMUSave(uint8_t *buf, size_t cap);
qboolean G_ApplyVMUSave(const uint8_t *buf, size_t len, int world_only,
	char *err, size_t errlen);
void G_VMU_OnFreshMap(void);	/* resetea autosaved al empezar de cero */

#endif /* MK_SAVEGAME_VMU_H */
