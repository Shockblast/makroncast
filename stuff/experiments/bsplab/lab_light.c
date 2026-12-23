/*
 * bsplab - static lightmap atlas baker + per-vertex lighting/glow colors.
 *
 * Experimental CPU/GPU cost model for the lab:
 *   - LM_PIXEL uses the baked 128x128 twiddled RGB565 atlases (second pass)
 *   - LM_VERTEX uses precomputed per-vertex light colors (single base pass)
 *   - GLOW_VERTEX uses precomputed per-vertex glow colors as PVR offset color
 *
 * Lightmap math mirrors the shared engine builder at style phase 0 (stock
 * Quake II lightstyle patterns). No dynamic lights or style animation here.
 */
#include "lab_bsp.h"

#include <kos.h>
#include <kos/timer.h>
#include <dc/pvr.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define LM_BLOCK LAB_LM_BLOCK
#define LM_MAX   LAB_LM_MAX_ATLAS

static const char *const lm_patterns[12] = {
	"m",
	"mmnmmommommnonmmonqnmmo",
	"abcdefghijklmnopqrstuvwxyzyxwvutsrqponmlkjihgfedcba",
	"mmmmmaaaaammmmmaaaaaabcdefgabcdefg",
	"mamamamamama",
	"jklmnopqrstuvwxyzyxwvutsrqponmlkj",
	"nmonqnmomnmomomno",
	"mmmaaaabcdefgmmmmaaaammmaamm",
	"mmmaaammmaaammmabcdefaaaammmmabcdefmmmaaaa",
	"aaaaaaaazzzzzzzz",
	"mmamammmmammamamaaamammma",
	"abcdefghijklmnopqrrqponmlkjihgfedcba",
};

static void
lm_style_weights(float w[64])
{
	int i;
	char c;
	float v;

	for (i = 0; i < 64; i++)
		w[i] = 1.0f;
	for (i = 0; i < 12; i++) {
		c = lm_patterns[i][0];
		v = (float)(c - 'a') / (float)('m' - 'a');
		w[i] = v;
	}
	w[63] = 0.0f;	/* stock style 63: "a" */
}

static int
lm_alloc_block(int *allocated, int w, int h, int *x, int *y)
{
	int i, j, best, best2;

	best = LM_BLOCK;
	for (i = 0; i <= LM_BLOCK - w; i++) {
		best2 = 0;
		for (j = 0; j < w; j++) {
			if (allocated[i + j] >= best)
				break;
			if (allocated[i + j] > best2)
				best2 = allocated[i + j];
		}
		if (j == w) {
			*x = i;
			*y = best = best2;
		}
	}
	if (best + h > LM_BLOCK)
		return 0;
	for (i = 0; i < w; i++)
		allocated[*x + i] = best + h;
	return 1;
}

static uint16_t
lm_pack565(int r, int g, int b)
{
	if (r < 0) r = 0; else if (r > 255) r = 255;
	if (g < 0) g = 0; else if (g > 255) g = 255;
	if (b < 0) b = 0; else if (b > 255) b = 255;
	return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static int
lm_upload_atlas(lab_map_t *m, const uint16_t *pix, const uint8_t *pix8)
{
	lab_tex_t *arr, *t;
	pvr_ptr_t base;
	uint32_t alloc;

	if (m->n_lm_atlas >= LM_MAX)
		return 0;
	arr = (lab_tex_t *)realloc(m->lm_atlas,
		(size_t)(m->n_lm_atlas + 1) * sizeof(lab_tex_t));
	if (!arr)
		return 0;
	m->lm_atlas = arr;
	t = &m->lm_atlas[m->n_lm_atlas];
	memset(t, 0, sizeof(*t));
	t->vram = lab_vram_alloc(LM_BLOCK * LM_BLOCK * 2, &base, &alloc);
	if (!t->vram)
		return 0;
	pvr_txr_load_ex(pix, t->vram, LM_BLOCK, LM_BLOCK,
			PVR_TXRLOAD_16BPP);
	t->vram_base = base;
	t->fmt = PVR_TXRFMT_TWIDDLED | PVR_TXRFMT_RGB565;
	t->upload_w = t->upload_h = LM_BLOCK;
	t->width = t->height = LM_BLOCK;
	t->bytes = alloc;
	t->ok = 1;
	t->kind = 0;

	arr = (lab_tex_t *)realloc(m->lm_i_atlas,
		(size_t)(m->n_lm_i_atlas + 1) * sizeof(lab_tex_t));
	if (!arr) {
		pvr_mem_free(t->vram_base);
		memset(t, 0, sizeof(*t));
		return 0;
	}
	m->lm_i_atlas = arr;
	t = &m->lm_i_atlas[m->n_lm_i_atlas];
	memset(t, 0, sizeof(*t));
	t->vram = lab_vram_alloc(LM_BLOCK * LM_BLOCK, &base, &alloc);
	if (!t->vram) {
		t = &m->lm_atlas[m->n_lm_atlas];
		pvr_mem_free(t->vram_base);
		memset(t, 0, sizeof(*t));
		return 0;
	}
	pvr_txr_load_ex(pix8, t->vram, LM_BLOCK, LM_BLOCK,
			PVR_TXRLOAD_8BPP);
	t->vram_base = base;
	t->fmt = PVR_TXRFMT_PAL8BPP | PVR_TXRFMT_8BPP_PAL(1);
	t->upload_w = t->upload_h = LM_BLOCK;
	t->width = t->height = LM_BLOCK;
	t->bytes = alloc;
	t->ok = 1;
	t->kind = 1;

	m->lm_vram_rgb += m->lm_atlas[m->n_lm_atlas].bytes;
	m->lm_vram_int += m->lm_i_atlas[m->n_lm_i_atlas].bytes;
	m->n_lm_atlas++;
	m->n_lm_i_atlas++;
	return 1;
}

typedef struct {
	int32_t si;
	int32_t area;
} lm_order_t;

static int
lm_order_cmp(const void *a, const void *b)
{
	const lm_order_t *oa = (const lm_order_t *)a;
	const lm_order_t *ob = (const lm_order_t *)b;
	if (oa->area > ob->area) return -1;
	if (oa->area < ob->area) return 1;
	return oa->si - ob->si;
}

static int
lm_surface_dims(const lab_map_t *m, const lab_surface_t *s,
		int *smax, int *tmax, int *nummaps, int *total)
{
	const lab_texinfo_t *ti;
	int i, n;

	if (!m->lightdata || !s->samples || s->lightofs < 0)
		return 0;
	if (s->texinfo_idx < 0 || s->texinfo_idx >= m->ntexinfo)
		return 0;
	ti = &m->texinfo[s->texinfo_idx];
	if ((ti->flags & 0x3c) || (s->flags & 0x14))
		return 0;	/* sky/warp/trans33/trans66/drawturb */
	if (s->extents[0] < 0 || s->extents[1] < 0)
		return 0;
	*smax = (s->extents[0] >> 4) + 1;
	*tmax = (s->extents[1] >> 4) + 1;
	if (*smax <= 0 || *tmax <= 0 ||
	    *smax > LM_BLOCK || *tmax > LM_BLOCK)
		return 0;
	n = 0;
	for (i = 0; i < 4 && s->styles[i] != 255; i++)
		n++;
	if (n <= 0)
		return 0;
	*nummaps = n;
	*total = n * (*smax) * (*tmax) * 3;
	if ((uint64_t)s->lightofs + (uint64_t)*total >
	    (uint64_t)m->lightdata_len)
		return 0;
	return 1;
}

static uint32_t
lm_vertex_color(const lab_surface_t *s, const lab_texinfo_t *ti,
		const float sw[64], int smax, int tmax, int total,
		const float pos[3])
{
	float sd, td, r, g, b;
	int ls, lt, maps;

	sd = pos[0] * ti->vecs[0][0] + pos[1] * ti->vecs[0][1] +
	     pos[2] * ti->vecs[0][2] + ti->vecs[0][3] - s->texturemins[0];
	td = pos[0] * ti->vecs[1][0] + pos[1] * ti->vecs[1][1] +
	     pos[2] * ti->vecs[1][2] + ti->vecs[1][3] - s->texturemins[1];
	ls = (int)(sd * (1.0f / 16.0f));
	lt = (int)(td * (1.0f / 16.0f));
	if (ls < 0) ls = 0; else if (ls >= smax) ls = smax - 1;
	if (lt < 0) lt = 0; else if (lt >= tmax) lt = tmax - 1;
	r = g = b = 0.0f;
	for (maps = 0; maps < 4 && s->styles[maps] != 255; maps++) {
		uint8_t *lm = (uint8_t *)s->samples +
			(size_t)(maps * (total / 3) + lt * smax + ls) * 3;
		float sc = sw[s->styles[maps] < 64 ? s->styles[maps] : 0];
		r += (float)lm[0] * sc;
		g += (float)lm[1] * sc;
		b += (float)lm[2] * sc;
	}
	{
		int ir = (int)r, ig = (int)g, ib = (int)b;
		int mx;
		if (ir < 0) ir = 0;
		if (ig < 0) ig = 0;
		if (ib < 0) ib = 0;
		mx = ir > ig ? ir : ig;
		if (ib > mx) mx = ib;
		if (mx > 255) {
			float k = 255.0f / (float)mx;
			ir = (int)(ir * k);
			ig = (int)(ig * k);
			ib = (int)(ib * k);
		}
		if (ir > 255) ir = 255;
		if (ig > 255) ig = 255;
		if (ib > 255) ib = 255;
		return 0xff000000u | ((uint32_t)ir << 16) |
		       ((uint32_t)ig << 8) | (uint32_t)ib;
	}
}

static uint32_t
lm_vertex_chroma(const lab_surface_t *s, const lab_texinfo_t *ti,
		 const float sw[64], int smax, int tmax, int total,
		 const float pos[3])
{
	float sd, td, r, g, b;
	int ls, lt, maps;

	sd = pos[0] * ti->vecs[0][0] + pos[1] * ti->vecs[0][1] +
	     pos[2] * ti->vecs[0][2] + ti->vecs[0][3] - s->texturemins[0];
	td = pos[0] * ti->vecs[1][0] + pos[1] * ti->vecs[1][1] +
	     pos[2] * ti->vecs[1][2] + ti->vecs[1][3] - s->texturemins[1];
	ls = (int)(sd * (1.0f / 16.0f));
	lt = (int)(td * (1.0f / 16.0f));
	if (ls < 0) ls = 0; else if (ls >= smax) ls = smax - 1;
	if (lt < 0) lt = 0; else if (lt >= tmax) lt = tmax - 1;
	r = g = b = 0.0f;
	for (maps = 0; maps < 4 && s->styles[maps] != 255; maps++) {
		uint8_t *lm = (uint8_t *)s->samples +
			(size_t)(maps * (total / 3) + lt * smax + ls) * 3;
		float sc = sw[s->styles[maps] < 64 ? s->styles[maps] : 0];
		r += (float)lm[0] * sc;
		g += (float)lm[1] * sc;
		b += (float)lm[2] * sc;
	}
	{
		int ir = (int)r, ig = (int)g, ib = (int)b;
		int mx;
		float k;
		if (ir < 0) ir = 0;
		if (ig < 0) ig = 0;
		if (ib < 0) ib = 0;
		mx = ir > ig ? ir : ig;
		if (ib > mx) mx = ib;
		if (mx <= 0)
			return 0xffffffffu;
		k = 255.0f / (float)mx;
		ir = (int)(ir * k + 0.5f);
		ig = (int)(ig * k + 0.5f);
		ib = (int)(ib * k + 0.5f);
		if (ir > 255) ir = 255;
		if (ig > 255) ig = 255;
		if (ib > 255) ib = 255;
		return 0xff000000u | ((uint32_t)ir << 16) |
		       ((uint32_t)ig << 8) | (uint32_t)ib;
	}
}

static uint32_t
lm_glow_pixel(const uint16_t *pix, int w, int h, float u, float v)
{
	int ix, iy;
	uint16_t p;
	unsigned r, g, b;

	if (!pix || w <= 0 || h <= 0)
		return 0;
	ix = (int)floorf(u * (float)w);
	iy = (int)floorf(v * (float)h);
	if ((w & (w - 1)) == 0)
		ix &= (w - 1);
	else {
		ix %= w;
		if (ix < 0) ix += w;
	}
	if ((h & (h - 1)) == 0)
		iy &= (h - 1);
	else {
		iy %= h;
		if (iy < 0) iy += h;
	}
	p = pix[iy * w + ix];
	r = ((p >> 11) & 31u);
	g = ((p >> 5) & 63u);
	b = (p & 31u);
	r = (r << 3) | (r >> 2);
	g = (g << 2) | (g >> 4);
	b = (b << 3) | (b >> 2);
	return 0xff000000u | (r << 16) | (g << 8) | b;
}

static void
lm_fill_vertices(lab_map_t *m, const float sw[64], float *verts,
		 uint32_t *colors, uint32_t *chroma, uint32_t *glow, int clean)
{
	int i, e;

	for (i = 0; i < m->nsurfaces; i++) {
		lab_surface_t *s = &m->surfaces[i];
		const lab_texinfo_t *ti;
		int smax = 1, tmax = 1, nummaps = 1, total = 0;
		int has_dims = 0;
		int ofs, n;

		if (s->texinfo_idx < 0 || s->texinfo_idx >= m->ntexinfo)
			continue;
		ti = &m->texinfo[s->texinfo_idx];
		ofs = clean ? s->clean_ofs : s->poly_ofs;
		n = clean ? s->clean_edges : s->numedges;
		if (n < 3)
			continue;
		if (s->lm_atlas >= 0)
			has_dims = lm_surface_dims(m, s, &smax, &tmax,
					       &nummaps, &total);
		for (e = 0; e < n; e++) {
			int vi = ofs + e;
			float *v = verts + (size_t)vi * BS_VERTEXSIZE;
			float u, w;
			if (s->lm_atlas >= 0 && s->lm_atlas < m->n_lm_atlas) {
				float sd, td;
				sd = v[0] * ti->vecs[0][0] +
				     v[1] * ti->vecs[0][1] +
				     v[2] * ti->vecs[0][2] +
				     ti->vecs[0][3];
				td = v[0] * ti->vecs[1][0] +
				     v[1] * ti->vecs[1][1] +
				     v[2] * ti->vecs[1][2] +
				     ti->vecs[1][3];
				u = sd - (float)s->texturemins[0] +
				    (float)s->light_s * 16.0f + 8.0f;
				w = td - (float)s->texturemins[1] +
				    (float)s->light_t * 16.0f + 8.0f;
				v[5] = u / ((float)LAB_LM_BLOCK * 16.0f);
				v[6] = w / ((float)LAB_LM_BLOCK * 16.0f);
				if (has_dims && colors)
					colors[vi] = lm_vertex_color(s, ti, sw,
						smax, tmax, total, v);
				if (has_dims && chroma)
					chroma[vi] = lm_vertex_chroma(s, ti, sw,
						smax, tmax, total, v);
			}
			if (s->glow >= 0 && s->glow < m->nimages &&
			    m->images[s->glow].used &&
			    m->images[s->glow].tex.cpu_pixels && glow) {
				lab_tex_t *gt = &m->images[s->glow].tex;
				glow[vi] = lm_glow_pixel(
					gt->cpu_pixels, gt->cpu_w, gt->cpu_h,
					v[3], v[4]);
			}
		}
	}
}

int
lab_lightmaps_build(lab_map_t *m)
{
	uint64_t t0, t1;
	float sw[64];
	lm_order_t *order;
	int norder = 0, i, n;
	int *allocated;
	uint16_t *pix = NULL;
	uint8_t *pix8 = NULL;
	int have = 0, cur_atlas = 0;

	if (!m)
		return 0;
	t0 = (uint64_t)timer_ms_gettime64();
	lm_style_weights(sw);

	n = m->npolyverts > 0 ? m->npolyverts : 1;
	m->polycolors = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
	m->chromacolors = (uint32_t *)malloc((size_t)n * sizeof(uint32_t));
	m->glowcolors = (uint32_t *)calloc((size_t)n, sizeof(uint32_t));
	n = m->ncleanverts > 0 ? m->ncleanverts : 1;
	m->cleanpolycolors = (uint32_t *)malloc((size_t)n *
						 sizeof(uint32_t));
	m->cleanchromacolors = (uint32_t *)malloc((size_t)n *
						   sizeof(uint32_t));
	m->cleanglowcolors = (uint32_t *)calloc((size_t)n,
						 sizeof(uint32_t));
	if (!m->polycolors || !m->chromacolors || !m->glowcolors ||
	    !m->cleanpolycolors || !m->cleanchromacolors ||
	    !m->cleanglowcolors)
		goto fail;
	for (i = 0; i < m->npolyverts; i++) {
		m->polycolors[i] = 0xffffffffu;
		m->chromacolors[i] = 0xffffffffu;
	}
	for (i = 0; i < m->ncleanverts; i++) {
		m->cleanpolycolors[i] = 0xffffffffu;
		m->cleanchromacolors[i] = 0xffffffffu;
	}

	order = (lm_order_t *)calloc((size_t)(m->nsurfaces ? m->nsurfaces : 1),
				      sizeof(lm_order_t));
	if (!order)
		goto fail;
	for (i = 0; i < m->nsurfaces; i++) {
		lab_surface_t *s = &m->surfaces[i];
		int smax, tmax, nummaps, total;
		if (!lm_surface_dims(m, s, &smax, &tmax, &nummaps, &total))
			continue;
		order[norder].si = i;
		order[norder].area = smax * tmax;
		norder++;
	}
	qsort(order, (size_t)norder, sizeof(lm_order_t), lm_order_cmp);

	allocated = (int *)calloc(LM_BLOCK, sizeof(int));
	if (!allocated) {
		free(order);
		goto fail;
	}
	for (i = 0; i < norder; i++) {
		lab_surface_t *s = &m->surfaces[order[i].si];
		int smax, tmax, nummaps, total, x = 0, y = 0;
		int tx, ty, maps, size;
		uint8_t *samples;

		if (!lm_surface_dims(m, s, &smax, &tmax, &nummaps, &total))
			continue;
		if (!have) {
			pix = (uint16_t *)calloc((size_t)LM_BLOCK * LM_BLOCK,
						 2);
			pix8 = (uint8_t *)calloc((size_t)LM_BLOCK * LM_BLOCK, 1);
			if (!pix || !pix8) {
				free(pix);
				free(pix8);
				free(allocated);
				free(order);
				goto fail;
			}
			memset(allocated, 0, LM_BLOCK * sizeof(int));
			cur_atlas = m->n_lm_atlas;
			have = 1;
		}
		if (!lm_alloc_block(allocated, smax, tmax, &x, &y)) {
			if (!lm_upload_atlas(m, pix, pix8)) {
				free(pix);
				free(pix8);
				free(allocated);
				free(order);
				goto fail;
			}
			free(pix);
			free(pix8);
			pix = NULL;
			pix8 = NULL;
			have = 0;
			if (m->n_lm_atlas >= LM_MAX)
				break;
			pix = (uint16_t *)calloc((size_t)LM_BLOCK * LM_BLOCK,
						 2);
			pix8 = (uint8_t *)calloc((size_t)LM_BLOCK * LM_BLOCK, 1);
			if (!pix || !pix8) {
				free(pix);
				free(pix8);
				free(allocated);
				free(order);
				goto fail;
			}
			memset(allocated, 0, LM_BLOCK * sizeof(int));
			cur_atlas = m->n_lm_atlas;
			have = 1;
			if (!lm_alloc_block(allocated, smax, tmax, &x, &y)) {
				free(pix);
				free(pix8);
				free(allocated);
				free(order);
				goto fail;
			}
		}
		s->lm_atlas = (int16_t)cur_atlas;
		s->light_s = (int16_t)x;
		s->light_t = (int16_t)y;
		size = smax * tmax;
		samples = (uint8_t *)s->samples;
		for (ty = 0; ty < tmax; ty++) {
			for (tx = 0; tx < smax; tx++) {
				float r = 0.0f, g = 0.0f, b = 0.0f;
				int ir, ig, ib, mx, iv;
				float k;
				for (maps = 0; maps < nummaps; maps++) {
					uint8_t *lm = samples +
						(size_t)(maps * size +
						ty * smax + tx) * 3;
					float sc = sw[s->styles[maps] < 64 ?
						      s->styles[maps] : 0];
					r += (float)lm[0] * sc;
					g += (float)lm[1] * sc;
					b += (float)lm[2] * sc;
				}
				ir = (int)r; ig = (int)g; ib = (int)b;
				if (ir < 0) ir = 0;
				if (ig < 0) ig = 0;
				if (ib < 0) ib = 0;
				mx = ir > ig ? ir : ig;
				if (ib > mx) mx = ib;
				if (mx > 255) {
					k = 255.0f / (float)mx;
					ir = (int)(ir * k);
					ig = (int)(ig * k);
					ib = (int)(ib * k);
				}
				iv = ir > ig ? ir : ig;
				if (ib > iv) iv = ib;
				if (iv > 255) iv = 255;
				if (iv < 0) iv = 0;
				pix[(y + ty) * LM_BLOCK + (x + tx)] =
					lm_pack565(ir, ig, ib);
				pix8[(y + ty) * LM_BLOCK + (x + tx)] =
					(uint8_t)iv;
			}
		}
		m->lm_lit_surfaces++;
	}
	if (have && pix && pix8) {
		if (!lm_upload_atlas(m, pix, pix8)) {
			free(pix);
			free(pix8);
			free(allocated);
			free(order);
			goto fail;
		}
	}
	free(pix);
	free(pix8);
	free(allocated);
	free(order);

	/* Fill per-poly vertex lightmap UVs, vertex light colors, chroma and
	 * glow vertex colors for both the raw and cleaned rings. */
	lm_fill_vertices(m, sw, m->polyverts, m->polycolors,
			 m->chromacolors, m->glowcolors, 0);
	if (m->cleanverts)
		lm_fill_vertices(m, sw, m->cleanverts, m->cleanpolycolors,
				 m->cleanchromacolors, m->cleanglowcolors, 1);

	t1 = (uint64_t)timer_ms_gettime64();
	m->lm_ms = (uint32_t)(t1 - t0);
	return 1;

fail:
	free(pix);
	free(pix8);
	free(m->polycolors);
	free(m->chromacolors);
	free(m->glowcolors);
	free(m->cleanpolycolors);
	free(m->cleanchromacolors);
	free(m->cleanglowcolors);
	m->polycolors = NULL;
	m->chromacolors = NULL;
	m->glowcolors = NULL;
	m->cleanpolycolors = NULL;
	m->cleanchromacolors = NULL;
	m->cleanglowcolors = NULL;
	return 0;
}
