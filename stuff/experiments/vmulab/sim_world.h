/*
 * vmulab — sim_world: simulador PC de guardar/cargar (solo libc).
 *
 * Modela un nivel como lista de entidades con estado de spawn y estado
 * vivo, y ejercita el ciclo completo sin engine:
 *
 *   jugar (mutar live) -> build (payload MKVL) -> mapa fresco
 *   (reset a spawn) -> apply (bits/records) -> diff contra live.
 *
 * Incluye transiciones con stash (el caso "volver al mapa anterior":
 * se guarda A, se juega B, se vuelve a A desde el stash) y unit-save
 * MKLU. Si el diff da 0, la semántica del dispatch es autoconsistente.
 */

#ifndef VMULAB_SIM_WORLD_H
#define VMULAB_SIM_WORLD_H

#include <stddef.h>
#include <stdint.h>

#include "vmusave.h"

/* Clases de entidad para el dispatch (SPEC §3). */
#define W_DOOR 0	/* func_door/rotating/plat/train: 0 cerrada, 1 abierta */
#define W_ITEM 1	/* item/ammo/weapon/key: 0 presente, 1 recogido */
#define W_WALL 2	/* wall/explosive/explobox/breach: 0 intacto, 1 roto, 2 dañado */
#define W_MON 3		/* monstruo: vivo (hp/org/yaw/aggro) o muerto */
#define W_LASER 4	/* target_laser: bit0 on, bit1 eliminado por killtarget */
#define W_TRIG1 5	/* trigger_once/counter: 0/1 disparado */
#define W_FREE 6	/* re-disparable/stateless: sin bit (botones, relays...) */

#define W_MAXENTS 256
#define W_MAXMONS 128
#define W_MAXK2 8
#define W_MAXK5 8
#define W_MAXDROPS 8

typedef struct {
	const char *cls;
	int kind;
	int spawn;		/* estado de spawn (0/1) */
	int live;		/* estado vivo (semántica por kind) */
	uint16_t hp, maxhp;	/* W_WALL dañado, W_MON vivo */
	float org[3], yaw;	/* W_MON vivo */
	int aggro;		/* W_MON vivo */
	int laser_on;		/* W_LASER spawn: 1 = START_ON */
} went_t;

typedef struct {
	uint8_t item;
	float org[3];
} wdrop_t;

typedef struct {
	went_t ents[W_MAXENTS];
	int nents;
	/* Jugador. */
	float porg[3], pitch, yaw;
	int onground;
	uint8_t health, max_health, weapon, skill, serverflags;	char spawnpoint[MKVL_SPAWNPOINT_LEN];
	uint16_t caps[6];
	uint16_t inv[MKVL_MAX_INVENTORY];
	uint16_t nitems;
	uint8_t map_id;
	/* Drops del jugador (k5). */
	wdrop_t drops[W_MAXDROPS];
	int ndrops;
} world_t;

/* Scratch sin heap para build (el engine usará zone). */
typedef struct {
	uint8_t mask[(W_MAXENTS + 7) / 8];
	mkvl_mon_t mons[W_MAXMONS];
	mkvl_k2_t k2[W_MAXK2];
	mkvl_k5_t k5[W_MAXK5];
} wscratch_t;

/* Llena s desde el mundo vivo. Devuelve 0 si OK. */
int world_build(const world_t *w, mkvl_save_t *s, wscratch_t *ws);

/* Resetea live a spawn (carga fresca del mapa). */
void world_spawn_reset(world_t *w);

/* Aplica un payload al mundo (fresco). world_only=1 ignora al jugador
   (backtrack). Devuelve 0 si OK, <0 si el payload es inválido. */
int world_apply(world_t *w, const uint8_t *payload, size_t len, int world_only);

/* Compara live de a vs b (0 = idénticos). world_only=1 salta jugador. */
int world_diff(const world_t *a, const world_t *b, int world_only);

#endif /* VMULAB_SIM_WORLD_H */
