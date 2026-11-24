/*
 * vmulab — verify: roundtrip + block budget.
 *
 * Synthetic profiles with the worst cases measured in the previous
 * session (PLAN-vmu-saves §9): city3 = 75 monsters / 1162 ents,
 * give-all inventory with caps forcing u16.
 * Exits 0 only if every roundtrip is identical and fits the budget.
 */

#include <stdio.h>
#include <string.h>

#include "sim_vmu.h"
#include "vmusave.h"

static uint8_t buf[MKVL_MAX_PAYLOAD * 2];
static uint8_t mask[2048];
static mkvl_mon_t mons[128];
static mkvl_k6_t k6ws[4];
static mkvl_k7_t k7ws[4];
static mkvl_k9_t k9ws[3];
static uint16_t inv[MKVL_MAX_INVENTORY];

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

/* Fill a deterministic synthetic save. */
static void
mkfill(mkvl_save_t *s, const char *map, int skill,
	uint16_t nmon, uint16_t nent, uint16_t nitem)
{
	uint16_t i;

	memset(s, 0, sizeof(*s));
	s->skill = (uint8_t)skill;
	s->map_id = (uint8_t)mkvl_map_id(map);
	s->serverflags = 0x1F;
	s->health = 100;
	s->max_health = 100;
	s->weapon = 7;
	s->itemcount = nitem;
	strcpy(s->spawnpoint, "start");
	for (i = 0; i < nitem; i++)
	{
		inv[i] = (uint16_t)((i * 37) % 301);
	}
	memcpy(s->inventory, inv, sizeof(inv));
	s->moncount = nmon;
	for (i = 0; i < nmon; i++)
	{
		mons[i].spawn_idx = i;
		mons[i].cls = 0;
		mons[i].health = (uint16_t)(100 - i);
		mons[i].origin[0] = (float)i * 16.0f;
		mons[i].origin[1] = (float)i * -8.0f;
		mons[i].origin[2] = 24.0f;
		mons[i].yaw = (float)i * 3.0f;
		mons[i].mflags = (uint8_t)(i & 1);
		mons[i].frame = (uint16_t)(i * 7);
		mons[i].skin = (uint16_t)(i & 1);
	}
	s->mons = mons;
	s->entcount = nent;
	memset(mask, 0xA5, sizeof(mask));
	s->mask = mask;
	s->k2count = 0;
	s->k2 = NULL;
	s->k5count = 0;
	s->k5 = NULL;
	s->k6count = 1;
	k6ws[0].spawn_idx = 7;
	k6ws[0].flags = 1;
	k6ws[0].corner = 9;
	k6ws[0].origin[0] = 11.0f;
	k6ws[0].origin[1] = -22.0f;
	k6ws[0].origin[2] = 33.0f;
	k6ws[0].waitleft = 1.5f;
	s->k6 = k6ws;
	s->k7count = 1;
	k7ws[0].spawn_idx = 12;
	k7ws[0].dest = 1;
	k7ws[0].origin[0] = 1.0f;
	k7ws[0].origin[1] = -2.0f;
	k7ws[0].origin[2] = 30.0f;
	s->k7 = k7ws;
	s->k9count = 0;
	s->k9 = NULL;
	s->porigin[0] = 100.0f;
	s->porigin[1] = -200.0f;
	s->porigin[2] = 24.0f;
	s->pitch = -5.0f;
	s->yaw = 90.0f;
	s->pflags = 3;
	for (i = 0; i < MKVL_CAP_COUNT; i++)
	{
		s->caps[i] = mkvl_cap_defaults[i];
	}
	s->secrets = 3;
	s->goals = 1;
}

static void
t_one(const char *name, const char *map, int skill,
	uint16_t nmon, uint16_t nent, uint16_t nitem, size_t maxblocks)
{
	mkvl_save_t s, back;
	size_t len, blocks, maskbytes;
	size_t i;
	int rc;

	mkfill(&s, map, skill, nmon, nent, nitem);
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "%s: build failed", name);
	CHECK(len == mkvl_payload_len(&s), "%s: len %u != calc %u",
		name, (unsigned)len, (unsigned)mkvl_payload_len(&s));

	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == 0, "%s: parse rc=%d", name, rc);
	CHECK(back.skill == s.skill && back.map_id == s.map_id &&
		back.health == s.health && back.itemcount == s.itemcount &&
		back.weapon == s.weapon && back.pflags == s.pflags,
		"%s: header differs", name);
	CHECK(memcmp(back.caps, s.caps, sizeof(s.caps)) == 0,
		"%s: topes difieren", name);
	CHECK(back.secrets == s.secrets && back.goals == s.goals &&
		back.has_stats == 1,
		"%s: stats differ", name);
	CHECK(back.k6count == s.k6count && back.k6count == 1,
		"%s: k6count=%u", name, (unsigned)back.k6count);
	{
		const uint8_t *kbase = (const uint8_t *)back.k6;
		size_t qp = 0;
		int qok = 1;
		uint8_t qkind = mkvl_get_u8(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		uint16_t qspawn = mkvl_get_u16(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		uint8_t qflags = mkvl_get_u8(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		uint16_t qcorner = mkvl_get_u16(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		float qox = mkvl_get_f32(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		float qoy = mkvl_get_f32(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		float qoz = mkvl_get_f32(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		float qwl = mkvl_get_f32(kbase, &qp,
			MKVL_K6REC_SIZE, &qok);
		CHECK(qok && (qkind == 6) && (qspawn == 7) &&
			(qflags == 1) && (qcorner == 9) &&
			(qox == 11.0f) && (qoy == -22.0f) &&
			(qoz == 33.0f) && (qwl == 1.5f),
			"%s: k6 differs", name);
	}
	CHECK(back.k7count == s.k7count && back.k7count == 1,
		"%s: k7count=%u", name, (unsigned)back.k7count);
	{
		const uint8_t *kbase = (const uint8_t *)back.k7;
		size_t qp = 0;
		int qok = 1;
		uint8_t qkind = mkvl_get_u8(kbase, &qp,
			MKVL_K7REC_SIZE, &qok);
		uint16_t qspawn = mkvl_get_u16(kbase, &qp,
			MKVL_K7REC_SIZE, &qok);
		uint8_t qdest = mkvl_get_u8(kbase, &qp,
			MKVL_K7REC_SIZE, &qok);
		float qox = mkvl_get_f32(kbase, &qp,
			MKVL_K7REC_SIZE, &qok);
		float qoy = mkvl_get_f32(kbase, &qp,
			MKVL_K7REC_SIZE, &qok);
		float qoz = mkvl_get_f32(kbase, &qp,
			MKVL_K7REC_SIZE, &qok);
		CHECK(qok && (qkind == 7) && (qspawn == 12) &&
			(qdest == 1) &&
			(qox == 1.0f) && (qoy == -2.0f) &&
			(qoz == 30.0f),
			"%s: k7 differs", name);
	}
	CHECK(back.moncount == s.moncount && back.entcount == s.entcount,
		"%s: counts differ", name);
	CHECK(strcmp(back.spawnpoint, s.spawnpoint) == 0,
		"%s: spawnpoint differs", name);
	maskbytes = ((size_t)nent + 7) / 8;
	CHECK(memcmp(back.mask, s.mask, maskbytes) == 0,
		"%s: mask differs", name);
	CHECK(memcmp(back.inventory, s.inventory, (size_t)nitem * 2) == 0,
		"%s: inventory differs", name);
	for (i = 0; i < nmon; i++)
	{
		const uint8_t *base = (const uint8_t *)back.mons +
			i * MKVL_MONREC_SIZE;
		mkvl_mon_t m;

		mkvl_decode_mon(base, &m);
		CHECK(m.spawn_idx == i, "%s: mon[%u].idx=%u", name,
			(unsigned)i, (unsigned)m.spawn_idx);
		CHECK(m.cls == 0, "%s: mon[%u].cls=%u", name,
			(unsigned)i, (unsigned)m.cls);
		CHECK(m.health == (uint16_t)(100 - i),
			"%s: mon[%u].hp=%u", name, (unsigned)i,
			(unsigned)m.health);
		CHECK(m.frame == (uint16_t)(i * 7) &&
			m.skin == (uint16_t)(i & 1),
			"%s: mon[%u] frame/skin", name, (unsigned)i);
	}
	CHECK(back.porigin[0] == s.porigin[0] &&
		back.porigin[1] == s.porigin[1] &&
		back.porigin[2] == s.porigin[2] &&
		back.pitch == s.pitch && back.yaw == s.yaw,
		"%s: player differs", name);

	blocks = mkvl_blocks(len, 1);
	printf("ok %-8s payload %4u B -> %u bloques (tope %u)\n",
		name, (unsigned)len, (unsigned)blocks, (unsigned)maxblocks);
	CHECK(blocks <= maxblocks, "%s: %u bloques > presupuesto %u",
		name, (unsigned)blocks, (unsigned)maxblocks);
}

static void
t_corrupt(void)
{
	mkvl_save_t s, back;
	size_t len;
	int rc;

	mkfill(&s, "base1", 2, 4, 200, 42);

	/* Magia rota. */
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corrupt: build failed");
	buf[0] = 'X';
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == -2, "corrupt: magic rc=%d, want -2", rc);

	/* CRC roto. */
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corrupt: build2 failed");
	buf[10] ^= 0xFF;	/* health (100): flip visible en mod-255 */
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == -5, "corrupt: fletcher rc=%d, want -5", rc);

	/* Truncado. */
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corrupt: build3 failed");
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len - 10, &back);
	CHECK(rc != 0, "corrupt: truncated rc=%d, want error", rc);

	/* CRC-16/CCITT-XModem vector (seed 0, like KOS). */
	CHECK(mkvl_crc16((const uint8_t *)"123456789", 9) == 0x31C3,
		"corrupt: crc16=%04X, want 31C3",
		mkvl_crc16((const uint8_t *)"123456789", 9));

	printf("ok corrupt  magic/crc/truncated/vector-ccitt\n");
}

static void
t_corpse(void)
{
	mkvl_save_t s, back;
	size_t len;
	int rc;

	/* dead monster present: record with hp 0 + DEAD bit */
	mkfill(&s, "base1", 2, 2, 200, 42);
	mons[0].health = 0;
	mons[0].mflags = 2;
	mons[0].frame = 77;
	mons[0].skin = 1;
	s.moncount = 1;
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corpse: build failed");
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == 0, "corpse: parse rc=%d", rc);
	CHECK(back.moncount == 1, "corpse: moncount");
	{
		const uint8_t *base = (const uint8_t *)back.mons;
		mkvl_mon_t m;

		mkvl_decode_mon(base, &m);
		CHECK(m.health == 0 && (m.mflags & 2) &&
			m.frame == 77 && m.skin == 1,
			"corpse: fields");
	}

	/* version gate: only 0 and 1 parse */
	mkfill(&s, "base1", 2, 1, 200, 42);
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corpse: build2 failed");
	buf[4] = (uint8_t)(MKVL_VERSION + 1);
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == -3, "corpse: bad version rc=%d, want -3", rc);

	printf("ok corpse   dead records + version gate\n");
}

static void
t_delayed(void)
{
	mkvl_save_t s, back;
	size_t len, blocks;
	int rc;
	mkvl_k9_t m0, m1, m2;
	const uint8_t *kbase;

	mkfill(&s, "base1", 2, 2, 200, 42);
	s.k9count = 3;
	k9ws[0].actplayer = 1;
	strcpy(k9ws[0].target, "t736");
	strcpy(k9ws[0].killtarget, "");
	strcpy(k9ws[0].message, "boom");
	k9ws[0].waitleft = 1.5f;
	k9ws[1].actplayer = 0;
	strcpy(k9ws[1].target, "t161");
	strcpy(k9ws[1].killtarget, "t162");
	strcpy(k9ws[1].message, "");
	k9ws[1].waitleft = 0.25f;
	k9ws[2].actplayer = 1;
	strcpy(k9ws[2].target, "t2");
	strcpy(k9ws[2].killtarget, "");
	strcpy(k9ws[2].message, "");
	k9ws[2].waitleft = 9.75f;
	s.k9 = k9ws;
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "delayed: build failed");
	CHECK(len == mkvl_payload_len(&s), "delayed: len %u != calc %u",
		(unsigned)len, (unsigned)mkvl_payload_len(&s));
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == 0, "delayed: parse rc=%d", rc);
	CHECK(back.k9count == 3, "delayed: k9count=%u",
		(unsigned)back.k9count);
	kbase = (const uint8_t *)back.k9;
	mkvl_decode_k9(kbase, &m0);
	mkvl_decode_k9(kbase + MKVL_K9REC_SIZE, &m1);
	mkvl_decode_k9(kbase + 2 * MKVL_K9REC_SIZE, &m2);
	CHECK(m0.actplayer == 1 && strcmp(m0.target, "t736") == 0 &&
		strcmp(m0.killtarget, "") == 0 &&
		strcmp(m0.message, "boom") == 0 && m0.waitleft == 1.5f,
		"delayed: k9[0] differs");
	CHECK(m1.actplayer == 0 && strcmp(m1.target, "t161") == 0 &&
		strcmp(m1.killtarget, "t162") == 0 && m1.message[0] == 0 &&
		m1.waitleft == 0.25f,
		"delayed: k9[1] differs");
	CHECK(m2.actplayer == 1 && strcmp(m2.target, "t2") == 0 &&
		m2.killtarget[0] == 0 && m2.message[0] == 0 &&
		m2.waitleft == 9.75f,
		"delayed: k9[2] differs");

	blocks = mkvl_blocks(len, 1);
	printf("ok delayed  3x k9 %4u B -> %u bloques (tope 4)\n",
		(unsigned)len, (unsigned)blocks);
	CHECK(blocks <= 4, "delayed: %u bloques > presupuesto 4",
		(unsigned)blocks);
}

static void
t_jail(void)
{
	size_t lens[5] = { 0, 0, 0, 0, 0 };
	const char *maps[5] = {
		"jail1", "jail2", "jail3", "jail4", "jail5"
	};
	uint16_t counts[5][2] = {
		{ 12, 700 }, { 18, 850 }, { 25, 900 },
		{ 15, 750 }, { 30, 950 }
	};
	size_t total = MKVL_UNIT_BASE + 5 + 5 * 2, b, u;
	mkvl_save_t s;
	int m;

	for (m = 0; m < 5; m++)
	{
		mkfill(&s, maps[m], 2, counts[m][0], counts[m][1], 42);
		lens[m] = mkvl_build(buf, sizeof(buf), &s);
		CHECK(lens[m] > 0, "jail: build %s failed", maps[m]);
		total += lens[m];
	}

	b = mkvl_blocks(total, 1);
	u = total + MKVL_VMS_HDR + MKVL_VMS_ICON;
	printf("ok %-8s payload %4u B (vms %4u B) -> %u bloques (tope 24)\n",
		"jail5", (unsigned)total, (unsigned)u, (unsigned)b);
	CHECK(total <= 12 * 1024, "jail: %u B > 12 KB",
		(unsigned)total);
	CHECK(b <= 24, "jail: %u blocks > 24", (unsigned)b);
}

static void
t_sim(void)
{
	/* Real MKVL payload -> VMS container -> "card" -> back. */
	static uint8_t packed[8192];
	static uint8_t card[8192];
	mkvl_save_t s;
	size_t len, plen, clen, blocks;
	const uint8_t *out;
	uint32_t olen;
	int rc;

	mkfill(&s, "base1", 2, 8, 640, 42);
	s.pflags |= MKVL_PFLAG_GOD | MKVL_PFLAG_NOCLIP;
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "sim: build failed");

	plen = simvms_pack(packed, sizeof(packed),
		"QUAKE II", "Slot 0 base1", "MAKRONCAST_Q2",
		1, NULL, buf, (uint32_t)len);
	CHECK(plen == 128 + 512 + len, "sim: packed %u != %u",
		(unsigned)plen, (unsigned)(128 + 512 + len));

	clen = simvms_to_card(card, sizeof(card), packed, plen);
	CHECK(clen % 512 == 0, "sim: card not a multiple of 512");
	blocks = clen / 512;
	CHECK(blocks == mkvl_blocks(len, 1), "sim: %u blocks != %u",
		(unsigned)blocks, (unsigned)mkvl_blocks(len, 1));

	rc = simvms_unpack(card, clen, &out, &olen);
	CHECK(rc == 0, "sim: unpack rc=%d", rc);
	CHECK(olen == len && memcmp(out, buf, len) == 0,
		"sim: payload mismatch (data_len rules, not the padding)");

	/* Card corruption is detected. */
	card[200] ^= 0xFF;
	rc = simvms_unpack(card, clen, &out, &olen);
	CHECK(rc == -4, "sim: corrupt crc rc=%d, want -4", rc);
	card[200] ^= 0xFF;

	/* 3-frame animated icon (the old stack's one). */
	plen = simvms_pack(packed, sizeof(packed),
		"QUAKE II", "Slot 0 base1", "MAKRONCAST_Q2",
		3, NULL, buf, (uint32_t)len);
	clen = simvms_to_card(card, sizeof(card), packed, plen);
	CHECK(clen / 512 == mkvl_blocks(len, 3),
		"sim: 3 frames %u blocks != %u",
		(unsigned)(clen / 512), (unsigned)mkvl_blocks(len, 3));
	rc = simvms_unpack(card, clen, &out, &olen);
	CHECK(rc == 0 && olen == len && memcmp(out, buf, len) == 0,
		"sim: 3-frame roundtrip failed");

	CHECK(simvms_name_ok("MKQ2_S0"), "sim: valid name rejected");
	CHECK(!simvms_name_ok("minusculas_toolong"),
		"sim: long name accepted");
	CHECK(!simvms_name_ok("CON ESPACIO"),
		"sim: spaced name accepted");

	printf("ok simvms   pack/unpack/crc/nombres\n");
}

int
main(void)
{
	/* Typical per map (measured 2026-10-29/30 on PC). */
	t_one("base1", "base1", 2, 8, 640, 42, 4);
	t_one("train", "train", 2, 20, 900, 42, 5);

	/* Worst map: city3 (75 mons, 1162 ents). */
	t_one("city3", "city3", 2, 75, 1162, 42, 6);

	/* Jail unit (5 maps): payload sum + unit header (SPEC §5). */
	t_jail();

	if (fails == 0)
	{
		t_corrupt();
	}

	if (fails == 0)
	{
		t_corpse();
	}

	if (fails == 0)
	{
		t_delayed();
	}

	if (fails == 0)
	{
		t_sim();
	}

	if (fails == 0)
	{
		printf("verify: TODO OK\n");
		return 0;
	}

	printf("verify: %d FALLOS\n", fails);
	return 1;
}
