/*
 * vmulab — verify: roundtrip + presupuesto de bloques.
 *
 * Perfiles sintéticos con los peores casos medidos en la sesión
 * anterior (PLAN-vmu-saves §9): city3 = 75 monstruos / 1162 ents,
 * inventario give-all con topes que obligan u16.
 * Sale 0 solo si todo roundtrip es idéntico y cabe en presupuesto.
 */

#include <stdio.h>
#include <string.h>

#include "sim_vmu.h"
#include "vmusave.h"

static uint8_t buf[MKVL_MAX_PAYLOAD * 2];
static uint8_t mask[2048];
static mkvl_mon_t mons[128];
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

/* Rellena un save sintético determinista. */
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
	}
	s->mons = mons;
	s->entcount = nent;
	memset(mask, 0xA5, sizeof(mask));
	s->mask = mask;
	s->k2count = 0;
	s->k2 = NULL;
	s->k5count = 0;
	s->k5 = NULL;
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
	CHECK(len > 0, "%s: build falló", name);
	CHECK(len == mkvl_payload_len(&s), "%s: len %u != calc %u",
		name, (unsigned)len, (unsigned)mkvl_payload_len(&s));

	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == 0, "%s: parse rc=%d", name, rc);
	CHECK(back.skill == s.skill && back.map_id == s.map_id &&
		back.health == s.health && back.itemcount == s.itemcount &&
		back.weapon == s.weapon && back.pflags == s.pflags,
		"%s: cabecera difiere", name);
	CHECK(memcmp(back.caps, s.caps, sizeof(s.caps)) == 0,
		"%s: topes difieren", name);
	CHECK(back.moncount == s.moncount && back.entcount == s.entcount,
		"%s: conteos difieren", name);
	CHECK(strcmp(back.spawnpoint, s.spawnpoint) == 0,
		"%s: spawnpoint difiere", name);
	maskbytes = ((size_t)nent + 7) / 8;
	CHECK(memcmp(back.mask, s.mask, maskbytes) == 0,
		"%s: máscara difiere", name);
	CHECK(memcmp(back.inventory, s.inventory, (size_t)nitem * 2) == 0,
		"%s: inventario difiere", name);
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
	}
	CHECK(back.porigin[0] == s.porigin[0] &&
		back.porigin[1] == s.porigin[1] &&
		back.porigin[2] == s.porigin[2] &&
		back.pitch == s.pitch && back.yaw == s.yaw,
		"%s: jugador difiere", name);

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
	CHECK(len > 0, "corrupt: build falló");
	buf[0] = 'X';
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == -2, "corrupt: magia rc=%d, espero -2", rc);

	/* CRC roto. */
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corrupt: build2 falló");
	buf[10] ^= 0xFF;	/* health (100): flip visible en mod-255 */
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len, &back);
	CHECK(rc == -5, "corrupt: fletcher rc=%d, espero -5", rc);

	/* Truncado. */
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "corrupt: build3 falló");
	memset(&back, 0, sizeof(back));
	rc = mkvl_parse(buf, len - 10, &back);
	CHECK(rc != 0, "corrupt: truncado rc=%d, espero error", rc);

	/* Vector CRC-16/CCITT-XModem (seed 0, como KOS). */
	CHECK(mkvl_crc16((const uint8_t *)"123456789", 9) == 0x31C3,
		"corrupt: crc16=%04X, espero 31C3",
		mkvl_crc16((const uint8_t *)"123456789", 9));

	printf("ok corrupt  magia/crc/truncado/vector-ccitt\n");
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
		CHECK(lens[m] > 0, "jail: build %s falló", maps[m]);
		total += lens[m];
	}

	b = mkvl_blocks(total, 1);
	u = total + MKVL_VMS_HDR + MKVL_VMS_ICON;
	printf("ok %-8s payload %4u B (vms %4u B) -> %u bloques (tope 24)\n",
		"jail5", (unsigned)total, (unsigned)u, (unsigned)b);
	CHECK(total <= 12 * 1024, "jail: %u B > 12 KB",
		(unsigned)total);
	CHECK(b <= 24, "jail: %u bloques > 24", (unsigned)b);
}

static void
t_sim(void)
{
	/* Payload MKVL real -> contenedor VMS -> "tarjeta" -> vuelta. */
	static uint8_t packed[8192];
	static uint8_t card[8192];
	mkvl_save_t s;
	size_t len, plen, clen, blocks;
	const uint8_t *out;
	uint32_t olen;
	int rc;

	mkfill(&s, "base1", 2, 8, 640, 42);
	len = mkvl_build(buf, sizeof(buf), &s);
	CHECK(len > 0, "sim: build falló");

	plen = simvms_pack(packed, sizeof(packed),
		"QUAKE II", "Slot 0 base1", "MAKRONCAST_Q2",
		1, NULL, buf, (uint32_t)len);
	CHECK(plen == 128 + 512 + len, "sim: packed %u != %u",
		(unsigned)plen, (unsigned)(128 + 512 + len));

	clen = simvms_to_card(card, sizeof(card), packed, plen);
	CHECK(clen % 512 == 0, "sim: tarjeta no múltiplo de 512");
	blocks = clen / 512;
	CHECK(blocks == mkvl_blocks(len, 1), "sim: %u bloques != %u",
		(unsigned)blocks, (unsigned)mkvl_blocks(len, 1));

	rc = simvms_unpack(card, clen, &out, &olen);
	CHECK(rc == 0, "sim: unpack rc=%d", rc);
	CHECK(olen == len && memcmp(out, buf, len) == 0,
		"sim: payload no idéntico (data_len manda, no el padding)");

	/* Corrupción en tarjeta se detecta. */
	card[200] ^= 0xFF;
	rc = simvms_unpack(card, clen, &out, &olen);
	CHECK(rc == -4, "sim: crc corrupto rc=%d, espero -4", rc);
	card[200] ^= 0xFF;

	/* Icono animado de 3 frames (el del stack anterior). */
	plen = simvms_pack(packed, sizeof(packed),
		"QUAKE II", "Slot 0 base1", "MAKRONCAST_Q2",
		3, NULL, buf, (uint32_t)len);
	clen = simvms_to_card(card, sizeof(card), packed, plen);
	CHECK(clen / 512 == mkvl_blocks(len, 3),
		"sim: 3 frames %u bloques != %u",
		(unsigned)(clen / 512), (unsigned)mkvl_blocks(len, 3));
	rc = simvms_unpack(card, clen, &out, &olen);
	CHECK(rc == 0 && olen == len && memcmp(out, buf, len) == 0,
		"sim: roundtrip 3 frames falló");

	CHECK(simvms_name_ok("MKQ2_S0"), "sim: nombre válido rechazado");
	CHECK(!simvms_name_ok("minusculas_toolong"),
		"sim: nombre largo aceptado");
	CHECK(!simvms_name_ok("CON ESPACIO"),
		"sim: nombre con espacio aceptado");

	printf("ok simvms   pack/unpack/crc/nombres\n");
}

int
main(void)
{
	/* Típicos por mapa (medidos 2026-10-29/30 en PC). */
	t_one("base1", "base1", 2, 8, 640, 42, 4);
	t_one("train", "train", 2, 20, 900, 42, 5);

	/* Peor mapa: city3 (75 mons, 1162 ents). */
	t_one("city3", "city3", 2, 75, 1162, 42, 6);

	/* Unidad jail (5 mapas): suma de payloads + cabecera unit (SPEC §5). */
	t_jail();

	if (fails == 0)
	{
		t_corrupt();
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
