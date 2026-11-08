/*
 * vmulab — simworld: simulador PC de guardar/cargar (guardar + cargar).
 *
 * Escenarios:
 *   1. escaramuza full: puerta abierta, item recogido, muro roto,
 *      muro dañado (k2), monstruo muerto, monstruos vivos con pose,
 *      láser apagado por trigger_once, láser eliminado, drop (k5).
 *   2. backtrack: stash de A, se juega B, se vuelve a A (world-only).
 *   3. unit-save MKLU con 3 mapas.
 *
 * Sale 0 solo si todo diff da 0 (los desperfectos se verían aquí,
 * en PC, antes de HW).
 */

#include <stdio.h>
#include <string.h>

#include "sim_world.h"
#include "vmusave.h"

static uint8_t pbuf[8192];
static uint8_t ubuf[16384];
static wscratch_t ws;
static int fails = 0;

#define CHECK(cond, ...) do { \
		if (!(cond)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf("\n"); \
			fails++; \
			return; \
		} \
	} while (0)

/* Mundo de prueba: 8 entidades + jugador. */
static void
mkworld(world_t *w, uint8_t map_id)
{
	int i;

	memset(w, 0, sizeof(*w));
	w->map_id = map_id;
	w->skill = 2;
	w->serverflags = 0x1F;
	w->health = 87;
	w->max_health = 100;
	w->weapon = 7;
	w->nitems = 42;

	for (i = 0; i < 42; i++)
	{
		w->inv[i] = (uint16_t)((i * 37) % 301);
	}

	for (i = 0; i < 6; i++)
	{
		w->caps[i] = mkvl_cap_defaults[i];
	}
	w->caps[1] = 150;	/* bandolier: tope subido */
	strcpy(w->spawnpoint, "start");
	w->porg[0] = 100.0f;
	w->porg[1] = -200.0f;
	w->porg[2] = 24.0f;
	w->pitch = -5.0f;
	w->yaw = 90.0f;
	w->onground = 1;

	for (i = 0; i < 42; i++)
	{
		w->inv[i] = (uint16_t)((i * 37) % 301);
	}

	w->nents = 8;
	/* 0: puerta cerrada */
	w->ents[0].cls = "func_door";
	w->ents[0].kind = W_DOOR;
	/* 1: item presente */
	w->ents[1].cls = "ammo_shells";
	w->ents[1].kind = W_ITEM;
	/* 2: muro intacto (hp 200) */
	w->ents[2].cls = "func_wall";
	w->ents[2].kind = W_WALL;
	w->ents[2].hp = 200;
	w->ents[2].maxhp = 200;
	/* 3: monstruo vivo */
	w->ents[3].cls = "monster_soldier";
	w->ents[3].kind = W_MON;
	w->ents[3].live = 1;
	w->ents[3].hp = 30;
	w->ents[3].maxhp = 30;
	/* 4: monstruo vivo */
	w->ents[4].cls = "monster_gunner";
	w->ents[4].kind = W_MON;
	w->ents[4].live = 1;
	w->ents[4].hp = 175;
	w->ents[4].maxhp = 175;
	/* 5: láser START_ON */
	w->ents[5].cls = "target_laser";
	w->ents[5].kind = W_LASER;
	w->ents[5].laser_on = 1;
	w->ents[5].live = 1;
	/* 6: trigger_once */
	w->ents[6].cls = "trigger_once";
	w->ents[6].kind = W_TRIG1;
	/* 7: barril */
	w->ents[7].cls = "misc_explobox";
	w->ents[7].kind = W_WALL;
	w->ents[7].hp = 20;
	w->ents[7].maxhp = 20;
}

/* Juega el mundo: muta live como lo haría una partida. */
static void
play(world_t *w)
{
	w->ents[0].live = 1;	/* puerta abierta */
	w->ents[1].live = 1;	/* cartuchos recogidos */
	w->ents[2].live = 2;	/* muro dañado-no-destruido */
	w->ents[2].hp = 60;
	w->ents[7].live = 1;	/* barril reventado */
	w->ents[3].live = 0;	/* soldier muerto */
	w->ents[4].hp = 90;	/* gunner herido, movido, aggro */
	w->ents[4].org[0] = 512.0f;
	w->ents[4].org[1] = -64.0f;
	w->ents[4].org[2] = 32.0f;
	w->ents[4].yaw = 180.0f;
	w->ents[4].aggro = 1;
	w->ents[5].live = 0;	/* láser apagado por el once */
	w->ents[6].live = 1;	/* ...que ya disparó */
	w->porg[0] = 700.0f;
	w->porg[1] = 100.0f;
	w->porg[2] = 24.0f;
	w->yaw = 270.0f;
	w->health = 61;
	w->inv[7] = 12;		/* algún pickup */
	w->ndrops = 1;		/* drop del jugador */
	w->drops[0].item = 9;
	w->drops[0].org[0] = 690.0f;
	w->drops[0].org[1] = 100.0f;
	w->drops[0].org[2] = 24.0f;
}

static void
t_skirmish(void)
{
	world_t live, fresh;
	mkvl_save_t s;
	size_t len;
	int rc;

	mkworld(&live, 0);
	play(&live);
	memcpy(&fresh, &live, sizeof(live));
	world_spawn_reset(&fresh);

	CHECK(world_build(&live, &s, &ws) == 0, "build falló");
	len = mkvl_build(pbuf, sizeof(pbuf), &s);
	CHECK(len > 0, "encode falló");

	/* El reset borra hasta al jugador; el apply full lo restaura. */
	CHECK(world_apply(&fresh, pbuf, len, 0) == 0, "apply rc");
	CHECK(world_diff(&live, &fresh, 0) == 0, "diff != 0");
	printf("ok skirmish payload %u B\n", (unsigned)len);
	(void)rc;
}

static void
t_backtrack(void)
{
	world_t A, B, ret;
	mkvl_save_t s;
	size_t lenA;

	/* Mapa A jugado, stash al salir. */
	mkworld(&A, 1);
	play(&A);
	CHECK(world_build(&A, &s, &ws) == 0, "build A");
	lenA = mkvl_build(pbuf, sizeof(pbuf), &s);
	CHECK(lenA > 0, "encode A");

	/* Se juega B (irrelevante) y se vuelve a A fresco. */
	mkworld(&B, 2);
	(void)B;
	memcpy(&ret, &A, sizeof(A));
	world_spawn_reset(&ret);
	/* El jugador entra por la entrada: centinela que no debe moverse. */
	ret.porg[0] = -999.0f;
	ret.health = 100;

	CHECK(world_apply(&ret, pbuf, lenA, 1) == 0, "apply world-only");
	/* Mundo igual, jugador intacto (centinela). */
	CHECK(world_diff(&A, &ret, 1) == 0, "diff mundo != 0");
	CHECK(ret.porg[0] == -999.0f && ret.health == 100,
		"backtrack tocó al jugador");
	printf("ok backtrack stash %u B\n", (unsigned)lenA);
}

static void
t_unit(void)
{
	world_t ws_[3], back[3];
	mkvl_unit_t u, v;
	size_t lens[3], ulen, i;
	const char *names[3] = { "jail1", "jail2", "jail3" };
	int m;

	memset(&u, 0, sizeof(u));
	u.skill = 2;
	u.serverflags = 0x1F;
	u.nmaps = 3;
	u.curmap = 2;

	for (m = 0; m < 3; m++)
	{
		mkvl_save_t s;

		mkworld(&ws_[m], (uint8_t)(18 + m));
		play(&ws_[m]);
		CHECK(world_build(&ws_[m], &s, &ws) == 0,
			"build %s", names[m]);
		lens[m] = mkvl_build(pbuf + m * 2048, 2048, &s);
		CHECK(lens[m] > 0, "encode %s", names[m]);
		u.map_ids[m] = ws_[m].map_id;
		u.lens[m] = (uint16_t)lens[m];
		u.payloads[m] = pbuf + m * 2048;
	}

	ulen = mkvl_unit_build(ubuf, sizeof(ubuf), &u);
	CHECK(ulen == mkvl_unit_len(&u), "unit len %u != %u",
		(unsigned)ulen, (unsigned)mkvl_unit_len(&u));

	memset(&v, 0, sizeof(v));
	CHECK(mkvl_unit_parse(ubuf, ulen, &v) == 0, "unit parse");
	CHECK(v.nmaps == 3 && v.curmap == 2, "unit header");

	for (m = 0; m < 3; m++)
	{
		memcpy(&back[m], &ws_[m], sizeof(back[m]));
		world_spawn_reset(&back[m]);
		CHECK(world_apply(&back[m], v.payloads[m], v.lens[m],
			m == v.curmap ? 0 : 1) == 0, "apply %s", names[m]);
		CHECK(world_diff(&ws_[m], &back[m],
			m == v.curmap ? 0 : 1) == 0, "diff %s", names[m]);
		(void)i;
	}

	printf("ok unit 3 mapas %u B\n", (unsigned)ulen);
}

int
main(void)
{
	t_skirmish();

	if (fails == 0)
	{
		t_backtrack();
	}

	if (fails == 0)
	{
		t_unit();
	}

	if (fails == 0)
	{
		printf("simworld: TODO OK\n");
		return 0;
	}

	printf("simworld: %d FALLOS\n", fails);
	return 1;
}
