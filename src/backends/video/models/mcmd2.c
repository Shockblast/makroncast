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

/* Shared 12-bit VLC lookup table (8 KiB) in StaticPool/globals_island.
   Filled once on the first v3 container; NULL keeps the branchy decoder
   as a safe fallback. Entry layout: (delta << 4) | code_len; a signed
   16-bit `mov.w` load provides sign extension on SH-4. */
static int16_t *mcmd_vlc_tab;
static int mcmd_vlc_inited;

static void
mcmd_vlc_init(void)
{
	mem_buffer_t buf;
	int16_t *tab;
	int i;

	if (mcmd_vlc_inited)
		return;
	mcmd_vlc_inited = 1;

	if (!globals_island)
		return;
	buf = Mem_BufferCreate(globals_island, "mcmd_vlc",
		4096 * (int)sizeof(int16_t), TAG_MODEL);
	if (!buf)
		return;
	tab = (int16_t *)Mem_BufferData(buf);
	if (!tab)
		return;

	for (i = 0; i < 4096; i++)
	{
		int len, v;

		if ((i & 0x800) == 0)
		{
			len = 1;
			v = 0;
		}
		else if ((i & 0x400) == 0)
		{
			len = 6;
			v = (i >> 6) & 15;
			if (v & 8)
				v -= 16;
		}
		else if ((i & 0x200) == 0)
		{
			len = 9;
			v = (i >> 3) & 63;
			if (v & 32)
				v -= 64;
		}
		else
		{
			len = 12;
			v = i & 511;
			if (v & 256)
				v -= 512;
		}
		tab[i] = (int16_t)((v * 16) | len);
	}
	mcmd_vlc_tab = tab;
}

int
MCMD_OpenBuffer(mcmd_t *m, const uint8_t *buffer, long size)
{
	uint32_t magic, version, flags, grpsz, i;
	const uint8_t *g;
	int k, qgrid;

	memset(m, 0, sizeof(*m));

	if (size < MCMD_HEADER_SIZE)
	{
		m->error = "buffer too short";
		return -1;
	}

	magic = mcmd_rd32(buffer);
	version = mcmd_rd32(buffer + 4);
	if (magic != MCMD_MAGIC ||
		(version != MCMD_VERSION_1 && version != MCMD_VERSION_2 &&
		 version != MCMD_VERSION_3))
	{
		m->error = "bad magic/version";
		return -1;
	}
	flags = 0;
	if (version == MCMD_VERSION_3)
	{
		if (size < MCMD_V3_HEADER_SIZE)
		{
			m->error = "buffer too short for v3";
			return -1;
		}
		flags = mcmd_rd32(buffer + MCMD_V3_FLAGS_OFFSET);
		if (flags & ~MCMD_V3_FLAG_QGRID)
		{
			m->error = "bad v3 flags";
			return -1;
		}
	}
	m->version = version;
	m->flags = flags;
	m->qgrid = (version == MCMD_VERSION_2) ||
		(version == MCMD_VERSION_3 && (flags & MCMD_V3_FLAG_QGRID));
	qgrid = m->qgrid ? 1 : 0;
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

	if (qgrid)
	{
		m->gscale = Hunk_Alloc(m->num_groups * 3 * sizeof(float));
		m->gtrans = Hunk_Alloc(m->num_groups * 3 * sizeof(float));
		if (!m->gscale || !m->gtrans)
		{
			m->error = "out of memory";
			return -1;
		}
	}

	grpsz = qgrid ? MCMD_GROUP_SIZE_V2 : MCMD_GROUP_SIZE_V1;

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
		if (qgrid)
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

	if (version == MCMD_VERSION_3)
		mcmd_vlc_init();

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
	const uint8_t *next;	/* next unread byte */
	const uint8_t *end;	/* first byte past the record */
	uint32_t cache;		/* fed bytes, unconsumed bits in low navail */
	int navail;		/* unconsumed bits in cache */
	uint32_t pos;		/* consumed bits (overread check) */
} mcmd_bitr_t;

static uint32_t
mcmd_bmask(int n)
{
	if (n <= 0)
		return 0u;

	if (n >= 32)
		return 0xFFFFFFFFu;

	return (1u << n) - 1u;
}

static uint32_t
mcmd_bpeek(mcmd_bitr_t *r, int n)
{
	int have;

	while (r->navail < n && r->next < r->end)
	{
		r->cache = (r->cache << 8) | *r->next++;
		r->navail += 8;
	}

	if (r->navail >= n)
		return (r->cache >> (r->navail - n)) & mcmd_bmask(n);

	/* Past the record end: present what remains, zero-padded. Valid
	   streams never consume these bits (the overread check below
	   rejects them); determinism beats heap slack. */
	have = (r->navail > 0) ? r->navail : 0;
	return (r->cache & mcmd_bmask(have)) << (n - have);
}

static void
mcmd_bskip(mcmd_bitr_t *r, int n)
{
	r->pos += (uint32_t)n;
	r->navail -= n;
}

static int
mcmd_bget(mcmd_bitr_t *r, int nbits)
{
	int v;

	v = (int)mcmd_bpeek(r, nbits);
	mcmd_bskip(r, nbits);

	return v;
}

/* One VLC delta. Bit patterns (0 | 10+4b | 110+6b | 111+9b):
   w holds the next 12 stream bits MSB-first, each arm consumes its
   prefix. */
static int
mcmd_dec_delta(mcmd_bitr_t *r)
{
	uint32_t w;
	int v;

	w = mcmd_bpeek(r, 12);

	if ((w & 0x800u) == 0)
	{
		mcmd_bskip(r, 1);
		return 0;
	}

	if ((w & 0x400u) == 0)
	{
		v = (int)((w >> 6) & 0xFu);
		mcmd_bskip(r, 6);
		return (v & 8) ? v - 16 : v;
	}

	if ((w & 0x200u) == 0)
	{
		v = (int)((w >> 3) & 0x3Fu);
		mcmd_bskip(r, 9);
		return (v & 32) ? v - 64 : v;
	}

	v = (int)(w & 0x1FFu);
	mcmd_bskip(r, 12);
	return (v & 256) ? v - 512 : v;
}

/* Scale/translate of one record (v1/v3 non-Q: carried in record;
   v2/v3-Q: group grid). */
static void
mcmd_frame_transform(mcmd_t *m, const uint8_t *rec, uint32_t qgroup,
		float scale[3], float trans[3])
{
	const uint8_t *p;
	int k;

	if (m->qgrid)
	{
		for (k = 0; k < 3; k++)
		{
			scale[k] = m->gscale[qgroup * 3 + k];
			trans[k] = m->gtrans[qgroup * 3 + k];
		}
		return;
	}

	p = rec + ((m->version == MCMD_VERSION_3) ? 2 : 1);
	scale[0] = mcmd_rdf32(p + 0);
	scale[1] = mcmd_rdf32(p + 4);
	scale[2] = mcmd_rdf32(p + 8);
	trans[0] = mcmd_rdf32(p + 12);
	trans[1] = mcmd_rdf32(p + 16);
	trans[2] = mcmd_rdf32(p + 20);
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
	body = (m->version == MCMD_VERSION_2) ? rec + 1 : rec + 25;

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
	r.next = body + 4;
	r.end = rec + avail;
	r.cache = 0;
	r.navail = 0;
	r.pos = 0;

	for (v = 0; v < m->num_xyz; v++)
	{
		for (c = 0; c < 3; c++)
		{
			nv = (int)ref[v * 4 + c] + mcmd_dec_delta(&r);
			out[v * 4 + c] = (uint8_t)(nv & 0xFF);
		}
		if (mcmd_bget(&r, 1) == 0)
			out[v * 4 + 3] = ref[v * 4 + 3];
		else
			out[v * 4 + 3] = (uint8_t)mcmd_bget(&r, 8);
	}

	if (r.pos > nbits)
	{
		m->error = "VLC stream overread";
		return -1;
	}
	return 0;
}

/* v3 aligned/word-swapped bit reader. The container stores every
   bitstream as little-endian uint16 words whose value is the next two
   MSB-first stream bytes ((b0 << 8) | b1); an aligned SH-4 `mov.w`
   delivers 16 bits directly, no byte assembly or scratch copy. Reads
   are bounded by the declared nbits (ceil(nbits/16) words) so corrupt
   records zero-pad like the v1/v2 reader instead of reading past the
   file. */
typedef uint16_t mcmd_w16_t __attribute__((__may_alias__, __aligned__(2)));

typedef struct
{
	const mcmd_w16_t *w;
	const mcmd_w16_t *wend;
	uint32_t buf;		/* MSB-aligned pending bits */
	uint32_t fed;		/* bits loaded (incl. zero padding) */
	int nav;		/* valid bits in buf */
} mcmd_bitr_v3_t;

static inline __attribute__((always_inline)) void
mcmd_v3_refill(mcmd_bitr_v3_t *r)
{
	uint16_t v;

	v = 0;
	if (r->w < r->wend)
		v = *r->w++;
	r->buf |= (uint32_t)v << (16 - r->nav);
	r->nav += 16;
	r->fed += 16;
}

static inline __attribute__((always_inline)) int
mcmd_v3_delta_lut(mcmd_bitr_v3_t *r, const int16_t *tab)
{
	int16_t e;
	int len, v;

	e = tab[r->buf >> 20];
	len = e & 15;
	v = e >> 4;
	r->buf <<= len;
	r->nav -= len;
	return v;
}

static inline __attribute__((always_inline)) int
mcmd_v3_delta_branch(mcmd_bitr_v3_t *r)
{
	uint32_t b;
	int v;

	b = r->buf;
	if (!(b & 0x80000000u))
	{
		r->buf = b << 1;
		r->nav -= 1;
		return 0;
	}
	if (!(b & 0x40000000u))
	{
		v = (int)((b >> 26) & 15);
		r->buf = b << 6;
		r->nav -= 6;
		return (v ^ 8) - 8;
	}
	if (!(b & 0x20000000u))
	{
		v = (int)((b >> 23) & 63);
		r->buf = b << 9;
		r->nav -= 9;
		return (v ^ 32) - 32;
	}
	v = (int)((b >> 20) & 511);
	r->buf = b << 12;
	r->nav -= 12;
	return (v ^ 256) - 256;
}

static int
mcmd_decode_record_v3(mcmd_t *m, const uint8_t *rec, size_t avail,
		const uint8_t *ref, uint8_t *out, float scale[3],
		float trans[3], uint32_t qgroup)
{
	const uint8_t *body, *rp;
	const int16_t *tab;
	mcmd_bitr_v3_t r;
	uint32_t nbits, v;
	uint8_t *op;
	int kind;

	(void)avail;
	kind = rec[0];
	mcmd_frame_transform(m, rec, qgroup, scale, trans);
	body = rec + (m->qgrid ? 2 : 26);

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
	m->steps_decoded++;
#endif

	nbits = mcmd_rd32(body);
	r.w = (const mcmd_w16_t *)(body + 4);
	r.wend = r.w + ((nbits + 15u) >> 4);
	r.buf = 0;
	r.fed = 0;
	r.nav = 0;
	tab = mcmd_vlc_tab;

	if (tab)
	{
		for (v = 0; v < m->num_xyz; v++)
		{
			rp = ref + v * 4;
			op = out + v * 4;

			if (r.nav < 12)
				mcmd_v3_refill(&r);
			op[0] = (uint8_t)(rp[0] + mcmd_v3_delta_lut(&r, tab));
			if (r.nav < 12)
				mcmd_v3_refill(&r);
			op[1] = (uint8_t)(rp[1] + mcmd_v3_delta_lut(&r, tab));
			if (r.nav < 12)
				mcmd_v3_refill(&r);
			op[2] = (uint8_t)(rp[2] + mcmd_v3_delta_lut(&r, tab));

			if (r.nav < 9)
				mcmd_v3_refill(&r);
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
		}
	}
	else
	{
		for (v = 0; v < m->num_xyz; v++)
		{
			rp = ref + v * 4;
			op = out + v * 4;

			if (r.nav < 12)
				mcmd_v3_refill(&r);
			op[0] = (uint8_t)(rp[0] + mcmd_v3_delta_branch(&r));
			if (r.nav < 12)
				mcmd_v3_refill(&r);
			op[1] = (uint8_t)(rp[1] + mcmd_v3_delta_branch(&r));
			if (r.nav < 12)
				mcmd_v3_refill(&r);
			op[2] = (uint8_t)(rp[2] + mcmd_v3_delta_branch(&r));

			if (r.nav < 9)
				mcmd_v3_refill(&r);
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
		}
	}

	if (r.fed - (uint32_t)r.nav > nbits)
	{
		m->error = "VLC stream overread";
		return -1;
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

static int
mcmd_decode_record_any(mcmd_t *m, const uint8_t *rec, size_t avail,
		const uint8_t *ref, uint8_t *out, float scale[3],
		float trans[3], uint32_t qgroup)
{
	if (m->version >= MCMD_VERSION_3)
		return mcmd_decode_record_v3(m, rec, avail, ref, out, scale,
			trans, qgroup);
	return mcmd_decode_record(m, rec, avail, ref, out, scale, trans,
		qgroup);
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
	uint8_t *scratch;
	float *os, *ot;
	float ds[3], dt[3];
	int g;

	if (target < 0 || (uint32_t)target >= m->num_frames)
	{
		m->error = "frame out of range";
		return -1;
	}

	scratch = MCMD_ScratchGet((int)m->num_xyz);
	if (!scratch)
	{
		m->error = "out of memory (scratch)";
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
			dst = (i == (uint32_t)target) ? out : scratch;
			os = (i == (uint32_t)target) ? scale : ds;
			ot = (i == (uint32_t)target) ? trans : dt;
			rec = m->file + m->framedir[i];
			if (mcmd_decode_record_any(m, rec, mcmd_rec_avail(m, rec, i),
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
	if (mcmd_decode_record_any(m, rec, mcmd_rec_avail(m, rec, base), NULL,
			(base == (uint32_t)target) ? out : scratch,
			(base == (uint32_t)target) ? scale : ds,
			(base == (uint32_t)target) ? trans : dt, (uint32_t)g))
		return -1;

	for (i = base + 1; i <= (uint32_t)target; i++)
	{
		dst = (i == (uint32_t)target) ? out : scratch;
		os = (i == (uint32_t)target) ? scale : ds;
		ot = (i == (uint32_t)target) ? trans : dt;
		rec = m->file + m->framedir[i];
		if (mcmd_decode_record_any(m, rec, mcmd_rec_avail(m, rec, i),
				scratch, dst, os, ot, (uint32_t)g))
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
