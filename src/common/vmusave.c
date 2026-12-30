/*
 * Makroncast - vmusave.c
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

/*
 * MKVL v1 codec implementation (from vmulab; libc only).
 * Shared by game and server on both platforms.
 */

#include "header/vmusave.h"

const char *const mkvl_map_names[] = {
	"base1", "base2", "base3", "biggun", "boss1", "boss2", "bunk1",
	"city1", "city2", "city3", "command", "cool1", "fact1", "fact2",
	"fact3", "hangar1", "hangar2", "jail1", "jail2", "jail3", "jail4",
	"jail5", "lab", "mine1", "mine2", "mine3", "mine4", "mintro",
	"power1", "power2", "security", "space", "strike", "train",
	"ware1", "ware2", "waste1", "waste2", "waste3"
};

const uint16_t mkvl_cap_defaults[MKVL_CAP_COUNT] =
	{ 200, 100, 50, 50, 200, 50 };

const int mkvl_map_count =
	(int)(sizeof(mkvl_map_names) / sizeof(mkvl_map_names[0]));

const char *const mkvl_monster_names[] = {
	"monster_berserk", "monster_boss2", "monster_boss3_stand",
	"monster_brain", "monster_chick", "monster_commander_body",
	"monster_flipper", "monster_floater", "monster_flyer",
	"monster_gladiator", "monster_gunner", "monster_hover",
	"monster_infantry", "monster_jorg", "monster_makron",
	"monster_medic", "monster_mutant", "monster_parasite",
	"monster_soldier", "monster_soldier_light", "monster_soldier_ss",
	"monster_supertank", "monster_tank", "monster_tank_commander",
	"misc_insane",
	/* turret_driver last: the missile-turret gunner (jail1) is a real
	   enemy (health 100, SVF_MONSTER, aims/fires the breach via its
	   think). Appended, never inserted: old lump-bound ids stay
	   stable (§4). It always gibs (gib_health 0), so it only ever
	   takes alive records; the apply must unchain it when culled. */
	"turret_driver"
};

const int mkvl_monster_count =
	(int)(sizeof(mkvl_monster_names) / sizeof(mkvl_monster_names[0]));

int
mkvl_map_id(const char *mapname)
{
	int i;

	if (!mapname)
	{
		return -1;
	}

	for (i = 0; i < mkvl_map_count; i++)
	{
		if (strcmp(mapname, mkvl_map_names[i]) == 0)
		{
			return i;
		}
	}

	return -1;
}

int
mkvl_monster_id(const char *classname)
{
	int i;

	if (!classname)
	{
		return -1;
	}

	for (i = 0; i < mkvl_monster_count; i++)
	{
		if (strcmp(classname, mkvl_monster_names[i]) == 0)
		{
			return i;
		}
	}

	return -1;
}

uint16_t
mkvl_fletcher16(const uint8_t *data, size_t len)
{
	uint16_t sum1 = 0, sum2 = 0;
	size_t i;

	for (i = 0; i < len; i++)
	{
		sum1 = (uint16_t)((sum1 + data[i]) % 255);
		sum2 = (uint16_t)((sum2 + sum1) % 255);
	}

	return (uint16_t)((sum2 << 8) | sum1);
}

uint16_t
mkvl_crc16(const uint8_t *data, size_t len)
{
	/* Literal net_crc16ccitt() loop (kernel/net/net_crc.c)
	   with start = 0, as vmu_pkg_build/parse call it. */
	uint16_t rv = 0, tmp;
	size_t n;

	for (n = 0; n < len; n++)
	{
		tmp = (uint16_t)((rv >> 8) ^ data[n]);
		tmp ^= (uint16_t)(tmp >> 4);
		rv = (uint16_t)((rv << 8) ^ (tmp << 12) ^
			(tmp << 5) ^ tmp);
	}

	return rv;
}

size_t
mkvl_blocks(size_t payload_len, int icon_cnt)
{
	size_t raw;

	if (icon_cnt < 1)
	{
		icon_cnt = 1;
	}

	raw = MKVL_VMS_HDR + (size_t)icon_cnt * MKVL_VMS_ICON +
		payload_len;

	return (raw + MKVL_VMS_BLOCK - 1) / MKVL_VMS_BLOCK;
}

void
mkvl_put_u8(uint8_t *b, size_t *p, size_t cap, uint8_t v, int *ok)
{
	if (*p + 1 > cap)
	{
		*ok = 0;
		return;
	}

	b[(*p)++] = v;
}

void
mkvl_put_u16(uint8_t *b, size_t *p, size_t cap, uint16_t v, int *ok)
{
	if (*p + 2 > cap)
	{
		*ok = 0;
		return;
	}

	b[(*p)++] = (uint8_t)(v & 0xFF);
	b[(*p)++] = (uint8_t)((v >> 8) & 0xFF);
}

void
mkvl_put_f32(uint8_t *b, size_t *p, size_t cap, float v, int *ok)
{
	uint32_t u;

	if (*p + 4 > cap)
	{
		*ok = 0;
		return;
	}

	memcpy(&u, &v, sizeof(u));
	b[(*p)++] = (uint8_t)(u & 0xFF);
	b[(*p)++] = (uint8_t)((u >> 8) & 0xFF);
	b[(*p)++] = (uint8_t)((u >> 16) & 0xFF);
	b[(*p)++] = (uint8_t)((u >> 24) & 0xFF);
}

void
mkvl_put_bytes(uint8_t *b, size_t *p, size_t cap, const void *s,
	size_t n, int *ok)
{
	if (*p + n > cap)
	{
		*ok = 0;
		return;
	}

	memcpy(b + *p, s, n);
	*p += n;
}

uint8_t
mkvl_get_u8(const uint8_t *b, size_t *p, size_t len, int *ok)
{
	if (*p + 1 > len)
	{
		*ok = 0;
		return 0;
	}

	return b[(*p)++];
}

uint16_t
mkvl_get_u16(const uint8_t *b, size_t *p, size_t len, int *ok)
{
	uint16_t v;

	if (*p + 2 > len)
	{
		*ok = 0;
		return 0;
	}

	v = (uint16_t)b[*p] | ((uint16_t)b[*p + 1] << 8);
	*p += 2;
	return v;
}

float
mkvl_get_f32(const uint8_t *b, size_t *p, size_t len, int *ok)
{
	uint32_t u;
	float v;

	if (*p + 4 > len)
	{
		*ok = 0;
		return 0.0f;
	}

	u = (uint32_t)b[*p] | ((uint32_t)b[*p + 1] << 8) |
		((uint32_t)b[*p + 2] << 16) | ((uint32_t)b[*p + 3] << 24);
	*p += 4;
	memcpy(&v, &u, sizeof(v));
	return v;
}

size_t
mkvl_payload_len(const mkvl_save_t *s)
{
	size_t i, maskbytes;

	if (!s || s->skill > 3 || s->map_id >= (uint8_t)mkvl_map_count)
	{
		return 0;
	}

	if (s->itemcount > MKVL_MAX_INVENTORY)
	{
		return 0;
	}

	if (!memchr(s->spawnpoint, 0, MKVL_SPAWNPOINT_LEN))
	{
		return 0;
	}

	maskbytes = ((size_t)s->entcount + 7) / 8;

	if ((s->moncount > 0) && !s->mons)
	{
		return 0;
	}

	if ((s->k2count > MKVL_MAX_K2) || ((s->k2count > 0) && !s->k2))
	{
		return 0;
	}

	if ((s->k5count > MKVL_MAX_K5) || ((s->k5count > 0) && !s->k5))
	{
		return 0;
	}

	if ((s->k6count > MKVL_MAX_K6) || ((s->k6count > 0) && !s->k6))
	{
		return 0;
	}

	if ((s->k7count > MKVL_MAX_K7) || ((s->k7count > 0) && !s->k7))
	{
		return 0;
	}

	if ((s->k8count > MKVL_MAX_K8) || ((s->k8count > 0) && !s->k8))
	{
		return 0;
	}

	if (s->k9count > MKVL_MAX_K9)
	{
		return 0;
	}

	if ((s->k9count > 0) && !s->k9)
	{
		return 0;
	}

	for (i = 0; i < s->k9count; i++)
	{
		const mkvl_k9_t *m = &s->k9[i];

		if (!memchr(m->target, 0, sizeof(m->target)) ||
			!memchr(m->killtarget, 0, sizeof(m->killtarget)) ||
			!memchr(m->message, 0, sizeof(m->message)) ||
			(m->target[0] == 0))
		{
			return 0;
		}
	}

	if ((s->k10count > MKVL_MAX_K10) ||
		((s->k10count > 0) && !s->k10))
	{
		return 0;
	}

	if ((s->k11count > MKVL_MAX_K11) ||
		((s->k11count > 0) && !s->k11))
	{
		return 0;
	}

	for (i = 0; i < s->k11count; i++)
	{
		if ((s->k11[i].len >= MKVL_K11_TEXT) ||
			(s->k11[i].text[s->k11[i].len] != 0))
		{
			return 0;
		}
	}

	if ((s->k12count > MKVL_MAX_K12) ||
		((s->k12count > 0) && !s->k12))
	{
		return 0;
	}

	for (i = 0; i < s->k12count; i++)
	{
		if (!memchr(s->k12[i].target, 0, sizeof(s->k12[i].target)) ||
			(s->k12[i].target[0] == 0))
		{
			return 0;
		}
	}

	if (((s->k13count > MKVL_MAX_K13) || ((s->k13count > 0) && !s->k13)) ||
		((s->k14count > MKVL_MAX_K14) || ((s->k14count > 0) && !s->k14)) ||
		((s->k15count > MKVL_MAX_K15) || ((s->k15count > 0) && !s->k15)) ||
		((s->k16count > MKVL_MAX_K16) || ((s->k16count > 0) && !s->k16)) ||
		((s->k17count > MKVL_MAX_K17) || ((s->k17count > 0) && !s->k17)) ||
		((s->k18count > MKVL_MAX_K18) || ((s->k18count > 0) && !s->k18)) ||
		((s->k19count > MKVL_MAX_K19) || ((s->k19count > 0) && !s->k19)) ||
		((s->k20count > MKVL_MAX_K20) || ((s->k20count > 0) && !s->k20)) ||
		((s->k21count > MKVL_MAX_K21) || ((s->k21count > 0) && !s->k21)))
	{
		return 0;
	}

	return MKVL_BASE_SIZE + (size_t)s->itemcount * 2 + 2 +
		(size_t)s->moncount * MKVL_MONREC_SIZE + 2 + maskbytes + 2 +
		(size_t)s->k2count * MKVL_K2REC_SIZE + 2 +
		(size_t)s->k5count * MKVL_K5REC_SIZE + MKVL_PLAYER_SIZE +
		MKVL_CAP_COUNT * 2 + 4 + 2 +
		(size_t)s->k6count * MKVL_K6REC_SIZE + 2 +
		(size_t)s->k7count * MKVL_K7REC_SIZE + 2 +
		2 + (size_t)s->k8count * MKVL_K8REC_SIZE + 2 +
		(size_t)s->k9count * MKVL_K9REC_SIZE + 2 +
		(size_t)s->k10count * MKVL_K10REC_SIZE + 2 +
		(size_t)s->k11count * MKVL_K11REC_SIZE + 2 +
		(size_t)s->k12count * MKVL_K12REC_SIZE + 2 +
		(size_t)s->k13count * MKVL_K13REC_SIZE + 2 +
		(size_t)s->k14count * MKVL_K14REC_SIZE + 2 +
		(size_t)s->k15count * MKVL_K15REC_SIZE + 2 +
		(size_t)s->k16count * MKVL_K16REC_SIZE + 2 +
		(size_t)s->k17count * MKVL_K17REC_SIZE + 2 +
		(size_t)s->k18count * MKVL_K18REC_SIZE + 2 +
		(size_t)s->k19count * MKVL_K19REC_SIZE + 2 +
		(size_t)s->k20count * MKVL_K20REC_SIZE + 2 +
		(size_t)s->k21count * MKVL_K21REC_SIZE;
}

size_t
mkvl_build(uint8_t *buf, size_t cap, const mkvl_save_t *s)
{
	size_t pos = 0, crcpos;
	size_t i, maskbytes;
	size_t payload_len;
	int ok = 1;
	uint16_t crc;

	payload_len = mkvl_payload_len(s);

	if (!buf || (payload_len == 0) || (cap < payload_len))
	{
		return 0;
	}

	mkvl_put_u8(buf, &pos, cap, MKVL_MAGIC_0, &ok);
	mkvl_put_u8(buf, &pos, cap, MKVL_MAGIC_1, &ok);
	mkvl_put_u8(buf, &pos, cap, MKVL_MAGIC_2, &ok);
	mkvl_put_u8(buf, &pos, cap, MKVL_MAGIC_3, &ok);
	mkvl_put_u8(buf, &pos, cap, MKVL_VERSION, &ok);
	crcpos = pos;
	mkvl_put_u16(buf, &pos, cap, 0, &ok);	/* hueco del Fletcher */
	mkvl_put_u8(buf, &pos, cap, s->skill, &ok);
	mkvl_put_u8(buf, &pos, cap, s->map_id, &ok);
	mkvl_put_u8(buf, &pos, cap, s->serverflags, &ok);
	mkvl_put_u8(buf, &pos, cap, s->health, &ok);
	mkvl_put_u8(buf, &pos, cap, s->max_health, &ok);
	mkvl_put_u8(buf, &pos, cap, s->weapon, &ok);
	mkvl_put_u16(buf, &pos, cap, s->itemcount, &ok);
	mkvl_put_bytes(buf, &pos, cap, s->spawnpoint, MKVL_SPAWNPOINT_LEN, &ok);

	for (i = 0; i < s->itemcount; i++)
	{
		mkvl_put_u16(buf, &pos, cap, s->inventory[i], &ok);
	}

	mkvl_put_u16(buf, &pos, cap, s->moncount, &ok);

	for (i = 0; i < s->moncount; i++)
	{
		const mkvl_mon_t *m = &s->mons[i];

		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, m->cls, &ok);
		mkvl_put_u16(buf, &pos, cap, m->health, &ok);
		mkvl_put_f32(buf, &pos, cap, m->origin[0], &ok);
		mkvl_put_f32(buf, &pos, cap, m->origin[1], &ok);
		mkvl_put_f32(buf, &pos, cap, m->origin[2], &ok);
		mkvl_put_f32(buf, &pos, cap, m->yaw, &ok);
		mkvl_put_u8(buf, &pos, cap, m->mflags, &ok);
		mkvl_put_u16(buf, &pos, cap, m->frame, &ok);
		mkvl_put_u16(buf, &pos, cap, m->skin, &ok);
	}

	mkvl_put_u16(buf, &pos, cap, s->entcount, &ok);
	maskbytes = ((size_t)s->entcount + 7) / 8;

	if (maskbytes > 0 && !s->mask)
	{
		return 0;
	}

	mkvl_put_bytes(buf, &pos, cap, s->mask, maskbytes, &ok);
	mkvl_put_u16(buf, &pos, cap, s->k2count, &ok);

	for (i = 0; i < s->k2count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 2, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k2[i].spawn_idx, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k2[i].health, &ok);
	}

	mkvl_put_u16(buf, &pos, cap, s->k5count, &ok);

	for (i = 0; i < s->k5count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 5, &ok);
		mkvl_put_u8(buf, &pos, cap, s->k5[i].item, &ok);
		mkvl_put_f32(buf, &pos, cap, s->k5[i].origin[0], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k5[i].origin[1], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k5[i].origin[2], &ok);
	}

	mkvl_put_f32(buf, &pos, cap, s->porigin[0], &ok);
	mkvl_put_f32(buf, &pos, cap, s->porigin[1], &ok);
	mkvl_put_f32(buf, &pos, cap, s->porigin[2], &ok);
	mkvl_put_f32(buf, &pos, cap, s->pitch, &ok);
	mkvl_put_f32(buf, &pos, cap, s->yaw, &ok);
	mkvl_put_u8(buf, &pos, cap, s->pflags, &ok);

	for (i = 0; i < MKVL_CAP_COUNT; i++)
	{
		mkvl_put_u16(buf, &pos, cap, s->caps[i], &ok);
	}

	mkvl_put_u16(buf, &pos, cap, s->secrets, &ok);
	mkvl_put_u16(buf, &pos, cap, s->goals, &ok);

	mkvl_put_u16(buf, &pos, cap, s->k6count, &ok);

	for (i = 0; i < s->k6count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 6, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k6[i].spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, s->k6[i].flags, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k6[i].corner, &ok);
		mkvl_put_f32(buf, &pos, cap, s->k6[i].origin[0], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k6[i].origin[1], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k6[i].origin[2], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k6[i].waitleft, &ok);
	}

	mkvl_put_u16(buf, &pos, cap, s->k7count, &ok);

	for (i = 0; i < s->k7count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 7, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k7[i].spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, s->k7[i].dest, &ok);
		mkvl_put_f32(buf, &pos, cap, s->k7[i].origin[0], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k7[i].origin[1], &ok);
		mkvl_put_f32(buf, &pos, cap, s->k7[i].origin[2], &ok);
	}

	/* kills last (optional tail: old saves end at k7) */
	mkvl_put_u16(buf, &pos, cap, s->kills, &ok);

	mkvl_put_u16(buf, &pos, cap, s->k8count, &ok);

	for (i = 0; i < s->k8count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 8, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k8[i].spawn_idx, &ok);
	}

	/* k9 (optional tail: old saves end at k8) */
	mkvl_put_u16(buf, &pos, cap, s->k9count, &ok);

	for (i = 0; i < s->k9count; i++)
	{
		const mkvl_k9_t *m = &s->k9[i];

		mkvl_put_u8(buf, &pos, cap, 9, &ok);
		mkvl_put_u8(buf, &pos, cap, m->actplayer, &ok);
		mkvl_put_bytes(buf, &pos, cap, m->target,
			sizeof(m->target), &ok);
		mkvl_put_bytes(buf, &pos, cap, m->killtarget,
			sizeof(m->killtarget), &ok);
		mkvl_put_bytes(buf, &pos, cap, m->message,
			sizeof(m->message), &ok);
		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
	}

	/* k10 toggles (optional tail: old saves end at k9) */
	mkvl_put_u16(buf, &pos, cap, s->k10count, &ok);

	for (i = 0; i < s->k10count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 10, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k10[i].spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, s->k10[i].state, &ok);
	}

	/* k11 light styles (optional tail: old saves end at k10).
	   Fixed stride: kind + style + len + 64 B NUL-padded text. */
	mkvl_put_u16(buf, &pos, cap, s->k11count, &ok);

	for (i = 0; i < s->k11count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 11, &ok);
		mkvl_put_u8(buf, &pos, cap, s->k11[i].style, &ok);
		mkvl_put_u8(buf, &pos, cap, s->k11[i].len, &ok);
		mkvl_put_bytes(buf, &pos, cap, s->k11[i].text,
			MKVL_K11_TEXT, &ok);
	}

	/* k12 compact delayed uses (optional tail: old saves end at k11) */
	mkvl_put_u16(buf, &pos, cap, s->k12count, &ok);

	for (i = 0; i < s->k12count; i++)
	{
		const mkvl_k12_t *m = &s->k12[i];

		mkvl_put_u8(buf, &pos, cap, 12, &ok);
		mkvl_put_u8(buf, &pos, cap, m->actplayer, &ok);
		mkvl_put_bytes(buf, &pos, cap, m->target,
			sizeof(m->target), &ok);
		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
	}

	/* k13 active viper bombs (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k13count, &ok);

	for (i = 0; i < s->k13count; i++)
	{
		const mkvl_k13_t *m = &s->k13[i];
		int k;

		mkvl_put_u8(buf, &pos, cap, 13, &ok);
		mkvl_put_u8(buf, &pos, cap, m->actplayer, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);

		for (k = 0; k < 3; k++)
		{
			mkvl_put_f32(buf, &pos, cap, m->origin[k], &ok);
		}

		for (k = 0; k < 3; k++)
		{
			mkvl_put_f32(buf, &pos, cap, m->velocity[k], &ok);
		}

		for (k = 0; k < 3; k++)
		{
			mkvl_put_f32(buf, &pos, cap, m->dir[k], &ok);
		}

		mkvl_put_f32(buf, &pos, cap, m->phase, &ok);
	}

	/* k14 func_clock state (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k14count, &ok);

	for (i = 0; i < s->k14count; i++)
	{
		const mkvl_k14_t *m = &s->k14[i];

		mkvl_put_u8(buf, &pos, cap, 14, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, m->flags, &ok);
		mkvl_put_u16(buf, &pos, cap, m->health, &ok);
		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
	}

	/* k15 target_character frames (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k15count, &ok);

	for (i = 0; i < s->k15count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 15, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k15[i].spawn_idx, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k15[i].frame, &ok);
	}

	/* k16 func_killbox count (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k16count, &ok);

	for (i = 0; i < s->k16count; i++)
	{
		mkvl_put_u8(buf, &pos, cap, 16, &ok);
		mkvl_put_u16(buf, &pos, cap, s->k16[i].spawn_idx, &ok);
		mkvl_put_u16(buf, &pos, cap, (uint16_t)s->k16[i].count, &ok);
	}

	/* k17 target_lightramp movedir (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k17count, &ok);

	for (i = 0; i < s->k17count; i++)
	{
		const mkvl_k17_t *m = &s->k17[i];
		int k;

		mkvl_put_u8(buf, &pos, cap, 17, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);

		for (k = 0; k < 3; k++)
		{
			mkvl_put_f32(buf, &pos, cap, m->movedir[k], &ok);
		}
	}

	/* k18 animated props (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k18count, &ok);

	for (i = 0; i < s->k18count; i++)
	{
		const mkvl_k18_t *m = &s->k18[i];

		mkvl_put_u8(buf, &pos, cap, 18, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, m->flags, &ok);
		mkvl_put_u16(buf, &pos, cap, m->frame, &ok);
		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
	}

	/* k19 monster_commander_body (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k19count, &ok);

	for (i = 0; i < s->k19count; i++)
	{
		const mkvl_k19_t *m = &s->k19[i];
		int k;

		mkvl_put_u8(buf, &pos, cap, 19, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, m->flags, &ok);
		mkvl_put_u16(buf, &pos, cap, m->frame, &ok);

		for (k = 0; k < 3; k++)
		{
			mkvl_put_f32(buf, &pos, cap, m->origin[k], &ok);
		}

		for (k = 0; k < 3; k++)
		{
			mkvl_put_f32(buf, &pos, cap, m->velocity[k], &ok);
		}

		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
	}

	/* k20 pending target_explosion (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k20count, &ok);

	for (i = 0; i < s->k20count; i++)
	{
		const mkvl_k20_t *m = &s->k20[i];

		mkvl_put_u8(buf, &pos, cap, 20, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, m->actplayer, &ok);
		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
	}

	/* k21 active target_earthquake (optional tail) */
	mkvl_put_u16(buf, &pos, cap, s->k21count, &ok);

	for (i = 0; i < s->k21count; i++)
	{
		const mkvl_k21_t *m = &s->k21[i];

		mkvl_put_u8(buf, &pos, cap, 21, &ok);
		mkvl_put_u16(buf, &pos, cap, m->spawn_idx, &ok);
		mkvl_put_u8(buf, &pos, cap, m->actplayer, &ok);
		mkvl_put_f32(buf, &pos, cap, m->waitleft, &ok);
		mkvl_put_f32(buf, &pos, cap, m->midleft, &ok);
	}

	if (!ok)
	{
		return 0;
	}

	crc = mkvl_fletcher16(buf + crcpos + 2, pos - crcpos - 2);
	buf[crcpos] = (uint8_t)(crc & 0xFF);
	buf[crcpos + 1] = (uint8_t)((crc >> 8) & 0xFF);

	return pos;
}

int
mkvl_parse(const uint8_t *buf, size_t len, mkvl_save_t *s)
{
	size_t pos = 0, i, maskbytes;
	int ok = 1;
	uint16_t want, got;
	uint8_t m0, m1, m2, m3, ver;

	if (!buf || !s || len < MKVL_BASE_SIZE)
	{
		return -1;
	}

	/* Optional tails may be absent; zero so callers never see uninitialized
	   counts/pointers (e.g. k6count/k7count on old-format payloads). */
	memset(s, 0, sizeof(*s));

	m0 = mkvl_get_u8(buf, &pos, len, &ok);
	m1 = mkvl_get_u8(buf, &pos, len, &ok);
	m2 = mkvl_get_u8(buf, &pos, len, &ok);
	m3 = mkvl_get_u8(buf, &pos, len, &ok);

	if (!ok || m0 != MKVL_MAGIC_0 || m1 != MKVL_MAGIC_1 ||
		m2 != MKVL_MAGIC_2 || m3 != MKVL_MAGIC_3)
	{
		return -2;
	}

	ver = mkvl_get_u8(buf, &pos, len, &ok);

	if (!ok || ver != MKVL_VERSION)
	{
		return -3;
	}

	want = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok)
	{
		return -4;
	}

	got = mkvl_fletcher16(buf + pos, len - pos);

	if (got != want)
	{
		return -5;
	}

	/* From here on the internal pointers reference the buffer. */
	s->skill = mkvl_get_u8(buf, &pos, len, &ok);
	s->map_id = mkvl_get_u8(buf, &pos, len, &ok);
	s->serverflags = mkvl_get_u8(buf, &pos, len, &ok);
	s->health = mkvl_get_u8(buf, &pos, len, &ok);
	s->max_health = mkvl_get_u8(buf, &pos, len, &ok);
	s->weapon = mkvl_get_u8(buf, &pos, len, &ok);
	s->itemcount = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || s->skill > 3 || s->itemcount > MKVL_MAX_INVENTORY ||
		s->map_id >= (uint8_t)mkvl_map_count)
	{
		return -6;
	}

	if (pos + MKVL_SPAWNPOINT_LEN > len)
	{
		return -7;
	}

	memcpy(s->spawnpoint, buf + pos, MKVL_SPAWNPOINT_LEN);
	pos += MKVL_SPAWNPOINT_LEN;
	s->spawnpoint[MKVL_SPAWNPOINT_LEN - 1] = '\0';

	if (pos + (size_t)s->itemcount * 2 > len)
	{
		return -8;
	}

	for (i = 0; i < s->itemcount; i++)
	{
		s->inventory[i] = mkvl_get_u16(buf, &pos, len, &ok);
	}

	s->moncount = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || pos + (size_t)s->moncount * MKVL_MONREC_SIZE > len)
	{
		return -9;
	}

	/* Raw records: packed wire bytes, NOT structs. The cast below
	   only carries the buffer address: field access MUST go through
	   mkvl_decode_mon / mkvl_decode_k9 / cursor reads with
	   MKVL_*REC_SIZE strides. Direct s->mons[i].health dereference
	   would misread (struct padding: sizeof(mkvl_mon_t) !=
	   MKVL_MONREC_SIZE, same for mkvl_k9_t) and fault unaligned
	   on SH-4. The lab only validates lengths. */
	s->mons = (const mkvl_mon_t *)(const void *)(buf + pos);
	pos += (size_t)s->moncount * MKVL_MONREC_SIZE;

	s->entcount = mkvl_get_u16(buf, &pos, len, &ok);
	maskbytes = ((size_t)s->entcount + 7) / 8;

	if (!ok || pos + maskbytes > len)
	{
		return -10;
	}

	s->mask = maskbytes ? buf + pos : NULL;
	pos += maskbytes;

	s->k2count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k2count > MKVL_MAX_K2) ||
		pos + (size_t)s->k2count * MKVL_K2REC_SIZE > len)
	{
		return -11;
	}

	s->k2 = (const mkvl_k2_t *)(const void *)(buf + pos);
	pos += (size_t)s->k2count * MKVL_K2REC_SIZE;

	s->k5count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k5count > MKVL_MAX_K5) ||
		pos + (size_t)s->k5count * MKVL_K5REC_SIZE > len)
	{
		return -12;
	}

	s->k5 = (const mkvl_k5_t *)(const void *)(buf + pos);
	pos += (size_t)s->k5count * MKVL_K5REC_SIZE;

	if (pos + MKVL_PLAYER_SIZE > len)
	{
		return -13;
	}

	s->porigin[0] = mkvl_get_f32(buf, &pos, len, &ok);
	s->porigin[1] = mkvl_get_f32(buf, &pos, len, &ok);
	s->porigin[2] = mkvl_get_f32(buf, &pos, len, &ok);
	s->pitch = mkvl_get_f32(buf, &pos, len, &ok);
	s->yaw = mkvl_get_f32(buf, &pos, len, &ok);
	s->pflags = mkvl_get_u8(buf, &pos, len, &ok);

	if (!ok)
	{
		return -14;
	}

	/* tolerant tail: missing in old saves -> defaults */
	s->has_caps = 0;
	s->has_stats = 0;
	s->has_kills = 0;
	s->kills = 0;
	s->k8count = 0;
	s->k8 = NULL;

	if (pos == len)
	{
		memcpy(s->caps, mkvl_cap_defaults, sizeof(s->caps));
		s->secrets = 0;
		s->goals = 0;
		return 0;
	}

	if (pos + MKVL_CAP_COUNT * 2 > len)
	{
		return -15;
	}

	for (i = 0; i < MKVL_CAP_COUNT; i++)
	{
		s->caps[i] = mkvl_get_u16(buf, &pos, len, &ok);
	}

	if (!ok)
	{
		return -16;
	}

	s->has_caps = 1;

	/* stats opcionales (saves viejos con caps terminan acá) */
	if (pos == len)
	{
		s->secrets = 0;
		s->goals = 0;
		s->has_stats = 0;
		return 0;
	}

	if (pos + 4 > len)
	{
		return -17;
	}

	s->secrets = mkvl_get_u16(buf, &pos, len, &ok);
	s->goals = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok)
	{
		return -18;
	}

	s->has_stats = 1;
	s->k6count = 0;
	s->k6 = NULL;

	if (pos == len)
	{
		return 0;	/* save viejo sin k6 */
	}

	s->k6count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k6count > MKVL_MAX_K6) ||
		pos + (size_t)s->k6count * MKVL_K6REC_SIZE > len)
	{
		return -19;
	}

	s->k6 = (const mkvl_k6_t *)(const void *)(buf + pos);
	pos += (size_t)s->k6count * MKVL_K6REC_SIZE;

	s->k7count = 0;
	s->k7 = NULL;

	if (pos == len)
	{
		return 0;	/* save viejo sin k7 */
	}

	s->k7count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k7count > MKVL_MAX_K7) ||
		pos + (size_t)s->k7count * MKVL_K7REC_SIZE > len)
	{
		return -21;
	}

	s->k7 = (const mkvl_k7_t *)(const void *)(buf + pos);
	pos += (size_t)s->k7count * MKVL_K7REC_SIZE;

	/* kills (optional tail: old saves end at k7) */
	s->has_kills = 0;
	s->kills = 0;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -23;
	}

	s->kills = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok)
	{
		return -23;
	}

	s->has_kills = 1;

	/* k8 (optional tail: missing in old saves) */
	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -24;
	}

	s->k8count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k8count > MKVL_MAX_K8) ||
		pos + (size_t)s->k8count * MKVL_K8REC_SIZE > len)
	{
		return -24;
	}

	s->k8 = (const mkvl_k8_t *)(const void *)(buf + pos);
	pos += (size_t)s->k8count * MKVL_K8REC_SIZE;

	/* k9 (optional tail: missing in old saves) */
	s->k9count = 0;
	s->k9 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -25;
	}

	s->k9count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k9count > MKVL_MAX_K9) ||
		pos + (size_t)s->k9count * MKVL_K9REC_SIZE > len)
	{
		return -25;
	}

	s->k9 = (const mkvl_k9_t *)(const void *)(buf + pos);
	pos += (size_t)s->k9count * MKVL_K9REC_SIZE;

	/* k10 toggles (optional tail: missing in old saves) */
	s->k10count = 0;
	s->k10 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -26;
	}

	s->k10count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k10count > MKVL_MAX_K10) ||
		pos + (size_t)s->k10count * MKVL_K10REC_SIZE > len)
	{
		return -26;
	}

	s->k10 = (const mkvl_k10_t *)(const void *)(buf + pos);
	pos += (size_t)s->k10count * MKVL_K10REC_SIZE;

	/* k11 light styles (optional tail: missing in old saves).
	   Fixed stride records (kind u8 + style u8 + len u8 +
	   64 B NUL-padded text): aliasing parse like the rest. */
	s->k11count = 0;
	s->k11 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -27;
	}

	s->k11count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || s->k11count > MKVL_MAX_K11 ||
		pos + (size_t)s->k11count * MKVL_K11REC_SIZE > len)
	{
		return -27;
	}

	s->k11 = (const mkvl_k11_t *)(const void *)(buf + pos);
	pos += (size_t)s->k11count * MKVL_K11REC_SIZE;

	/* k12 compact delayed uses (optional tail: missing in old saves) */
	s->k12count = 0;
	s->k12 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -28;
	}

	s->k12count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k12count > MKVL_MAX_K12) ||
		pos + (size_t)s->k12count * MKVL_K12REC_SIZE > len)
	{
		return -28;
	}

	s->k12 = (const mkvl_k12_t *)(const void *)(buf + pos);
	pos += (size_t)s->k12count * MKVL_K12REC_SIZE;

	/* k13 active viper bombs (optional tail: missing in old saves) */
	s->k13count = 0;
	s->k13 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -29;
	}

	s->k13count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k13count > MKVL_MAX_K13) ||
		pos + (size_t)s->k13count * MKVL_K13REC_SIZE > len)
	{
		return -29;
	}

	s->k13 = (const mkvl_k13_t *)(const void *)(buf + pos);
	pos += (size_t)s->k13count * MKVL_K13REC_SIZE;

	/* k14 func_clock (optional tail: missing in old saves) */
	s->k14count = 0;
	s->k14 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -30;
	}

	s->k14count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k14count > MKVL_MAX_K14) ||
		pos + (size_t)s->k14count * MKVL_K14REC_SIZE > len)
	{
		return -30;
	}

	s->k14 = (const mkvl_k14_t *)(const void *)(buf + pos);
	pos += (size_t)s->k14count * MKVL_K14REC_SIZE;

	/* k15 target_character frames (optional tail: missing in old saves) */
	s->k15count = 0;
	s->k15 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -31;
	}

	s->k15count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k15count > MKVL_MAX_K15) ||
		pos + (size_t)s->k15count * MKVL_K15REC_SIZE > len)
	{
		return -31;
	}

	s->k15 = (const mkvl_k15_t *)(const void *)(buf + pos);
	pos += (size_t)s->k15count * MKVL_K15REC_SIZE;

	/* k16 func_killbox count (optional tail: missing in old saves) */
	s->k16count = 0;
	s->k16 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -32;
	}

	s->k16count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k16count > MKVL_MAX_K16) ||
		pos + (size_t)s->k16count * MKVL_K16REC_SIZE > len)
	{
		return -32;
	}

	s->k16 = (const mkvl_k16_t *)(const void *)(buf + pos);
	pos += (size_t)s->k16count * MKVL_K16REC_SIZE;

	/* k17 target_lightramp movedir (optional tail) */
	s->k17count = 0;
	s->k17 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -33;
	}

	s->k17count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k17count > MKVL_MAX_K17) ||
		pos + (size_t)s->k17count * MKVL_K17REC_SIZE > len)
	{
		return -33;
	}

	s->k17 = (const mkvl_k17_t *)(const void *)(buf + pos);
	pos += (size_t)s->k17count * MKVL_K17REC_SIZE;

	/* k18 animated props (optional tail) */
	s->k18count = 0;
	s->k18 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -34;
	}

	s->k18count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k18count > MKVL_MAX_K18) ||
		pos + (size_t)s->k18count * MKVL_K18REC_SIZE > len)
	{
		return -34;
	}

	s->k18 = (const mkvl_k18_t *)(const void *)(buf + pos);
	pos += (size_t)s->k18count * MKVL_K18REC_SIZE;

	/* k19 monster_commander_body (optional tail) */
	s->k19count = 0;
	s->k19 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -35;
	}

	s->k19count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k19count > MKVL_MAX_K19) ||
		pos + (size_t)s->k19count * MKVL_K19REC_SIZE > len)
	{
		return -35;
	}

	s->k19 = (const mkvl_k19_t *)(const void *)(buf + pos);
	pos += (size_t)s->k19count * MKVL_K19REC_SIZE;

	/* k20 pending target_explosion (optional tail) */
	s->k20count = 0;
	s->k20 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -36;
	}

	s->k20count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k20count > MKVL_MAX_K20) ||
		pos + (size_t)s->k20count * MKVL_K20REC_SIZE > len)
	{
		return -36;
	}

	s->k20 = (const mkvl_k20_t *)(const void *)(buf + pos);
	pos += (size_t)s->k20count * MKVL_K20REC_SIZE;

	/* k21 active target_earthquake (optional tail) */
	s->k21count = 0;
	s->k21 = NULL;

	if (pos == len)
	{
		return 0;
	}

	if (pos + 2 > len)
	{
		return -37;
	}

	s->k21count = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok || (s->k21count > MKVL_MAX_K21) ||
		pos + (size_t)s->k21count * MKVL_K21REC_SIZE > len)
	{
		return -37;
	}

	s->k21 = (const mkvl_k21_t *)(const void *)(buf + pos);
	pos += (size_t)s->k21count * MKVL_K21REC_SIZE;

	if (pos != len)
	{
		return -37;
	}

	return 0;
}

void
mkvl_decode_mon(const uint8_t *rec, mkvl_mon_t *m)
{
	size_t pos = 0;
	int ok = 1;

	if (!rec || !m)
	{
		return;
	}

	m->spawn_idx = mkvl_get_u16(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->cls = rec[2];
	pos = 3;
	m->health = mkvl_get_u16(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->origin[0] = mkvl_get_f32(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->origin[1] = mkvl_get_f32(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->origin[2] = mkvl_get_f32(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->yaw = mkvl_get_f32(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->mflags = rec[21];
	pos = 22;
	m->frame = mkvl_get_u16(rec, &pos, MKVL_MONREC_SIZE, &ok);
	m->skin = mkvl_get_u16(rec, &pos, MKVL_MONREC_SIZE, &ok);

	if (!ok)
	{
		memset(m, 0, sizeof(*m));
	}
}

void
mkvl_decode_k9(const uint8_t *rec, mkvl_k9_t *m)
{
	size_t pos = 0;
	int ok = 1;
	uint8_t kind;

	if (!rec || !m)
	{
		return;
	}

	memset(m, 0, sizeof(*m));

	kind = mkvl_get_u8(rec, &pos, MKVL_K9REC_SIZE, &ok);
	m->actplayer = mkvl_get_u8(rec, &pos, MKVL_K9REC_SIZE, &ok);

	if (!ok || (kind != 9))
	{
		memset(m, 0, sizeof(*m));
		return;
	}

	/* fixed-size nul-padded strings: memcpy is alignment-safe,
	   but the record is only valid with a nul inside each field */
	memcpy(m->target, rec + pos, 31);
	m->target[31] = 0;
	pos += 32;
	memcpy(m->killtarget, rec + pos, 31);
	m->killtarget[31] = 0;
	pos += 32;
	memcpy(m->message, rec + pos, 127);
	m->message[127] = 0;
	pos += 128;

	if (!memchr(rec + 2, 0, 32) || !memchr(rec + 34, 0, 32) ||
		!memchr(rec + 66, 0, 128))
	{
		memset(m, 0, sizeof(*m));
		return;
	}

	m->waitleft = mkvl_get_f32(rec, &pos, MKVL_K9REC_SIZE, &ok);

	if (!ok || (pos != MKVL_K9REC_SIZE) || (m->target[0] == 0))
	{
		memset(m, 0, sizeof(*m));
	}
}

void
mkvl_decode_k12(const uint8_t *rec, mkvl_k12_t *m)
{
	size_t pos = 34;
	int ok = 1;

	if (!rec || !m)
	{
		return;
	}

	memset(m, 0, sizeof(*m));

	if ((rec[0] != 12) || !memchr(rec + 2, 0, 32) ||
		(rec[2] == 0))
	{
		return;
	}

	m->actplayer = rec[1];
	memcpy(m->target, rec + 2, sizeof(m->target));
	m->target[31] = 0;
	m->waitleft = mkvl_get_f32(rec, &pos, MKVL_K12REC_SIZE, &ok);

	if (!ok || (pos != MKVL_K12REC_SIZE) || (m->target[0] == 0))
	{
		memset(m, 0, sizeof(*m));
	}
}

size_t
mkvl_unit_len(const mkvl_unit_t *u)
{
	size_t total;
	int i;

	if (!u || u->nmaps == 0 || u->nmaps > MKLU_MAX_MAPS ||
		u->curmap >= u->nmaps)
	{
		return 0;
	}

	total = MKLU_BASE_SIZE + u->nmaps + (size_t)u->nmaps * 2;

	for (i = 0; i < u->nmaps; i++)
	{
		if (!u->payloads[i] || u->lens[i] == 0)
		{
			return 0;
		}

		total += u->lens[i];
	}

	return total;
}

size_t
mkvl_unit_build(uint8_t *buf, size_t cap, const mkvl_unit_t *u)
{
	size_t pos = 0, crcpos;
	int ok = 1, i;
	uint16_t crc;

	if (!buf || mkvl_unit_len(u) == 0 || cap < mkvl_unit_len(u))
	{
		return 0;
	}

	mkvl_put_u8(buf, &pos, cap, MKLU_MAGIC_0, &ok);
	mkvl_put_u8(buf, &pos, cap, MKLU_MAGIC_1, &ok);
	mkvl_put_u8(buf, &pos, cap, MKLU_MAGIC_2, &ok);
	mkvl_put_u8(buf, &pos, cap, MKLU_MAGIC_3, &ok);
	mkvl_put_u8(buf, &pos, cap, MKLU_VERSION, &ok);
	crcpos = pos;
	mkvl_put_u16(buf, &pos, cap, 0, &ok);
	mkvl_put_u8(buf, &pos, cap, u->skill, &ok);
	mkvl_put_u8(buf, &pos, cap, u->serverflags, &ok);
	mkvl_put_u8(buf, &pos, cap, u->nmaps, &ok);
	mkvl_put_u8(buf, &pos, cap, u->curmap, &ok);

	for (i = 0; i < u->nmaps; i++)
	{
		mkvl_put_u8(buf, &pos, cap, u->map_ids[i], &ok);
	}

	for (i = 0; i < u->nmaps; i++)
	{
		mkvl_put_u16(buf, &pos, cap, u->lens[i], &ok);
	}

	for (i = 0; i < u->nmaps; i++)
	{
		mkvl_put_bytes(buf, &pos, cap, u->payloads[i], u->lens[i], &ok);
	}

	if (!ok)
	{
		return 0;
	}

	crc = mkvl_fletcher16(buf + crcpos + 2, pos - crcpos - 2);
	buf[crcpos] = (uint8_t)(crc & 0xFF);
	buf[crcpos + 1] = (uint8_t)((crc >> 8) & 0xFF);

	return pos;
}

int
mkvl_unit_parse(const uint8_t *buf, size_t len, mkvl_unit_t *u)
{
	size_t pos = 0;
	int ok = 1, i;
	uint16_t want, got;
	uint8_t m0, m1, m2, m3, ver;

	if (!buf || !u || len < MKLU_BASE_SIZE + 1 + 2)
	{
		return -1;
	}

	m0 = mkvl_get_u8(buf, &pos, len, &ok);
	m1 = mkvl_get_u8(buf, &pos, len, &ok);
	m2 = mkvl_get_u8(buf, &pos, len, &ok);
	m3 = mkvl_get_u8(buf, &pos, len, &ok);

	if (!ok || m0 != MKLU_MAGIC_0 || m1 != MKLU_MAGIC_1 ||
		m2 != MKLU_MAGIC_2 || m3 != MKLU_MAGIC_3)
	{
		return -2;
	}

	ver = mkvl_get_u8(buf, &pos, len, &ok);

	if (!ok || ver != MKLU_VERSION)
	{
		return -3;
	}

	want = mkvl_get_u16(buf, &pos, len, &ok);

	if (!ok)
	{
		return -4;
	}

	got = mkvl_fletcher16(buf + pos, len - pos);

	if (got != want)
	{
		return -5;
	}

	u->skill = mkvl_get_u8(buf, &pos, len, &ok);
	u->serverflags = mkvl_get_u8(buf, &pos, len, &ok);
	u->nmaps = mkvl_get_u8(buf, &pos, len, &ok);
	u->curmap = mkvl_get_u8(buf, &pos, len, &ok);

	if (!ok || u->nmaps == 0 || u->nmaps > MKLU_MAX_MAPS ||
		u->curmap >= u->nmaps)
	{
		return -6;
	}

	if (pos + u->nmaps + (size_t)u->nmaps * 2 > len)
	{
		return -7;
	}

	for (i = 0; i < u->nmaps; i++)
	{
		u->map_ids[i] = mkvl_get_u8(buf, &pos, len, &ok);
	}

	for (i = 0; i < u->nmaps; i++)
	{
		u->lens[i] = mkvl_get_u16(buf, &pos, len, &ok);
	}

	if (!ok)
	{
		return -8;
	}

	for (i = 0; i < u->nmaps; i++)
	{
		if (pos + u->lens[i] > len)
		{
			return -9;
		}

		u->payloads[i] = buf + pos;
		pos += u->lens[i];
	}

	if (pos != len)
	{
		return -10;
	}

	return 0;
}
