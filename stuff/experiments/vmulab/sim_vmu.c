/*
 * vmulab — implementación del simulador VMS. Solo libc.
 */

#include <string.h>

#include "sim_vmu.h"
#include "vmusave.h"

/* Offsets de vmu_hdr_t (kernel/.../include/dc/vmu_pkg.h). */
#define O_SHORT 0
#define O_LONG 16
#define O_APP 48
#define O_ICONCNT 64
#define O_ANIM 66
#define O_EC 68
#define O_CRC 70
#define O_DATALEN 72
#define O_PAL 96		/* 20 B reservados en 76..95 */

static void
put_u16(uint8_t *b, size_t o, uint16_t v)
{
	b[o] = (uint8_t)(v & 0xFF);
	b[o + 1] = (uint8_t)((v >> 8) & 0xFF);
}

static void
put_u32(uint8_t *b, size_t o, uint32_t v)
{
	b[o] = (uint8_t)(v & 0xFF);
	b[o + 1] = (uint8_t)((v >> 8) & 0xFF);
	b[o + 2] = (uint8_t)((v >> 16) & 0xFF);
	b[o + 3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint16_t
get_u16(const uint8_t *b, size_t o)
{
	return (uint16_t)b[o] | ((uint16_t)b[o + 1] << 8);
}

static uint32_t
get_u32(const uint8_t *b, size_t o)
{
	return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) |
		((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24);
}

size_t
simvms_packed_size(size_t payload_len, int icon_cnt)
{
	if (icon_cnt < 1)
	{
		icon_cnt = 1;
	}

	return SIMVMS_HDR_SIZE + (size_t)icon_cnt * SIMVMS_ICON_FRAME +
		payload_len;
}

size_t
simvms_pack(uint8_t *out, size_t cap,
	const char *desc_short, const char *desc_long, const char *app_id,
	int icon_cnt, const uint16_t icon_pal[16],
	const uint8_t *payload, uint32_t payload_len)
{
	size_t need, pos, i;
	size_t sl, ll, al;
	uint16_t crc;

	if (!out || !payload)
	{
		return 0;
	}

	if (icon_cnt < 1)
	{
		icon_cnt = 1;
	}

	need = simvms_packed_size(payload_len, icon_cnt);

	if (cap < need)
	{
		return 0;
	}

	memset(out, 0, need);

	/* Descriptores: espacios (corto/largo), ceros (app_id) — como KOS. */
	memset(out + O_SHORT, 32, 16);
	memset(out + O_LONG, 32, 32);
	sl = desc_short ? strlen(desc_short) : 0;
	ll = desc_long ? strlen(desc_long) : 0;
	al = app_id ? strlen(app_id) : 0;

	if (sl > 16)
	{
		sl = 16;
	}

	if (ll > 32)
	{
		ll = 32;
	}

	if (al > 16)
	{
		al = 16;
	}

	if (sl)
	{
		memcpy(out + O_SHORT, desc_short, sl);
	}

	if (ll)
	{
		memcpy(out + O_LONG, desc_long, ll);
	}

	if (al)
	{
		memcpy(out + O_APP, app_id, al);
	}

	put_u16(out, O_ICONCNT, (uint16_t)icon_cnt);
	put_u16(out, O_ANIM, 1);
	put_u16(out, O_EC, 0);	/* VMUPKG_EC_NONE */
	put_u16(out, O_CRC, 0);
	put_u32(out, O_DATALEN, payload_len);

	if (icon_pal)
	{
		for (i = 0; i < 16; i++)
		{
			put_u16(out, O_PAL + i * 2, icon_pal[i]);
		}
	}

	/* Iconos: patrón determinista (el engine pondrá el .ico real). */
	pos = SIMVMS_HDR_SIZE;

	for (i = 0; i < (size_t)icon_cnt * SIMVMS_ICON_FRAME; i++)
	{
		out[pos + i] = (uint8_t)(i & 0xFF);
	}

	memcpy(out + pos + (size_t)icon_cnt * SIMVMS_ICON_FRAME,
		payload, payload_len);

	/* CRC con el campo a cero, seed 0 — idéntico a KOS. */
	crc = mkvl_crc16(out, need);
	put_u16(out, O_CRC, crc);

	return need;
}

size_t
simvms_to_card(uint8_t *card, size_t cardcap,
	const uint8_t *packed, size_t packed_len)
{
	size_t aligned;

	if (!card || !packed || packed_len == 0)
	{
		return 0;
	}

	aligned = (packed_len + SIMVMS_BLOCK - 1) / SIMVMS_BLOCK *
		SIMVMS_BLOCK;

	if (cardcap < aligned)
	{
		return 0;
	}

	memcpy(card, packed, packed_len);
	memset(card + packed_len, 0, aligned - packed_len);

	return aligned;
}

int
simvms_unpack(uint8_t *file, size_t file_len,
	const uint8_t **payload, uint32_t *payload_len)
{
	uint16_t want, save, got;
	uint32_t dlen;
	size_t hdr_size, total;
	int icon_cnt;

	if (!file || file_len < SIMVMS_HDR_SIZE || !payload || !payload_len)
	{
		return -1;
	}

	icon_cnt = get_u16(file, O_ICONCNT);

	if (icon_cnt < 1 || get_u16(file, O_EC) != 0)
	{
		return -2;
	}

	dlen = get_u32(file, O_DATALEN);
	hdr_size = SIMVMS_HDR_SIZE + (size_t)icon_cnt * SIMVMS_ICON_FRAME;
	total = hdr_size + dlen;

	if (total > file_len)
	{
		return -3;
	}

	/* Como vmu_pkg_parse: cero en el campo, CRC sobre total, restaura. */
	want = get_u16(file, O_CRC);
	save = want;
	file[O_CRC] = 0;
	file[O_CRC + 1] = 0;
	got = mkvl_crc16(file, total);
	file[O_CRC] = (uint8_t)(save & 0xFF);
	file[O_CRC + 1] = (uint8_t)((save >> 8) & 0xFF);

	if (got != want)
	{
		return -4;
	}

	*payload = file + hdr_size;
	*payload_len = dlen;
	return 0;
}

int
simvms_name_ok(const char *fn)
{
	size_t i, n;

	if (!fn)
	{
		return 0;
	}

	n = strlen(fn);

	if (n == 0 || n > SIMVMS_FNAME_MAX)
	{
		return 0;
	}

	for (i = 0; i < n; i++)
	{
		char c = fn[i];
		int ok = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			c == '_' || c == '.' || (c >= 'a' && c <= 'z');

		if (!ok)
		{
			return 0;
		}
	}

	return 1;
}
