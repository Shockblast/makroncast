/*
 * Copyright (C) 2026 Makroncast
 *
 * VMU save format (MKV1) shared definitions.
 *
 * Plain C, no engine dependencies: includable from game, server and
 * tools on every platform. All multibyte fields are little-endian
 * and must be read/written with the vmu_put_/vmu_get_ helpers
 * (never by dereferencing a struct: offsets are not naturally
 * aligned, which is UB on SH-4).
 *
 * Layout (byte offsets):
 *   0   magic[4]      "MKV1"
 *   4   version u8    (= VMU_VERSION)
 *   5   crc u16 LE    Fletcher-16 of bytes [7..len)
 *   7   flags u8      skill in bits 0-1
 *   8   map_id u8     index into vmu_map_names[]
 *   9   serverflags u8 (SFL_CROSS_TRIGGER_MASK)
 *  10   health u8
 *  11   max_health u8
 *  12   weapon u8     ITEM_INDEX(pers.weapon), 0 if none
 *  13   itemcount u16 LE (entries of inventory that follow)
 *  15   spawnpoint[64]
 *  79   inventory u16[itemcount] LE
 *  ..   moncount u16 LE + 22 B records:
 *         spawn_idx u16, cls u8, health u16, origin 3xf32, yaw f32,
 *         mflags u8 (bit0 = aggro)
 *         cls = 0 → normal lump spawn (spawn_idx valid);
 *         cls = type_id + 1 → spawner-spawned escape
 *         (spawn_idx must be 0xFFFF, type from vmu_monster_names[])
 *  ..   entcount u16 LE + ceil(entcount/8) mask bytes
 *         bit i = spawn-lump entity i consumed/in alternate state
 *  ..   k2count u16 LE + 7 B records (kind u8=2, idx u16, health u16):
 *         damaged-but-alive walls/explosives
 *  ..   k5count u16 LE + 14 B records (kind u8=5, item u8, origin 3xf32):
 *         player-dropped items (no spawn index)
 *  ..   player: origin 3xf32 + view pitch,yaw 2xf32 + pflags u8
 *         (bit0 = onground at save, bit1 = exact-respawn allowed)
 */

#ifndef MK_VMU_H
#define MK_VMU_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define VMU_MAGIC_0 'M'
#define VMU_MAGIC_1 'K'
#define VMU_MAGIC_2 'V'
#define VMU_MAGIC_3 '1'
#define VMU_VERSION 7

/* MKQ2_SYS: global campaign file (magic "MKS1", ver 1). Payload:
   [M K S 1][ver u8][flags u8][0 0]. Bit 0 of flags = finished
   (set on gameplay exit from boss2, cleared on new game/load). */

/* v7 unit container: v6 payload (512-padded, CRC intact) + trail
   section + 4-byte footer. Trail covers the live unit only; worst
   unit is 6 maps, so the trail never exceeds that. Stash entries
   are bit-exact v6 payloads (own CRC each). */
#define VMU_TRAIL_MAX 6
#define VMU_UNIT_MAX 16384
#define VMU_TRAIL_MAGIC_0 'U'
#define VMU_TRAIL_MAGIC_1 'T'

/* VMS save icon: m_cursor rotation frames (32x32 4bpp). One extra
   512 B block per frame on top of the 128 B VMS header. 3 frames is
   the practical BIOS cap (4-frame files show red-X); speed 8 matches
   the KOS vmu_pkg example. */
#define VMU_ICON_FRAMES 3
#define VMU_ICON_ANIM 8
#define VMU_ICON_BLOCKS(frames) (1 + (frames))

#define VMU_SPAWNPOINT_LEN 64
#define VMU_MAX_INVENTORY 256
#define VMU_MAX_PAYLOAD 4096
#define VMU_SPAWN_NONE 0xFFFFu

/* Fixed header size: 4 + 1 + 2 + 1 + 1 + 1 + 2 + 1 + 2 + 64 */
#define VMU_BASE_SIZE 79

/* Monster record / exception record / player tail sizes.
   Monster record v3: spawn_idx u16 + type u8 + health u16 +
   origin 3xf32 + yaw f32 + mflags u8 + frame u16 (24). */
#define VMU_MONREC_SIZE 24
#define VMU_K2REC_SIZE 5	/* kind u8 + spawn_idx u16 + health u16 */
#define VMU_K5REC_SIZE 14	/* kind u8 + item u8 + origin 3xf32 */
#define VMU_PLAYER_SIZE 21
#define VMU_TRAINREC_SIZE 27	/* lump u16 + origin 3xf32 + dest 3xf32 + stopped u8 */
#define VMU_MOVREC_SIZE 15	/* lump u16 + dir u8 (1 = toward end) + origin 3xf32 */
#define VMU_LASERREC_SIZE 3	/* lump u16 + on u8 */

/* spawn_idx escape marker for spawner-created monsters.
   The record carries the type in its cls byte (type_id + 1),
   so every monster record stays VMU_MONREC_SIZE bytes. */

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* little-endian cursor helpers (alignment-safe)                       */
/* ------------------------------------------------------------------ */

static inline void
vmu_put_u8(uint8_t *buf, size_t *pos, size_t cap, uint8_t v, int *ok)
{
	if (*pos + 1 > cap)
	{
		*ok = 0;
		return;
	}

	buf[(*pos)++] = v;
}

static inline void
vmu_put_u16(uint8_t *buf, size_t *pos, size_t cap, uint16_t v, int *ok)
{
	if (*pos + 2 > cap)
	{
		*ok = 0;
		return;
	}

	buf[(*pos)++] = (uint8_t)(v & 0xFF);
	buf[(*pos)++] = (uint8_t)((v >> 8) & 0xFF);
}

static inline void
vmu_put_f32(uint8_t *buf, size_t *pos, size_t cap, float v, int *ok)
{
	uint32_t u;

	if (*pos + 4 > cap)
	{
		*ok = 0;
		return;
	}

	memcpy(&u, &v, sizeof(u));
	buf[(*pos)++] = (uint8_t)(u & 0xFF);
	buf[(*pos)++] = (uint8_t)((u >> 8) & 0xFF);
	buf[(*pos)++] = (uint8_t)((u >> 16) & 0xFF);
	buf[(*pos)++] = (uint8_t)((u >> 24) & 0xFF);
}

static inline void
vmu_put_bytes(uint8_t *buf, size_t *pos, size_t cap, const void *src,
	size_t n, int *ok)
{
	if (*pos + n > cap)
	{
		*ok = 0;
		return;
	}

	memcpy(buf + *pos, src, n);
	*pos += n;
}

static inline uint8_t
vmu_get_u8(const uint8_t *buf, size_t *pos, size_t len, int *ok)
{
	uint8_t v;

	if (*pos + 1 > len)
	{
		*ok = 0;
		return 0;
	}

	v = buf[(*pos)++];
	return v;
}

static inline uint16_t
vmu_get_u16(const uint8_t *buf, size_t *pos, size_t len, int *ok)
{
	uint16_t v;

	if (*pos + 2 > len)
	{
		*ok = 0;
		return 0;
	}

	v = (uint16_t)buf[*pos] | ((uint16_t)buf[*pos + 1] << 8);
	*pos += 2;
	return v;
}

static inline float
vmu_get_f32(const uint8_t *buf, size_t *pos, size_t len, int *ok)
{
	uint32_t u;
	float v;

	if (*pos + 4 > len)
	{
		*ok = 0;
		return 0.0f;
	}

	u = (uint32_t)buf[*pos] | ((uint32_t)buf[*pos + 1] << 8) |
		((uint32_t)buf[*pos + 2] << 16) | ((uint32_t)buf[*pos + 3] << 24);
	*pos += 4;
	memcpy(&v, &u, sizeof(v));
	return v;
}

/* Section vectors: the standard way to move fixed u16 runs
   (caps, timers, counters). One bounds check for the whole run,
   same ok-flag convention as the scalar helpers. */
static inline void
vmu_put_u16v(uint8_t *buf, size_t *pos, size_t cap, const uint16_t *v,
	int n, int *ok)
{
	int i;

	if ((n < 0) || (*pos + (size_t)n * 2 > cap))
	{
		*ok = 0;
		return;
	}

	for (i = 0; i < n; i++)
	{
		buf[(*pos)++] = (uint8_t)(v[i] & 0xFF);
		buf[(*pos)++] = (uint8_t)((v[i] >> 8) & 0xFF);
	}
}

static inline void
vmu_get_u16v(const uint8_t *buf, size_t *pos, size_t len, uint16_t *v,
	int n, int *ok)
{
	int i;

	if ((n < 0) || (*pos + (size_t)n * 2 > len))
	{
		*ok = 0;
		return;
	}

	for (i = 0; i < n; i++)
	{
		v[i] = (uint16_t)buf[*pos] | ((uint16_t)buf[*pos + 1] << 8);
		*pos += 2;
	}
}

/* Fletcher-16 over arbitrary bytes (no tables, no heap) */
static inline uint16_t
vmu_fletcher16(const uint8_t *data, size_t len)
{
	uint16_t sum1 = 0;
	uint16_t sum2 = 0;
	size_t i;

	for (i = 0; i < len; i++)
	{
		sum1 = (uint16_t)((sum1 + data[i]) % 255);
		sum2 = (uint16_t)((sum2 + sum1) % 255);
	}

	return (uint16_t)((sum2 << 8) | sum1);
}

/* ------------------------------------------------------------------ */
/* canonical map table (order is stable: it defines map_id)            */
/* Defined once in common/vmu_tables.c (extern here so every TU       */
/* doesn't emit its own copy of the pointer arrays).                  */
/* ------------------------------------------------------------------ */

extern const char *const vmu_map_names[];

#define VMU_MAP_COUNT 39

static inline int
vmu_map_id(const char *mapname)
{
	int i;

	if (!mapname)
	{
		return -1;
	}

	for (i = 0; i < VMU_MAP_COUNT; i++)
	{
		if (strcmp(mapname, vmu_map_names[i]) == 0)
		{
			return i;
		}
	}

	return -1;
}

/* Monster classnames for spawner-spawned escape records.
   Order is stable: it defines the escape type byte.
   Defined once in common/vmu_tables.c. */
extern const char *const vmu_monster_names[];

#define VMU_MONSTER_COUNT 25

static inline int
vmu_monster_id(const char *classname)
{
	int i;

	if (!classname)
	{
		return -1;
	}

	for (i = 0; i < VMU_MONSTER_COUNT; i++)
	{
		if (strcmp(classname, vmu_monster_names[i]) == 0)
		{
			return i;
		}
	}

	return -1;
}

#ifdef __cplusplus
}
#endif

#endif /* MK_VMU_H */
