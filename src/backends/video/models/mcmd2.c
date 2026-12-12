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

/* One VLC delta. Bit patterns mirror SPEC.md and the old decoder
   exactly (0 | 10+4b | 110+6b | 111+9b): w holds the next 12 stream
   bits MSB-first, each arm consumes what the old loop consumed. */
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
