/*
 * Makroncast - mcmd2.c
 *
 * MCMD (.mcmd2) decoder, engine copy. See mcmd2.h. The VLC/layout logic
 * is identical to the mcmd2lab reference decoder; the allocation differs:
 * tables live in the hunk (model lifetime = map lifetime, reclaimed on
 * clear), so MCMD_Close must NOT be called on resident models. The chain
 * scratch is a single global set by the loader (decodes are sequential).
 */

#include "mcmd2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../common/header/memory.h"
#include "../../../common/header/metrics.h"   /* ENABLE_METRICS (steps gate below) */

static uint32_t
mcmd_rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
		((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float
mcmd_rdf32(const uint8_t *p)
{
	uint32_t u;
	float f;

	u = mcmd_rd32(p);
	memcpy(&f, &u, 4);
	return f;
}

int
MCMD_OpenBuffer(mcmd_t *m, const uint8_t *buffer, long size)
{
	uint32_t magic, version, grpsz, i;
	const uint8_t *g;
	int k;

	memset(m, 0, sizeof(*m));

	if (size < MCMD_HEADER_SIZE)
	{
		m->error = "buffer too short";
		return -1;
	}

	magic = mcmd_rd32(buffer);
	version = mcmd_rd32(buffer + 4);
	if (magic != MCMD_MAGIC ||
		(version != MCMD_VERSION_1 && version != MCMD_VERSION_2))
	{
		m->error = "bad magic/version";
		return -1;
	}
	m->version = version;
	m->file = buffer;
	m->size = size;

	m->num_xyz = mcmd_rd32(buffer + 8);
	m->num_st = mcmd_rd32(buffer + 12);
	m->num_tris = mcmd_rd32(buffer + 16);
	m->num_glcmds = mcmd_rd32(buffer + 20);
	m->num_frames = mcmd_rd32(buffer + 24);
	m->num_groups = mcmd_rd32(buffer + 28);
	m->num_skins = mcmd_rd32(buffer + 32);
	m->skinwidth = mcmd_rd32(buffer + 36);
	m->skinheight = mcmd_rd32(buffer + 40);
	m->ofs_skins = mcmd_rd32(buffer + 44);
	m->ofs_groups = mcmd_rd32(buffer + 48);
	m->ofs_framedir = mcmd_rd32(buffer + 52);
	m->ofs_st = mcmd_rd32(buffer + 56);
	m->ofs_tris = mcmd_rd32(buffer + 60);
	m->ofs_glcmds = mcmd_rd32(buffer + 64);

	if (m->num_xyz == 0 || m->num_xyz > MCMD_MAX_VERTS ||
		m->num_frames == 0 || m->num_frames > MCMD_MAX_FRAMES ||
		m->num_groups == 0 || m->num_groups > m->num_frames)
	{
		m->error = "header out of range";
		return -1;
	}

	m->groups = Hunk_Alloc(m->num_groups * sizeof(mcmd_group_t));
	m->framedir = Hunk_Alloc(m->num_frames * sizeof(uint32_t));
	/* No chain scratch here: the loader assigns the single global one
	   (decodes are sequential; see MCMD_DecodeFrom). MCMD_Close must
	   therefore never run on resident models (tables are hunk-owned). */
	m->scratch = NULL;
	if (!m->groups || !m->framedir)
	{
		m->error = "out of memory";
		return -1;
	}

	if (version == MCMD_VERSION_2)
	{
		m->gscale = Hunk_Alloc(m->num_groups * 3 * sizeof(float));
		m->gtrans = Hunk_Alloc(m->num_groups * 3 * sizeof(float));
		if (!m->gscale || !m->gtrans)
		{
			m->error = "out of memory";
			return -1;
		}
	}

	grpsz = (version == MCMD_VERSION_2) ?
		MCMD_GROUP_SIZE_V2 : MCMD_GROUP_SIZE_V1;

	for (i = 0; i < m->num_groups; i++)
	{
		g = buffer + m->ofs_groups + i * grpsz;
		memcpy(m->groups[i].name, g, 16);
		m->groups[i].name[15] = '\0';
		m->groups[i].first = mcmd_rd32(g + 16);
		m->groups[i].count = mcmd_rd32(g + 20);
		if (m->groups[i].first + m->groups[i].count > m->num_frames ||
			m->groups[i].count == 0)
		{
			m->error = "group out of range";
			return -1;
		}
		if (version == MCMD_VERSION_2)
		{
			for (k = 0; k < 3; k++)
			{
				m->gscale[i * 3 + k] = mcmd_rdf32(g + 24 + k * 4);
				m->gtrans[i * 3 + k] = mcmd_rdf32(g + 36 + k * 4);
			}
		}
	}

	for (i = 0; i < m->num_frames; i++)
		m->framedir[i] = mcmd_rd32(buffer + m->ofs_framedir + i * 4);

	return 0;
}

/* Word-fed MSB-first bit reader. Bit-exact twin of the old bit-by-bit
   loop below (same bytes in the same order, same bits consumed) and of
   the cook-time BitW: only the delivery changed (~4x fewer loads and
   branches per VLC symbol on SH-4). `pos` keeps the exact consumed-bit
   count for the overread check. Refills stop at `end` (record limit
   from the framedir): past it the reader pads with zeros instead of
   reading heap slack like the old loop did. */
typedef struct
{
	const uint16_t *w;	/* 16-bit aligned, byte-swapped big-endian words */
	uint32_t buf;		/* MSB-aligned pending bits */
	int nav;		/* valid bits in buf */
} mcmd_bitr_t;

#ifndef OPT_VARIANT
#define OPT_VARIANT 0
#endif
#ifndef OPT_UNROLL
#define OPT_UNROLL 0
#endif
#ifndef OPT_LNI_BL
#define OPT_LNI_BL 0
#endif

static inline __attribute__((always_inline)) void
mcmd_refill(mcmd_bitr_t *r)
{
	uint16_t v = *r->w++;
	r->buf |= (uint32_t)v << (16 - r->nav);
	r->nav += 16;
}

#if OPT_VARIANT == 1 || OPT_VARIANT == 3
static int16_t mcmd_vlc_tab[4096];
void mcmd_vlc_init(void)
{
	int i;
	for (i = 0; i < 4096; i++)
	{
		int len, v;
		if ((i & 0x800) == 0) { len = 1; v = 0; }
		else if ((i & 0x400) == 0) { len = 6; v = (i >> 6) & 15; }
		else if ((i & 0x200) == 0) { len = 9; v = (i >> 3) & 63; }
		else { len = 12; v = i & 511; }
		if (len == 6 && (v & 8)) v -= 16;
		if (len == 9 && (v & 32)) v -= 64;
		if (len == 12 && (v & 256)) v -= 512;
		mcmd_vlc_tab[i] = (int16_t)((v * 16) | len);
	}
}
#elif OPT_VARIANT == 2
static int16_t mcmd_vlc_tab[896];
void mcmd_vlc_init(void)
{
	int i;
	for (i = 0; i < 896; i++)
	{
		int len, v;
		if ((i & 0x200) == 0) { len = 1; v = 0; }
		else if ((i & 0x100) == 0) { len = 6; v = (i >> 4) & 15; if (v & 8) v -= 16; }
		else { len = 9; v = (i >> 1) & 63; if (v & 32) v -= 64; }
		mcmd_vlc_tab[i] = (int16_t)((v * 16) | len);
	}
}
#endif

static inline __attribute__((always_inline)) int
mcmd_dec_delta(mcmd_bitr_t *r)
{
#if OPT_VARIANT == 1 || OPT_VARIANT == 3
	{
		int16_t e = mcmd_vlc_tab[r->buf >> 20];
		int len = e & 15;
		int v = e >> 4;
		r->buf <<= len;
		r->nav -= len;
		return v;
	}
#elif OPT_VARIANT == 2
	{
		uint32_t b = r->buf;
		uint32_t idx = b >> 22;
		if (idx < 896)
		{
			int16_t e = mcmd_vlc_tab[idx];
			int len = e & 15;
			int v = e >> 4;
			r->buf = b << len;
			r->nav -= len;
			return v;
		}
		else
		{
			int v = (int)((b >> 20) & 511);
			r->buf = b << 12;
			r->nav -= 12;
			return (v ^ 256) - 256;
		}
	}
#else
	{
		uint32_t b = r->buf;
		if (!(b & 0x80000000u))
		{
			r->buf = b << 1;
			r->nav -= 1;
			return 0;
		}
		if (!(b & 0x40000000u))
		{
			int v = (int)((b >> 26) & 15);
			r->buf = b << 6;
			r->nav -= 6;
			return (v ^ 8) - 8;
		}
		if (!(b & 0x20000000u))
		{
			int v = (int)((b >> 23) & 63);
			r->buf = b << 9;
			r->nav -= 9;
			return (v ^ 32) - 32;
		}
		{
			int v = (int)((b >> 20) & 511);
			r->buf = b << 12;
			r->nav -= 12;
			return (v ^ 256) - 256;
		}
	}
#endif
}

/* Scale/translate of one record (v1: carried, v2: group grid). */
static void
mcmd_frame_transform(mcmd_t *m, const uint8_t *rec, uint32_t qgroup,
		float scale[3], float trans[3])
{
	int k;

	if (m->version == MCMD_VERSION_2)
	{
		for (k = 0; k < 3; k++)
		{
			scale[k] = m->gscale[qgroup * 3 + k];
			trans[k] = m->gtrans[qgroup * 3 + k];
		}
		return;
	}

	scale[0] = mcmd_rdf32(rec + 1);
	scale[1] = mcmd_rdf32(rec + 5);
	scale[2] = mcmd_rdf32(rec + 9);
	trans[0] = mcmd_rdf32(rec + 13);
	trans[1] = mcmd_rdf32(rec + 17);
	trans[2] = mcmd_rdf32(rec + 21);
}

/*
 * Decode ONE record over ref->out (ref and out may alias: vertex v's
 * output only depends on vertex v's ref, so in-place is safe).
 * qgroup selects the v2 grid. scale/trans always filled. avail is the
 * record's byte length (next framedir entry, or buffer end): it bounds
 * the bit reader so the tail record never reads heap slack.
 */
static int
mcmd_decode_record(mcmd_t *m, const uint8_t *rec, size_t avail, const uint8_t *ref,
		uint8_t *out, float scale[3], float trans[3], uint32_t qgroup)
{
	uint32_t v, c, nbits;
	const uint8_t *body;
	mcmd_bitr_t r;
	int kind, nv;

	kind = rec[0];
	mcmd_frame_transform(m, rec, qgroup, scale, trans);
	body = (m->version == MCMD_VERSION_2) ? rec + 2 : rec + 26;

	if (kind == 0)
	{
		memcpy(out, body, m->num_xyz * 4);
		return 0;
	}
	if (kind != 1)
	{
		m->error = "unknown frame kind";
		return -1;
	}

#if ENABLE_METRICS
	m->steps_decoded++;	/* diagnostic only, not part of the decode */
#endif

	nbits = mcmd_rd32(body);
	r.w = (const uint16_t *)(body + 4);
	r.buf = 0;
	r.nav = 0;

	{
		const uint16_t *wstart = r.w;
		for (v = 0; v < m->num_xyz; v++)
		{
			const uint8_t *rp = ref + v * 4;
			uint8_t *op = out + v * 4;
#if OPT_UNROLL
			if (r.nav < 12) mcmd_refill(&r);
			op[0] = (uint8_t)(rp[0] + mcmd_dec_delta(&r));
			if (r.nav < 12) mcmd_refill(&r);
			op[1] = (uint8_t)(rp[1] + mcmd_dec_delta(&r));
			if (r.nav < 12) mcmd_refill(&r);
			op[2] = (uint8_t)(rp[2] + mcmd_dec_delta(&r));
#else
			for (c = 0; c < 3; c++)
			{
				if (r.nav < 12)
					mcmd_refill(&r);
				op[c] = (uint8_t)(rp[c] + mcmd_dec_delta(&r));
			}
#endif
			if (r.nav < 9)
				mcmd_refill(&r);
#if OPT_LNI_BL
			{
				uint32_t b = r.buf;
				uint32_t take = b >> 31;
				uint32_t newv = (b >> 23) & 0xFF;
				uint32_t mask = 0u - take;
				uint32_t len = 1u + (take << 3);
				op[3] = (uint8_t)((rp[3] & ~mask) | (newv & mask));
				r.buf = b << len;
				r.nav -= (int)len;
			}
#else
			if (r.buf & 0x80000000u)
			{
				op[3] = (uint8_t)((r.buf >> 23) & 0xFF);
				r.buf <<= 9;
				r.nav -= 9;
			}
			else
			{
				op[3] = rp[3];
				r.buf <<= 1;
				r.nav -= 1;
			}
#endif
		}
		if ((uint32_t)((r.w - wstart) * 16 - r.nav) > nbits)
		{
			m->error = "VLC stream overread";
			return -1;
		}
	}
	return 0;
}

/* Locate the run containing frame; returns group index, base in *base. */
static int
mcmd_find_group(mcmd_t *m, int frame, uint32_t *base)
{
	uint32_t g;

	for (g = 0; g < m->num_groups; g++)
	{
		if ((uint32_t)frame >= m->groups[g].first &&
			(uint32_t)frame < m->groups[g].first + m->groups[g].count)
		{
			*base = m->groups[g].first;
			return (int)g;
		}
	}
	return -1;
}

/* Byte length of one frame record: up to the next framedir entry, or
   the buffer end for the last frame. Bounds the bit reader (see
   mcmd_decode_record). */
static size_t
mcmd_rec_avail(mcmd_t *m, const uint8_t *rec, uint32_t frame)
{
	uint32_t off, lim;

	off = (uint32_t)(rec - m->file);

	if (frame + 1 < m->num_frames)
		lim = m->framedir[frame + 1];
	else
		lim = (uint32_t)m->size;

	return (lim > off) ? (size_t)(lim - off) : 0;
}

int
MCMD_DecodeFrom(mcmd_t *m, int target, int startframe,
		const uint8_t *startverts, float scale[3], float trans[3],
		uint8_t *out)
{
	uint32_t base, i;
	const uint8_t *rec, *ref;
	uint8_t *dst;
	float *os, *ot;
	float ds[3], dt[3];
	int g;

	if (target < 0 || (uint32_t)target >= m->num_frames)
	{
		m->error = "frame out of range";
		return -1;
	}

	g = mcmd_find_group(m, target, &base);
	if (g < 0)
	{
		m->error = "frame has no group";
		return -1;
	}

	/* Fast path: resume from a cached frame of the same run. */
	if (startverts && (uint32_t)startframe >= base &&
		(uint32_t)startframe <= (uint32_t)target)
	{
		if (startframe == target)
		{
			rec = m->file + m->framedir[target];
			mcmd_frame_transform(m, rec, (uint32_t)g, scale, trans);
			memcpy(out, startverts, m->num_xyz * 4);
			return 0;
		}
		ref = startverts;
		for (i = (uint32_t)startframe + 1; i <= (uint32_t)target; i++)
		{
			dst = (i == (uint32_t)target) ? out : m->scratch;
			os = (i == (uint32_t)target) ? scale : ds;
			ot = (i == (uint32_t)target) ? trans : dt;
			rec = m->file + m->framedir[i];
			if (mcmd_decode_record(m, rec, mcmd_rec_avail(m, rec, i),
					ref, dst, os, ot, (uint32_t)g))
				return -1;
			ref = dst;
		}
		return 0;
	}

	/*
	 * Full integrate from the group head. Invariant: at step i > base
	 * the scratch holds decoded frame i-1.
	 */
	rec = m->file + m->framedir[base];
	if (rec[0] != 0)
	{
		m->error = "group head is not ABS";
		return -1;
	}
	if (mcmd_decode_record(m, rec, mcmd_rec_avail(m, rec, base), NULL,
			(base == (uint32_t)target) ? out : m->scratch,
			(base == (uint32_t)target) ? scale : ds,
			(base == (uint32_t)target) ? trans : dt, (uint32_t)g))
		return -1;

	for (i = base + 1; i <= (uint32_t)target; i++)
	{
		dst = (i == (uint32_t)target) ? out : m->scratch;
		os = (i == (uint32_t)target) ? scale : ds;
		ot = (i == (uint32_t)target) ? trans : dt;
		rec = m->file + m->framedir[i];
		if (mcmd_decode_record(m, rec, mcmd_rec_avail(m, rec, i),
				m->scratch, dst, os, ot, (uint32_t)g))
			return -1;
	}
	return 0;
}

int
MCMD_Decode(mcmd_t *m, int frame, float scale[3], float trans[3],
		uint8_t *verts)
{
	return MCMD_DecodeFrom(m, frame, -1, NULL, scale, trans, verts);
}

void
MCMD_Close(mcmd_t *m)
{
	if (!m)
		return;
	free(m->groups);
	free(m->framedir);
	free(m->scratch);
	free(m->gscale);
	free(m->gtrans);
	memset(m, 0, sizeof(*m));
}
