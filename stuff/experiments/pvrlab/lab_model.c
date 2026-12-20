/*
 * pvrlab - model loading / decoding / lerp.
 *
 * Portable C (no KOS, no Quake headers): host gcc can syntax-check and
 * exercise it against the packed manifest. Timing beacons call
 * lab_now_us(), supplied by the platform (KOS timer / host stub).
 */
#include "lab.h"

#include <string.h>
#include <stdlib.h>

#define MCMD_MAGIC 0x444D434DU
#define MD2_MAGIC  0x32504449U

lab_model_t lab_model_state[LAB_MAX_MODELS];
int lab_models_ready;

uint64_t lab_now_us(void);	/* platform hook */

static uint32_t
rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static float
rdf32(const uint8_t *p)
{
	uint32_t u = rd32(p);
	float f;
	memcpy(&f, &u, 4);
	return f;
}

/* ---- MCMD2 decoder (word-fed bit reader, engine twin) ------------------ */

typedef struct {
	const uint8_t *next;
	const uint8_t *end;
	uint32_t cache;
	int navail;
	uint32_t pos;
} lab_bitr_t;

static uint32_t
lab_bmask(int n)
{
	if (n <= 0)
		return 0;
	if (n >= 32)
		return 0xFFFFFFFFU;
	return (1U << n) - 1U;
}

static uint32_t
lab_bpeek(lab_bitr_t *r, int n)
{
	int have;

	while (r->navail < n && r->next < r->end)
	{
		r->cache = (r->cache << 8) | *r->next++;
		r->navail += 8;
	}
	if (r->navail >= n)
		return (r->cache >> (r->navail - n)) & lab_bmask(n);
	have = (r->navail > 0) ? r->navail : 0;
	return (r->cache & lab_bmask(have)) << (n - have);
}

static void
lab_bskip(lab_bitr_t *r, int n)
{
	r->pos += (uint32_t)n;
	r->navail -= n;
}

static int
lab_bget(lab_bitr_t *r, int n)
{
	int v = (int)lab_bpeek(r, n);
	lab_bskip(r, n);
	return v;
}

static int
lab_dec_delta(lab_bitr_t *r)
{
	uint32_t w = lab_bpeek(r, 12);
	int v;

	if ((w & 0x800U) == 0) {
		lab_bskip(r, 1);
		return 0;
	}
	if ((w & 0x400U) == 0) {
		v = (int)((w >> 6) & 0xFU);
		lab_bskip(r, 6);
		return (v & 8) ? v - 16 : v;
	}
	if ((w & 0x200U) == 0) {
		v = (int)((w >> 3) & 0x3FU);
		lab_bskip(r, 9);
		return (v & 32) ? v - 64 : v;
	}
	v = (int)(w & 0x1FFU);
	lab_bskip(r, 12);
	return (v & 256) ? v - 512 : v;
}

static void
lab_mcmd_frame_transform(const lab_model_t *m, const uint8_t *rec,
			 uint32_t qgroup, float scale[3], float trans[3])
{
	if (m->mc_version == 2) {
		const uint8_t *g = m->mc_data + m->mc_ofs_groups +
			qgroup * m->mc_group_size;
		int k;
		for (k = 0; k < 3; k++) {
			scale[k] = rdf32(g + 24 + k * 4);
			trans[k] = rdf32(g + 36 + k * 4);
		}
		return;
	}
	scale[0] = rdf32(rec + 1);
	scale[1] = rdf32(rec + 5);
	scale[2] = rdf32(rec + 9);
	trans[0] = rdf32(rec + 13);
	trans[1] = rdf32(rec + 17);
	trans[2] = rdf32(rec + 21);
}

static int
lab_mcmd_decode_record(lab_model_t *m, const uint8_t *rec, size_t avail,
		       const uint8_t *ref, uint8_t *out,
		       float scale[3], float trans[3], uint32_t qgroup)
{
	uint32_t v, c, nbits;
	const uint8_t *body;
	lab_bitr_t r;
	int kind, nv;

	kind = rec[0];
	lab_mcmd_frame_transform(m, rec, qgroup, scale, trans);
	body = (m->mc_version == 2) ? rec + 1 : rec + 25;

	if (kind == 0) {
		memcpy(out, body, (size_t)m->nxyz * 4);
		return 0;
	}
	if (kind != 1)
		return -1;

	nbits = rd32(body);
	r.next = body + 4;
	r.end = rec + avail;
	r.cache = 0;
	r.navail = 0;
	r.pos = 0;

	for (v = 0; v < (uint32_t)m->nxyz; v++) {
		for (c = 0; c < 3; c++) {
			nv = (int)ref[v * 4 + c] + lab_dec_delta(&r);
			out[v * 4 + c] = (uint8_t)(nv & 0xFF);
		}
		if (lab_bget(&r, 1) == 0)
			out[v * 4 + 3] = ref[v * 4 + 3];
		else
			out[v * 4 + 3] = (uint8_t)lab_bget(&r, 8);
	}
	if (r.pos > nbits)
		return -1;
	return 0;
}

static int
lab_mcmd_find_group(const lab_model_t *m, int frame, uint32_t *base)
{
	int g;
	for (g = 0; g < m->ngroups[LAB_SRC_MCMD2]; g++) {
		uint32_t first = m->groups[LAB_SRC_MCMD2][g].first;
		uint32_t count = m->groups[LAB_SRC_MCMD2][g].count;
		if ((uint32_t)frame >= first && (uint32_t)frame < first + count) {
			*base = first;
			return g;
		}
	}
	return -1;
}

static uint32_t
lab_mcmd_framedir(const lab_model_t *m, int frame)
{
	return rd32(m->mc_data + m->mc_ofs_framedir + (uint32_t)frame * 4);
}

static size_t
lab_mcmd_rec_avail(const lab_model_t *m, const uint8_t *rec, int frame)
{
	uint32_t off = (uint32_t)(rec - m->mc_data);
	uint32_t lim = (frame + 1 < m->nframes) ?
		lab_mcmd_framedir(m, frame + 1) :
		m->asset->mcmd2_size;
	return (lim > off) ? (size_t)(lim - off) : 0;
}

/* Decode target from startframe/startverts (or group head if startverts NULL).
 * Returns 0 on success. *records / *steps give decoder work performed. */
static int
lab_mcmd_decode_from(lab_model_t *m, int target, int startframe,
		     const uint8_t *startverts,
		     float scale[3], float trans[3], uint8_t *out,
		     uint32_t *records, uint32_t *steps)
{
	uint32_t base, i;
	int g;
	const uint8_t *rec, *ref;
	uint8_t *dst;
	float ds[3], dt[3];

	if (target < 0 || (uint32_t)target >= (uint32_t)m->nframes)
		return -1;
	g = lab_mcmd_find_group(m, target, &base);
	if (g < 0)
		return -1;

	*records = 0;
	*steps = 0;

	if (startverts && (uint32_t)startframe >= base &&
	    (uint32_t)startframe <= (uint32_t)target) {
		if (startframe == target) {
			rec = m->mc_data + lab_mcmd_framedir(m, target);
			lab_mcmd_frame_transform(m, rec, (uint32_t)g, scale, trans);
			memcpy(out, startverts, (size_t)m->nxyz * 4);
			return 0;
		}
		ref = startverts;
		for (i = (uint32_t)startframe + 1; i <= (uint32_t)target; i++) {
			dst = (i == (uint32_t)target) ? out : m->scratch;
			rec = m->mc_data + lab_mcmd_framedir(m, (int)i);
			if (lab_mcmd_decode_record(m, rec,
					lab_mcmd_rec_avail(m, rec, (int)i),
					ref, dst,
					(i == (uint32_t)target) ? scale : ds,
					(i == (uint32_t)target) ? trans : dt,
					(uint32_t)g))
				return -1;
			ref = dst;
			(*records)++;
			(*steps)++;
		}
		return 0;
	}

	/* Integrate from the group head. */
	rec = m->mc_data + lab_mcmd_framedir(m, (int)base);
	if (rec[0] != 0)
		return -1;
	if (lab_mcmd_decode_record(m, rec,
			lab_mcmd_rec_avail(m, rec, (int)base), NULL,
			(base == (uint32_t)target) ? out : m->scratch,
			(base == (uint32_t)target) ? scale : ds,
			(base == (uint32_t)target) ? trans : dt, (uint32_t)g))
		return -1;
	(*records)++;
	for (i = base + 1; i <= (uint32_t)target; i++) {
		dst = (i == (uint32_t)target) ? out : m->scratch;
		rec = m->mc_data + lab_mcmd_framedir(m, (int)i);
		if (lab_mcmd_decode_record(m, rec,
				lab_mcmd_rec_avail(m, rec, (int)i),
				m->scratch, dst,
				(i == (uint32_t)target) ? scale : ds,
				(i == (uint32_t)target) ? trans : dt,
				(uint32_t)g))
			return -1;
		(*records)++;
		(*steps)++;
	}
	return 0;
}

/* ---- MD2 / MCMD2 header parsing ---------------------------------------- */

static void
lab_parse_md2_groups(lab_model_t *m)
{
	int f;
	const uint8_t *d = m->asset->md2;
	uint32_t cur_first = 0, cur_count = 0;
	char cur[17];

	m->ngroups[LAB_SRC_MD2] = 0;
	memset(cur, 0, sizeof(cur));
	for (f = 0; f < m->nframes; f++) {
		const uint8_t *p = d + m->md2_ofs_frames +
			(uint32_t)f * m->md2_framesize + 24;
		char name[17];
		int len;
		memcpy(name, p, 16);
		name[16] = 0;
		len = (int)strlen(name);
		while (len > 0 && name[len - 1] >= '0' && name[len - 1] <= '9') {
			name[--len] = 0;
		}
		if (f == 0 || strcmp(name, cur) != 0) {
			if (f > 0 && m->ngroups[LAB_SRC_MD2] < LAB_MAX_GROUPS) {
				int g = m->ngroups[LAB_SRC_MD2]++;
				m->groups[LAB_SRC_MD2][g].first = cur_first;
				m->groups[LAB_SRC_MD2][g].count = cur_count;
				memcpy(m->groups[LAB_SRC_MD2][g].name, cur,
				       sizeof(m->groups[LAB_SRC_MD2][g].name));
				m->groups[LAB_SRC_MD2][g].name[15] = 0;
			}
			memcpy(cur, name, 17);
			cur_first = (uint32_t)f;
			cur_count = 1;
		} else {
			cur_count++;
		}
	}
	if (cur_count && m->ngroups[LAB_SRC_MD2] < LAB_MAX_GROUPS) {
		int g = m->ngroups[LAB_SRC_MD2]++;
		m->groups[LAB_SRC_MD2][g].first = cur_first;
		m->groups[LAB_SRC_MD2][g].count = cur_count;
		memcpy(m->groups[LAB_SRC_MD2][g].name, cur,
		       sizeof(m->groups[LAB_SRC_MD2][g].name));
		m->groups[LAB_SRC_MD2][g].name[15] = 0;
	}
}

static void
lab_parse_mcmd_groups(lab_model_t *m)
{
	uint32_t g;
	const uint8_t *d = m->asset->mcmd2;

	m->ngroups[LAB_SRC_MCMD2] = 0;
	m->mc_group_size = (m->mc_version == 2) ? 48 : 24;
	for (g = 0; g < m->mc_ngroups && g < LAB_MAX_GROUPS; g++) {
		const uint8_t *p = d + m->mc_ofs_groups + g * m->mc_group_size;
		int gi = m->ngroups[LAB_SRC_MCMD2]++;
		m->groups[LAB_SRC_MCMD2][gi].first = rd32(p + 16);
		m->groups[LAB_SRC_MCMD2][gi].count = rd32(p + 20);
		memcpy(m->groups[LAB_SRC_MCMD2][gi].name, p, 16);
		m->groups[LAB_SRC_MCMD2][gi].name[15] = 0;
	}
}

void
lab_model_init_all(void)
{
	int i;
	if (lab_models_ready)
		return;
	for (i = 0; i < lab_num_models; i++) {
		lab_model_t *m = &lab_model_state[i];
		const lab_model_asset_t *a = &lab_models[i];
		const uint8_t *md = a->md2;
		const uint8_t *mc = a->mcmd2;
		int k;

		memset(m, 0, sizeof(*m));
		m->asset = a;
		m->skinw = (int)rd32(md + 8);
		m->skinh = (int)rd32(md + 12);
		m->md2_framesize = rd32(md + 16);
		m->nskins = (int)rd32(md + 20);
		m->nxyz = (int)rd32(md + 24);
		m->nst = (int)rd32(md + 28);
		m->ntris = (int)rd32(md + 32);
		m->nglcmds = (int)rd32(md + 36);
		m->nframes = (int)rd32(md + 40);
		m->md2_ofs_frames = rd32(md + 56);
		m->glcmds = (const int32_t *)(md + rd32(md + 60));
		m->st = (const int16_t *)(md + rd32(md + 48));

		if (rd32(mc) != MCMD_MAGIC)
			continue;
		m->mc_version = rd32(mc + 4);
		m->mc_data = mc;
		m->mc_ngroups = rd32(mc + 28);
		m->mc_ofs_groups = rd32(mc + 48);
		m->mc_ofs_framedir = rd32(mc + 52);
		m->mc_nframes = rd32(mc + 24);
		if ((int)m->mc_nframes != m->nframes)
			m->mc_nframes = (uint32_t)m->nframes;
		m->cache_slots = LAB_CACHE_SLOTS_DEF;
		for (k = 0; k < LAB_CACHE_SLOTS_MAX; k++) {
			m->cache_frame[k] = 0xFFFFFFFFU;
			m->cache_lru[k] = 0;
		}
		for (k = 0; k < 2; k++) {
			m->frozen_scale[k][0] = 0;
			m->frozen_frame[k] = 0xFFFFFFFFU;
		}

		lab_parse_md2_groups(m);
		lab_parse_mcmd_groups(m);
	}
	lab_models_ready = 1;
}

void
lab_model_set_cache_slots(int slots)
{
	int i, k;
	if (slots < 2)
		slots = 2;
	if (slots > LAB_CACHE_SLOTS_MAX)
		slots = LAB_CACHE_SLOTS_MAX;
	for (i = 0; i < lab_num_models; i++) {
		lab_model_t *m = &lab_model_state[i];
		m->cache_slots = slots;
		for (k = 0; k < LAB_CACHE_SLOTS_MAX; k++) {
			m->cache_frame[k] = 0xFFFFFFFFU;
			m->cache_lru[k] = 0;
		}
		m->lru_clock = 0;
		m->frozen_ready = 0;
		m->frozen_frame[0] = m->frozen_frame[1] = 0xFFFFFFFFU;
	}
}

int
lab_model_groups(const lab_model_t *m, lab_source_t src)
{
	return m->ngroups[src];
}

const char *
lab_model_group_name(const lab_model_t *m, lab_source_t src, int group)
{
	if (!m || group < 0 || group >= m->ngroups[src])
		return "?";
	return m->groups[src][group].name;
}

void
lab_model_group_range(const lab_model_t *m, lab_source_t src, int group,
		      uint32_t *first, uint32_t *count)
{
	int n = m->ngroups[src];
	if (n <= 0) {
		*first = 0;
		*count = 1;
		return;
	}
	if (group < 0 || group >= n)
		group = 0;
	*first = m->groups[src][group].first;
	*count = m->groups[src][group].count;
}

void
lab_model_decode_stats_reset(lab_decode_stats_t *st)
{
	memset(st, 0, sizeof(*st));
}

static const uint8_t *
lab_md2_frame_ptr(const lab_model_t *m, int frame, float scale[3],
		  float trans[3])
{
	const uint8_t *f;
	if (frame < 0 || frame >= m->nframes)
		frame = 0;
	f = m->asset->md2 + m->md2_ofs_frames +
		(uint32_t)frame * m->md2_framesize;
	scale[0] = rdf32(f + 0);
	scale[1] = rdf32(f + 4);
	scale[2] = rdf32(f + 8);
	trans[0] = rdf32(f + 12);
	trans[1] = rdf32(f + 16);
	trans[2] = rdf32(f + 20);
	return f + 40;
}

static int
lab_cache_lookup(lab_model_t *m, int frame)
{
	int i;
	for (i = 0; i < m->cache_slots; i++) {
		if (m->cache_frame[i] == (uint32_t)frame)
			return i;
	}
	return -1;
}

static int
lab_cache_pick_victim(lab_model_t *m, int keep)
{
	int i, best;
	uint32_t best_lru = 0xFFFFFFFFU;

	for (i = 0; i < m->cache_slots; i++) {
		if (m->cache_frame[i] == 0xFFFFFFFFU)
			return i;
	}
	best = -1;
	for (i = 0; i < m->cache_slots; i++) {
		if (i == keep)
			continue;
		if (best < 0 || m->cache_lru[i] < best_lru) {
			best_lru = m->cache_lru[i];
			best = i;
		}
	}
	return best < 0 ? 0 : best;
}

const uint8_t *
lab_model_get_frame(lab_model_t *m, lab_source_t src,
		    lab_decode_mode_t dmode, int frame,
		    uint8_t *tmpbuf, float scale[3], float trans[3],
		    lab_decode_stats_t *stats)
{
	uint64_t t0, t1;
	uint32_t records = 0, steps = 0;

	stats->calls++;

	if (src == LAB_SRC_MD2) {
		stats->hits++;
		return lab_md2_frame_ptr(m, frame, scale, trans);
	}

	if (frame < 0 || frame >= m->nframes)
		frame = 0;

	if (dmode == LAB_DEC_OFF) {
		int slot = -1, k;
		for (k = 0; k < 2; k++) {
			if (m->frozen_frame[k] == (uint32_t)frame) {
				slot = k;
				break;
			}
		}
		if (slot < 0) {
			slot = (m->frozen_frame[0] == 0xFFFFFFFFU) ? 0 : 1;
			t0 = lab_now_us();
			if (lab_mcmd_decode_from(m, frame, -1, NULL,
					m->frozen_scale[slot],
					m->frozen_trans[slot],
					m->frozen[slot], &records, &steps)) {
				stats->records += records;
				stats->steps += steps;
				return NULL;
			}
			t1 = lab_now_us();
			m->frozen_frame[slot] = (uint32_t)frame;
			stats->decode_us += (t1 - t0);
			stats->records += records;
			stats->steps += steps;
			stats->cold++;
			stats->misses++;
		} else {
			stats->hits++;
		}
		scale[0] = m->frozen_scale[slot][0];
		scale[1] = m->frozen_scale[slot][1];
		scale[2] = m->frozen_scale[slot][2];
		trans[0] = m->frozen_trans[slot][0];
		trans[1] = m->frozen_trans[slot][1];
		trans[2] = m->frozen_trans[slot][2];
		return m->frozen[slot];
	}

	if (dmode == LAB_DEC_FULL) {
		uint32_t base = 0;
		t0 = lab_now_us();
		if (lab_mcmd_decode_from(m, frame, -1, NULL, scale, trans,
					 tmpbuf, &records, &steps)) {
			stats->records += records;
			stats->steps += steps;
			return NULL;
		}
		t1 = lab_now_us();
		stats->decode_us += (t1 - t0);
		stats->records += records;
		stats->steps += steps;
		stats->misses++;
		stats->cold++;
		(void)base;
		return tmpbuf;
	}

	/* RESUME cache */
	{
		int hit = lab_cache_lookup(m, frame);
		int slot, anchor = -1;
		uint32_t anchor_frame = 0;

		if (hit >= 0) {
			uint32_t base;
			int g;
			stats->hits++;
			m->lru_clock++;
			m->cache_lru[hit] = m->lru_clock;
			g = lab_mcmd_find_group(m, frame, &base);
			if (g < 0)
				g = 0;
			lab_mcmd_frame_transform(m,
				m->mc_data + lab_mcmd_framedir(m, frame),
				(uint32_t)g, scale, trans);
			return m->cache_data[hit];
		}

		stats->misses++;
		/* Find best cached anchor in same group <= target. */
		{
			uint32_t base = 0;
			int g = lab_mcmd_find_group(m, frame, &base);
			int i;
			uint32_t bestf = base;
			int found = 0;
			(void)g;
			for (i = 0; i < m->cache_slots; i++) {
				uint32_t cf = m->cache_frame[i];
				if (cf == 0xFFFFFFFFU)
					continue;
				if (cf >= base && cf <= (uint32_t)frame &&
				    (!found || cf > bestf)) {
					bestf = cf;
					anchor = i;
					found = 1;
				}
			}
			if (found) {
				anchor_frame = bestf;
			} else {
				anchor_frame = base;
				anchor = -1;
				stats->cold++;
			}
		}

		slot = lab_cache_pick_victim(m, anchor);
		if (m->cache_frame[slot] != 0xFFFFFFFFU)
			stats->evictions++;
		m->cache_frame[slot] = 0xFFFFFFFFU;
		t0 = lab_now_us();
		if (lab_mcmd_decode_from(m, frame,
				anchor >= 0 ? (int)anchor_frame : -1,
				anchor >= 0 ? m->cache_data[anchor] : NULL,
				scale, trans, m->cache_data[slot],
				&records, &steps)) {
			stats->records += records;
			stats->steps += steps;
			return NULL;
		}
		t1 = lab_now_us();
		stats->decode_us += (t1 - t0);
		stats->records += records;
		stats->steps += steps;
		m->cache_frame[slot] = (uint32_t)frame;
		m->lru_clock++;
		m->cache_lru[slot] = m->lru_clock;
		return m->cache_data[slot];
	}
}

void
lab_model_lerp(const lab_model_t *m, const uint8_t *va, const uint8_t *vb,
	       float frac, const float ta[3], const float sa[3],
	       const float tb[3], const float sb[3], float *out)
{
	int i;
	float back = 1.0f - frac;
	float t[3];
	float bv[3], fv[3];

	for (i = 0; i < 3; i++) {
		t[i] = ta[i] * back + tb[i] * frac;
		bv[i] = sa[i] * back;
		fv[i] = sb[i] * frac;
	}
	for (i = 0; i < m->nxyz; i++) {
		if (!va || !vb) {
			out[i * 3 + 0] = out[i * 3 + 1] = out[i * 3 + 2] = 0;
			continue;
		}
		out[i * 3 + 0] = t[0] + va[i * 4 + 0] * bv[0] +
			vb[i * 4 + 0] * fv[0];
		out[i * 3 + 1] = t[1] + va[i * 4 + 1] * bv[1] +
			vb[i * 4 + 1] * fv[1];
		out[i * 3 + 2] = t[2] + va[i * 4 + 2] * bv[2] +
			vb[i * 4 + 2] * fv[2];
	}
}

/* ---- glowmask GLMS v1 --------------------------------------------------- */
int
lab_mask_for_skin(const lab_model_asset_t *a, int skin, const uint8_t **soup)
{
	const uint8_t *d = a->glowmask;
	uint32_t ver, nsk, i, off;
	uint32_t ntris[LAB_MAX_SKINS];

	if (soup)
		*soup = NULL;
	if (!d || a->glowmask_size < 12)
		return -1;
	if (memcmp(d, "GLMS", 4) != 0)
		return -1;
	ver = rd32(d + 4);
	nsk = rd32(d + 8);
	if (ver != 1 || nsk == 0 || nsk > LAB_MAX_SKINS ||
	    (int)nsk != a->nskins)
		return -1;
	if (skin < 0 || (uint32_t)skin >= nsk)
		return -1;
	off = 12 + nsk * 4;
	for (i = 0; i < nsk; i++) {
		ntris[i] = rd32(d + 12 + i * 4);
		if (i < (uint32_t)skin)
			off += ntris[i] * 36;
	}
	if (off + ntris[skin] * 36 > a->glowmask_size)
		return -1;
	if (soup)
		*soup = d + off;
	return (int)ntris[skin];
}

void
lab_mask_tri(const uint8_t *p, float u[3], float v[3], uint16_t xyz[3])
{
	int k;
	for (k = 0; k < 3; k++) {
		const uint8_t *q = p + k * 12;
		memcpy(&u[k], q, 4);
		memcpy(&v[k], q + 4, 4);
		memcpy(&xyz[k], q + 8, 2);
	}
}

