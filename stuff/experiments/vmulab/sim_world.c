/*
 * vmulab — world simulator implementation. Libc only.
 */

#include <stdio.h>
#include <string.h>

#include "sim_world.h"

int
world_build(const world_t *w, mkvl_save_t *s, wscratch_t *ws)
{
	int i, nmon = 0, nk2 = 0, nk5 = 0;

	if (!w || !s || !ws || w->nents > W_MAXENTS)
	{
		return -1;
	}

	memset(s, 0, sizeof(*s));
	memset(ws, 0, sizeof(*ws));

	s->skill = w->skill;
	s->map_id = w->map_id;
	s->serverflags = w->serverflags;
	s->health = w->health;
	s->max_health = w->max_health;
	s->weapon = w->weapon;
	s->itemcount = w->nitems;
	strcpy(s->spawnpoint, w->spawnpoint);
	memcpy(s->inventory, w->inv, sizeof(w->inv));

	for (i = 0; i < w->nents; i++)
	{
		const went_t *e = &w->ents[i];
		int changed = 0;

		switch (e->kind)
		{
		case W_DOOR:
			changed = (e->live != e->spawn);
			break;
		case W_ITEM:
			changed = (e->live == 1);
			break;
		case W_WALL:
			if ((e->live == 1) || (e->live == 3))
			{
				changed = 1;	/* destroyed, or doomed (fuse lit) */
			}
			else if (e->live == 2)
			{
				/* damaged-not-destroyed: k2 exception, no bit */
				if (nk2 >= W_MAXK2)
				{
					return -2;
				}

				ws->k2[nk2].spawn_idx = (uint16_t)i;
				ws->k2[nk2].health = e->hp;
				nk2++;
			}
			break;
		case W_MON:
			if (e->live == 4)
			{
				break;	/* gibbed/freed: no record (engine:
					   health <= gib_health). The cull
					   keeps the fresh copy gone. */
			}

			if (nmon >= W_MAXMONS)
			{
				return -3;
			}

			if (e->live == 1)
			{
				ws->mons[nmon].health = e->hp;
				ws->mons[nmon].mflags = (uint8_t)(e->aggro & 1);
			}
			else
			{
				/* corpse present: pose record, DEAD bit */
				ws->mons[nmon].health = 0;
				ws->mons[nmon].mflags = 2;
			}

			ws->mons[nmon].spawn_idx = (uint16_t)i;
			ws->mons[nmon].cls = 0;
			ws->mons[nmon].origin[0] = e->org[0];
			ws->mons[nmon].origin[1] = e->org[1];
			ws->mons[nmon].origin[2] = e->org[2];
			ws->mons[nmon].yaw = e->yaw;
			ws->mons[nmon].frame = (uint16_t)e->frame;
			ws->mons[nmon].skin = (uint16_t)e->skin;
			nmon++;
			break;
		case W_LASER:
			changed = ((e->live & 1) != e->laser_on) ||
				((e->live & 2) != 0);
			break;
		case W_TRIG1:
			/* fired = gone; fired-pending-free (1-frame race)
			   counts as consumed too (the free is scheduled) */
			changed = (e->live == 1) || (e->live == 2);
			break;
		default:
			break;
		}

		if (changed)
		{
			ws->mask[i / 8] |= (uint8_t)(1u << (i % 8));
		}
	}

	for (i = 0; i < w->ndrops; i++)
	{
		if (nk5 >= W_MAXK5)
		{
			return -4;
		}

		ws->k5[nk5].item = w->drops[i].item;
		ws->k5[nk5].origin[0] = w->drops[i].org[0];
		ws->k5[nk5].origin[1] = w->drops[i].org[1];
		ws->k5[nk5].origin[2] = w->drops[i].org[2];
		nk5++;
	}

	s->moncount = (uint16_t)nmon;
	s->mons = ws->mons;
	s->entcount = (uint16_t)w->nents;
	s->mask = ws->mask;
	s->k2count = (uint16_t)nk2;
	s->k2 = ws->k2;
	s->k5count = (uint16_t)nk5;
	s->k5 = ws->k5;
	s->porigin[0] = w->porg[0];
	s->porigin[1] = w->porg[1];
	s->porigin[2] = w->porg[2];
	s->pitch = w->pitch;
	s->yaw = w->yaw;
	s->pflags = (uint8_t)((w->onground ? MKVL_PFLAG_ONGROUND : 0) |
		MKVL_PFLAG_EXACT);
	memcpy(s->caps, w->caps, sizeof(s->caps));

	return 0;
}

void
world_spawn_reset(world_t *w)
{
	int i;

	if (!w)
	{
		return;
	}

	for (i = 0; i < w->nents; i++)
	{
		went_t *e = &w->ents[i];

		e->live = e->spawn;
		e->hp = e->maxhp;
		e->aggro = 0;

		if (e->kind == W_MON)
		{
			e->live = 1;
		}
	}

	w->ndrops = 0;
}

int
world_apply(world_t *w, const uint8_t *payload, size_t len, int world_only)
{
	mkvl_save_t s;
	int rc, i, nmon;

	if (!w || !payload)
	{
		return -1;
	}

	memset(&s, 0, sizeof(s));
	rc = mkvl_parse(payload, len, &s);

	if (rc != 0)
	{
		return -2;
	}

	if (s.entcount != (uint16_t)w->nents)
	{
		return -3;
	}

	/* 1. Bits por clase. */
	for (i = 0; i < w->nents; i++)
	{
		went_t *e = &w->ents[i];
		int bit = (s.mask[i / 8] >> (i % 8)) & 1;

		switch (e->kind)
		{
		case W_DOOR:
			e->live = bit ? 1 : e->spawn;	/* snap al extremo */
			break;
		case W_ITEM:
			e->live = bit ? 1 : 0;
			break;
		case W_WALL:
			e->live = bit ? 1 : 0;	/* destruido o intacto */
			break;
		case W_LASER:
			if (bit)
			{
				/* Apagado o eliminado: el bit solo dice
				   "difiere"; el respawn exacto (on/off vs
				   gone) lo distingue el engine por
				   killtarget. El lab marca apagado. */
				e->live &= ~1;
			}
			else
			{
				e->live = e->laser_on ? 1 : 0;
			}
			break;
		case W_TRIG1:
			e->live = bit ? 1 : 0;
			break;
		default:
			break;
		}
	}

	/* 2. Damaged walls (k2). */
	for (i = 0; i < s.k2count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k2 +
			(size_t)i * MKVL_K2REC_SIZE;
		size_t q = 1;
		int ok = 1;
		uint16_t idx, hp;

		if (base[0] != 2)
		{
			return -4;
		}

		idx = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &ok);
		hp = mkvl_get_u16(base, &q, MKVL_K2REC_SIZE, &ok);

		if (!ok || idx >= (uint16_t)w->nents)
		{
			return -5;
		}

		w->ents[idx].live = 2;
		w->ents[idx].hp = hp;
	}

	/* 3. Monsters: record = as saved (live pose or corpse);
	   no record = gone (gibbed/removed). */
	for (i = 0; i < w->nents; i++)
	{
		if (w->ents[i].kind == W_MON)
		{
			w->ents[i].live = 0;
		}
	}

	nmon = s.moncount;

	for (i = 0; i < nmon; i++)
	{
		const uint8_t *base = (const uint8_t *)s.mons +
			(size_t)i * MKVL_MONREC_SIZE;
		mkvl_mon_t m;

		mkvl_decode_mon(base, &m);

		if (m.spawn_idx >= (uint16_t)w->nents)
		{
			return -6;
		}

		if (m.mflags & 2)
		{
			w->ents[m.spawn_idx].live = 0;	/* corpse stays */
		}
		else
		{
			w->ents[m.spawn_idx].live = 1;
		}

		w->ents[m.spawn_idx].hp = m.health;
		w->ents[m.spawn_idx].org[0] = m.origin[0];
		w->ents[m.spawn_idx].org[1] = m.origin[1];
		w->ents[m.spawn_idx].org[2] = m.origin[2];
		w->ents[m.spawn_idx].yaw = m.yaw;
		w->ents[m.spawn_idx].aggro = m.mflags & 1;
		w->ents[m.spawn_idx].frame = m.frame;
		w->ents[m.spawn_idx].skin = m.skin;
	}

	/* 4. Drops del jugador (k5). */
	w->ndrops = 0;

	for (i = 0; i < s.k5count; i++)
	{
		const uint8_t *base = (const uint8_t *)s.k5 +
			(size_t)i * MKVL_K5REC_SIZE;
		size_t q = 1;
		int ok = 1;

		if (w->ndrops >= W_MAXDROPS || base[0] != 5)
		{
			return -7;
		}

		w->drops[w->ndrops].item = mkvl_get_u8(base, &q,
			MKVL_K5REC_SIZE, &ok);
		w->drops[w->ndrops].org[0] = mkvl_get_f32(base, &q,
			MKVL_K5REC_SIZE, &ok);
		w->drops[w->ndrops].org[1] = mkvl_get_f32(base, &q,
			MKVL_K5REC_SIZE, &ok);
		w->drops[w->ndrops].org[2] = mkvl_get_f32(base, &q,
			MKVL_K5REC_SIZE, &ok);

		if (!ok)
		{
			return -8;
		}

		w->ndrops++;
	}

	/* 5. Jugador (salvo backtrack). */
	if (!world_only)
	{
		if (s.itemcount != w->nitems)
		{
			return -9;
		}

		memcpy(w->inv, s.inventory, (size_t)s.itemcount * 2);
		w->porg[0] = s.porigin[0];
		w->porg[1] = s.porigin[1];
		w->porg[2] = s.porigin[2];
		w->pitch = s.pitch;
		w->yaw = s.yaw;
		w->onground = (s.pflags & MKVL_PFLAG_ONGROUND) != 0;
		if (!world_only)
		{
			memcpy(w->caps, s.caps, sizeof(w->caps));
		}
		w->health = s.health;
		w->max_health = s.max_health;
		w->weapon = s.weapon;
	}

	return 0;
}

static int
feq(float a, float b)
{
	return a == b;
}

int
world_diff(const world_t *a, const world_t *b, int world_only)
{
	int i, bad = 0;

	if (!a || !b || a->nents != b->nents)
	{
		printf("diff: mundos incompatibles\n");
		return -1;
	}

	for (i = 0; i < a->nents; i++)
	{
		const went_t *x = &a->ents[i], *y = &b->ents[i];
		int same = x->live == y->live;

		/* pending-free counts as consumed (the free is scheduled) */
		if (x->kind == W_TRIG1 && x->live == 2 && y->live == 1)
		{
			same = 1;
		}

		if (x->kind == W_MON && x->live == 1)
		{
			same = same && x->hp == y->hp &&
				feq(x->org[0], y->org[0]) &&
				feq(x->org[1], y->org[1]) &&
				feq(x->org[2], y->org[2]) &&
				feq(x->yaw, y->yaw) && x->aggro == y->aggro &&
				x->frame == y->frame && x->skin == y->skin;
		}

		if (x->kind == W_MON && x->live == 0)
		{
			same = same && x->frame == y->frame &&
				x->skin == y->skin;
		}

		/* gibbed at save restores gone (no record; apply
		   zeroes every monster, records bring back the rest) */
		if (x->kind == W_MON && x->live == 4)
		{
			same = (y->live == 0);
		}

		if (x->kind == W_WALL && x->live == 2)
		{
			same = same && x->hp == y->hp;
		}

		/* doomed at save restores destroyed (fuse already lit) */
		if (x->kind == W_WALL && x->live == 3 && y->live == 1)
		{
			same = 1;
		}

		if (!same)
		{
			printf("diff ent %d (%s): live %d vs %d\n",
				i, x->cls, x->live, y->live);
			bad++;
		}
	}

	if (a->ndrops != b->ndrops)
	{
		printf("diff drops: %d vs %d\n", a->ndrops, b->ndrops);
		bad++;
	}
	else
	{
		for (i = 0; i < a->ndrops; i++)
		{
			if (a->drops[i].item != b->drops[i].item ||
				!feq(a->drops[i].org[0], b->drops[i].org[0]) ||
				!feq(a->drops[i].org[1], b->drops[i].org[1]) ||
				!feq(a->drops[i].org[2], b->drops[i].org[2]))
			{
				printf("diff drop %d\n", i);
				bad++;
			}
		}
	}

	if (!world_only)
	{
		if (!feq(a->porg[0], b->porg[0]) ||
			!feq(a->porg[1], b->porg[1]) ||
			!feq(a->porg[2], b->porg[2]) ||
			!feq(a->pitch, b->pitch) || !feq(a->yaw, b->yaw) ||
			a->onground != b->onground || a->health != b->health ||
			a->weapon != b->weapon ||
			memcmp(a->caps, b->caps, sizeof(a->caps)) != 0)
		{
			printf("diff jugador\n");
			bad++;
		}

		if (memcmp(a->inv, b->inv, (size_t)a->nitems * 2) != 0)
		{
			printf("diff inventario\n");
			bad++;
		}
	}

	return bad;
}
