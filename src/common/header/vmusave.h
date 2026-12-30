/*
 * Makroncast - vmusave.h
 *
 * Copyright (C) 2026 Makroncast
 *
 * This file is part of Makroncast, a Dreamcast-focused fork of Yamagi
 * Quake II. It is distributed under the GNU General Public License,
 * version 2 or later; see LICENSE for details.
 */

/*
 * MKVL v1 container codec (from vmulab; libc only, no dependencies).
 * Shared by game, server and tools on every platform. All multibyte
 * fields are little-endian, read/written with the cursor helpers
 * (never dereference structs over the buffer: unaligned offsets
 * are UB on SH-4).
 */

#ifndef VMULAB_VMUSAVE_H
#define VMULAB_VMUSAVE_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MKVL_MAGIC_0 'M'
#define MKVL_MAGIC_1 'K'
#define MKVL_MAGIC_2 'V'
#define MKVL_MAGIC_3 'L'
#define MKVL_VERSION 2

#define MKVL_SPAWNPOINT_LEN 64
#define MKVL_MAX_INVENTORY 256
/* Per-map payload ceiling (8 KB): the security supertank event peaks
   near 4 KB (full k9 alone is 16x198 B), so 4 KB fails legit gameplay.
   Stash/file/parse paths already handle up to 2x via their own buffers;
   the audit/test buffers derive from here, so they match the real path.
   Unit budget still holds (worst unit grows ~2 KB, VMU file is 128 KB). */
#define MKVL_MAX_PAYLOAD 8192
#define MKVL_SPAWN_NONE 0xFFFFu
#define MKVL_MAX_UNIT_MAPS 8

/* Engine implementation tag (bump on behavior changes; printed by
   vmu_stat and vmu_check so saves/reports trace back to a binary). */
#define VMU_IMPL_VERSION 26

/* Fixed header: 4 + 1 + 2 + 1 + 1 + 1 + 2 + 1 + 2 + 64 */
#define MKVL_BASE_SIZE 79

#define MKVL_MONREC_SIZE 26	/* idx u16 + cls u8 + hp u16 + org 12 + yaw 4 + fl 1 + frame u16 + skin u16 */
#define MKVL_K2REC_SIZE 5	/* kind u8 + idx u16 + hp u16 */
/* Cap 24: absolute static max is 17 destructibles (command/waste2/waste3);
   k2 needs them damaged-not-destroyed at the same instant, so live peaks
   stay far below; 24 is cheap insurance (+40 B worst). */
#define MKVL_MAX_K2 24
#define MKVL_K5REC_SIZE 14	/* kind u8 + item u8 + org 12 */
/* Cap 48: map max is 32 monster-dropped items (city1, exact fit) plus
   room for player tosses on top. Each record is 14 B, worst +224 B. */
#define MKVL_MAX_K5 48
#define MKVL_K6REC_SIZE 22	/* kind u8 + idx u16 + flags u8 + corner u16 + org 12 + waitleft 4 */
/* Cap 48: absolute static max is 40 trains/objects; only engaged ones
   ride along. */
#define MKVL_MAX_K6 48
#define MKVL_K7REC_SIZE 16	/* kind u8 + idx u16 + dest u8 + org 12 */
#define MKVL_MAX_K7 8
#define MKVL_K8REC_SIZE 3	/* kind u8 + idx u16 */
/* Cap 32: static max is 11 absent killtarget-freed lasers (jail1)
   plus revealed trigger-spawn items / killtarget-freed movers. */
#define MKVL_MAX_K8 32
/* k9 (pending DelayedUse): kind u8 + act u8 + target[32] +
   killtarget[32] + message[128] + waitleft f32. Fixed-size strings,
   nul-padded (over-long ones are never recorded). */
#define MKVL_K9REC_SIZE 198
#define MKVL_MAX_K9 16
#define MKVL_K10REC_SIZE 4	/* kind u8 + idx u16 + state u8 (toggles) */
/* Cap 512: absolute static max with switchable light states is 466
   (space; 267 targeted lights + timers/speakers/triggers). Each
   record is 4 B, worst +2048 B but real maps stay far below. */
#define MKVL_MAX_K10 512
/* k11 light-style record: kind u8 + style u8 + len u8 + text[64]
   (NUL-padded; fixed stride like every other tail). Cap 48: absolute
   static max is 31 dirtyable styles (hangar2); each record is 67 B,
   worst +1.1 KB over the old 32. */
#define MKVL_K11REC_SIZE 67
#define MKVL_K11_TEXT 64	/* text cap (incl. NUL) */
#define MKVL_MAX_K11 48
/* k12 compact delayed use (no killtarget/message): kind u8 + act u8 +
   target[32] + waitleft f32. Cap 96: security's laser relay loops
   (t181/t172/t130/t102) keep up to ~60 pending at once, far beyond
   the 16 complex k9 slots; simple ones ride here. */
#define MKVL_K12REC_SIZE 38
#define MKVL_MAX_K12 96
/* k13 active misc_viper_bomb: kind u8 + act u8 + idx u16 +
   origin[3] + velocity[3] + dir[3] + timestamp phase f32. */
#define MKVL_K13REC_SIZE 44
#define MKVL_MAX_K13 16
/* k14 func_clock state: kind u8 + idx u16 + flags u8 + health u16 +
   waitleft f32. flags: bit0 running, bit1 actplayer, bit2 use set. */
#define MKVL_K14REC_SIZE 10
#define MKVL_MAX_K14 16
/* k15 target_character frame: kind u8 + idx u16 + frame u16. */
#define MKVL_K15REC_SIZE 5
#define MKVL_MAX_K15 64
/* k16 func_killbox count: kind u8 + idx u16 + count i16. */
#define MKVL_K16REC_SIZE 5
#define MKVL_MAX_K16 16
/* k17 target_lightramp movedir: kind u8 + idx u16 + movedir[3] f32. */
#define MKVL_K17REC_SIZE 15
#define MKVL_MAX_K17 32
/* k18 animated prop (satellite/banner/easter): kind u8 + idx u16 +
   flags u8 (bit0 active) + frame u16 + waitleft f32. */
#define MKVL_K18REC_SIZE 10
#define MKVL_MAX_K18 64
/* k19 monster_commander_body: kind u8 + idx u16 + flags u8 +
   frame u16 + origin[3] + velocity[3] + waitleft f32.
   flags: bit0 drop pending, bit1 anim running, bit2 MOVETYPE_TOSS. */
#define MKVL_K19REC_SIZE 34
#define MKVL_MAX_K19 8
/* k20 pending delayed target_explosion: kind u8 + idx u16 + act u8 +
   waitleft f32. */
#define MKVL_K20REC_SIZE 8
#define MKVL_MAX_K20 96
/* k21 active target_earthquake: kind u8 + idx u16 + act u8 +
   waitleft f32 + midleft f32. */
#define MKVL_K21REC_SIZE 12
#define MKVL_MAX_K21 32
#define MKVL_PLAYER_SIZE 21	/* org 12 + pitch,yaw 8 + flags 1 */

/* pflags bits (player tail): zero size cost. */
#define MKVL_PFLAG_ONGROUND 1
#define MKVL_PFLAG_EXACT 2
#define MKVL_PFLAG_DUCKED 4
#define MKVL_PFLAG_GOD 8		/* testing: godmode */
#define MKVL_PFLAG_NOTARGET 16	/* testing: notarget */
#define MKVL_PFLAG_POWERARMOR 32	/* testing: protection */
#define MKVL_PFLAG_NOCLIP 64		/* testing: noclip */
#define MKVL_PFLAG_CHEATS (MKVL_PFLAG_GOD | MKVL_PFLAG_NOTARGET | \
	MKVL_PFLAG_POWERARMOR | MKVL_PFLAG_NOCLIP)

/* mflags bits */
#define MKVL_MFLAG_AGGRO 1	/* saw the player, hunts on load */
#define MKVL_MFLAG_DEAD 2	/* corpse: pose record, no AI */
#define MKVL_MFLAG_MIDDEATH 8	/* death anim still running: re-die on load */

/* Ammo caps (tail after the player; 6x u16 LE). Missing in old
   saves -> InitClientPersistant defaults. */
#define MKVL_CAP_COUNT 6

extern const uint16_t mkvl_cap_defaults[MKVL_CAP_COUNT];

/* VMS container (KOS): 128 B header + 512 B icon + 512-padded payload */
#define MKVL_VMS_HDR 128
#define MKVL_VMS_ICON 512
#define MKVL_VMS_BLOCK 512

/* Unit-save: 4 + 1 + 2 + 1 + 1 + 1 + 1 */
#define MKVL_UNIT_BASE 11

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------- */
/* The savable half of the world (codec input, live memory)            */
/* ---------------------------------------------------------------- */

typedef struct {
	uint16_t spawn_idx;	/* 0xFFFF = spawner escape */
	uint8_t cls;		/* 0 = lump; else type_id + 1 */
	uint16_t health;
	float origin[3];
	float yaw;
	uint8_t mflags;		/* bit0 = aggro, bit1 = corpse */
	uint16_t frame;
	uint16_t skin;
} mkvl_mon_t;

typedef struct {
	uint16_t spawn_idx;
	uint16_t health;	/* 0 < health < max */
} mkvl_k2_t;

typedef struct {
	uint8_t item;
	float origin[3];
} mkvl_k5_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t flags;		/* bit0 = waiting (think==train_next) */
	uint16_t corner;	/* lump idx of the target path_corner */
	float origin[3];
	float waitleft;		/* remaining dwell (waiting only) */
} mkvl_k6_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t dest;		/* 0 = start side, 1 = end side */
	float origin[3];	/* s.origin; s.angles for func_door_rotating */
} mkvl_k7_t;

typedef struct {
	uint16_t spawn_idx;	/* revealed trigger-spawn item, else armed trigger */
} mkvl_k8_t;

typedef struct {
	uint8_t actplayer;	/* 1 = activator was a client (restored as player) */
	char target[32];
	char killtarget[32];
	char message[128];
	float waitleft;	/* remaining delay */
} mkvl_k9_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t state;		/* 1 = on/running/sounding/armed */
} mkvl_k10_t;

typedef struct {
	uint8_t style;			/* light style 0-255 */
	uint8_t len;			/* bytes of live text (no NUL on wire) */
	char text[MKVL_K11_TEXT];	/* live CS_LIGHTS+style string */
} mkvl_k11_t;

typedef struct {
	uint8_t actplayer;	/* 1 = activator was a client */
	char target[32];
	float waitleft;		/* remaining delay */
} mkvl_k12_t;

typedef struct {
	uint8_t actplayer;
	uint16_t spawn_idx;
	float origin[3];
	float velocity[3];
	float dir[3];
	float phase;		/* timestamp - level.time, clamped [-1,0] */
} mkvl_k13_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t flags;		/* bit0 running, bit1 actplayer, bit2 use set */
	uint16_t health;
	float waitleft;
} mkvl_k14_t;

typedef struct {
	uint16_t spawn_idx;
	uint16_t frame;
} mkvl_k15_t;

typedef struct {
	uint16_t spawn_idx;
	int16_t count;
} mkvl_k16_t;

typedef struct {
	uint16_t spawn_idx;
	float movedir[3];
} mkvl_k17_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t flags;
	uint16_t frame;
	float waitleft;
} mkvl_k18_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t flags;
	uint16_t frame;
	float origin[3];
	float velocity[3];
	float waitleft;
} mkvl_k19_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t actplayer;
	float waitleft;
} mkvl_k20_t;

typedef struct {
	uint16_t spawn_idx;
	uint8_t actplayer;
	float waitleft;
	float midleft;
} mkvl_k21_t;

typedef struct {
	uint8_t skill;
	uint8_t map_id;
	uint8_t serverflags;
	uint8_t health;
	uint8_t max_health;
	uint8_t weapon;
	uint16_t itemcount;
	char spawnpoint[MKVL_SPAWNPOINT_LEN];
	uint16_t inventory[MKVL_MAX_INVENTORY];
	uint16_t moncount;
	const mkvl_mon_t *mons;
	uint16_t entcount;
	const uint8_t *mask;	/* ceil(entcount/8) bytes */
	uint16_t k2count;
	const mkvl_k2_t *k2;
	uint16_t k5count;
	const mkvl_k5_t *k5;
	uint16_t k6count;
	const mkvl_k6_t *k6;
	uint16_t k7count;
	const mkvl_k7_t *k7;
	float porigin[3];
	float pitch, yaw;
	uint8_t pflags;		/* bit0 onground, bit1 exact-respawn */
	uint16_t caps[MKVL_CAP_COUNT];	/* ammo caps (optional tail) */
	int has_caps;		/* 0 = old save (defaults on apply) */
	uint16_t secrets;	/* level.found_secrets (optional tail) */
	uint16_t goals;		/* level.found_goals (optional tail) */
	int has_stats;		/* 0 = old save (keep the fresh counts) */
	uint16_t kills;		/* level.killed_monsters (optional tail) */
	int has_kills;		/* 0 = old save (keep the fresh count) */
	uint16_t k8count;
	const mkvl_k8_t *k8;
	uint16_t k9count;
	const mkvl_k9_t *k9;
	uint16_t k10count;
	const mkvl_k10_t *k10;
	uint16_t k11count;
	const mkvl_k11_t *k11;
	uint16_t k12count;
	const mkvl_k12_t *k12;
	uint16_t k13count;
	const mkvl_k13_t *k13;
	uint16_t k14count;
	const mkvl_k14_t *k14;
	uint16_t k15count;
	const mkvl_k15_t *k15;
	uint16_t k16count;
	const mkvl_k16_t *k16;
	uint16_t k17count;
	const mkvl_k17_t *k17;
	uint16_t k18count;
	const mkvl_k18_t *k18;
	uint16_t k19count;
	const mkvl_k19_t *k19;
	uint16_t k20count;
	const mkvl_k20_t *k20;
	uint16_t k21count;
	const mkvl_k21_t *k21;
} mkvl_save_t;

/* ---------------------------------------------------------------- */
/* API                                                               */
/* ---------------------------------------------------------------- */

/* Serialized payload size (0 = invalid). */
size_t mkvl_payload_len(const mkvl_save_t *s);

/* Serialize into buf[cap]; returns len, or 0 if it doesn't fit / invalid. */
size_t mkvl_build(uint8_t *buf, size_t cap, const mkvl_save_t *s);

/* Parse buf[len] into s (internal pointers into the buffer: do not free).
   Returns 0 on OK, <0 on error (magic/version/CRC/truncated). */
int mkvl_parse(const uint8_t *buf, size_t len, mkvl_save_t *s);

/* VMU blocks taken by the payload with a VMS container of icon_cnt
   frames (512 B/frame; the old stack used 3 animated ones).
   On card: align_up(128 + 512*icon_cnt + payload) — `vmufs_write`
   rounds up to blocks (`vmufs.c`); the exact payload comes from the
   header data_len, NEVER from the file size (it carries padding). */
size_t mkvl_blocks(size_t payload_len, int icon_cnt);

/* Fletcher-16 (no tables, no heap). */
uint16_t mkvl_fletcher16(const uint8_t *data, size_t len);

/* KOS-style CRC-16/CCITT (`net_crc16ccitt(x, n, 0)`: seed 0, not
   0xFFFF). Literal copy of the kernel/net/net_crc.c loop to stay
   bit-exact with `vmu_pkg_build`/`vmu_pkg_parse`. Vector: "123456789"
   -> 0x31C3. Computed with the CRC field zeroed (like KOS). */
uint16_t mkvl_crc16(const uint8_t *data, size_t len);

/* Canonical tables (stable order = stable IDs). */
extern const char *const mkvl_map_names[];
extern const int mkvl_map_count;
extern const char *const mkvl_monster_names[];
extern const int mkvl_monster_count;
int mkvl_map_id(const char *mapname);
int mkvl_monster_id(const char *classname);

/* ---------------------------------------------------------------- */
/* MKLU unit-save (SPEC §5): header + N MKVL payloads                   */
/* ---------------------------------------------------------------- */

#define MKLU_MAGIC_0 'M'
#define MKLU_MAGIC_1 'K'
#define MKLU_MAGIC_2 'L'
#define MKLU_MAGIC_3 'U'
#define MKLU_VERSION 0
#define MKLU_MAX_MAPS 8

/* Fixed header: 4 + 1 + 2 + 1 + 1 + 1 + 1 */
#define MKLU_BASE_SIZE 11

typedef struct {
	uint8_t skill;
	uint8_t serverflags;
	uint8_t nmaps;
	uint8_t curmap;		/* index of the current map */
	uint8_t map_ids[MKLU_MAX_MAPS];
	uint16_t lens[MKLU_MAX_MAPS];
	const uint8_t *payloads[MKLU_MAX_MAPS];
} mkvl_unit_t;

size_t mkvl_unit_len(const mkvl_unit_t *u);
size_t mkvl_unit_build(uint8_t *buf, size_t cap, const mkvl_unit_t *u);
int mkvl_unit_parse(const uint8_t *buf, size_t len, mkvl_unit_t *u);

/* Decode a raw 26 B MONREC (from aliasing parse) into a struct.
   This is what the game uses on apply. */
void mkvl_decode_mon(const uint8_t *rec, mkvl_mon_t *m);

/* Decode a raw MKVL_K9REC_SIZE BLOB (from aliasing parse) into a
   struct. Zeroes the struct when the kind byte or any string
   misses its nul terminator inside the field. */
void mkvl_decode_k9(const uint8_t *rec, mkvl_k9_t *m);
void mkvl_decode_k12(const uint8_t *rec, mkvl_k12_t *m);

/* LE cursors (alignment-safe). */
void mkvl_put_u8(uint8_t *b, size_t *p, size_t cap, uint8_t v, int *ok);
void mkvl_put_u16(uint8_t *b, size_t *p, size_t cap, uint16_t v, int *ok);
void mkvl_put_f32(uint8_t *b, size_t *p, size_t cap, float v, int *ok);
void mkvl_put_bytes(uint8_t *b, size_t *p, size_t cap, const void *s, size_t n, int *ok);
uint8_t mkvl_get_u8(const uint8_t *b, size_t *p, size_t len, int *ok);
uint16_t mkvl_get_u16(const uint8_t *b, size_t *p, size_t len, int *ok);
float mkvl_get_f32(const uint8_t *b, size_t *p, size_t len, int *ok);

#ifdef __cplusplus
}
#endif

#endif /* VMULAB_VMUSAVE_H */
