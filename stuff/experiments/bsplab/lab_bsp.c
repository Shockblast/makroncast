/*
 * bsplab - MCBSP map loader, PVR texture upload, and world data.
 *
 * Render-only subset of the engine's MCBSP loader: geometry, texinfo,
 * faces/polys, leaves/nodes, vis and raw lightdata. No collision,
 * no models, no server.
 */
#include "lab_bsp.h"

#include <kos.h>
#include <dc/pvr.h>
#include <kos/timer.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Docs: texture-memory hardware pages are 2048 B; align allocations
 * (especially VQ codebooks) to avoid page crossings / cache misses. */
#define LAB_TEX_ALIGN 2048u

#define SEC_ENTSTRING 12
#define SEC_VIS       11
#define SEC_RVERTEX   13
#define SEC_REDGE     14
#define SEC_RSURFEDGE 15
#define SEC_RPLANE    16
#define SEC_RTEXINFO  17
#define SEC_RTEXNAME  18
#define SEC_RFACE     19
#define SEC_RMARKSURF 20
#define SEC_RVIS      21
#define SEC_RLEAF     22
#define SEC_RNODE     23
#define SEC_RSUBMODEL 24
#define SEC_LIGHTDATA 25

#define RAW_MAX_SECTIONS 32

/* On-disk structures (little-endian; identical on SH-4). */
typedef struct __attribute__((packed)) {
	float pos[3];
} raw_vert_t;

typedef struct __attribute__((packed)) {
	uint16_t v[2];
	uint32_t cached;
} raw_edge_t;

typedef struct __attribute__((packed)) {
	int32_t firstedge;
	uint16_t numedges;
	int16_t flags;
	uint32_t plane_idx;
	int32_t texinfo_idx;
	int16_t texturemins[2];
	int16_t extents[2];
	uint8_t styles[4];
	int32_t lightofs;
} raw_face_t;

typedef struct __attribute__((packed)) {
	float vecs[2][4];
	int32_t flags;
	int32_t numframes;
	int32_t next_idx;
} raw_texinfo_t;

typedef struct __attribute__((packed)) {
	float minmaxs[6];
	int32_t contents;
	int32_t cluster;
	int32_t area;
	uint32_t firstmarksurface_idx;
	uint32_t nummarksurfaces;
} raw_leaf_t;

typedef struct __attribute__((packed)) {
	float minmaxs[6];
	int32_t contents;
	uint32_t plane_idx;
	int32_t children[2];
	uint16_t firstsurface;
	uint16_t numsurfaces;
} raw_node_t;

#define SURF_PLANEBACK 0x02
#define SURF_DRAWTURB  0x10

static uint32_t
rd32(const uint8_t *p)
{
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static uint16_t
rd16(const uint8_t *p)
{
	uint16_t v;
	memcpy(&v, p, 2);
	return v;
}

static void
to_lower_copy(char *dst, const char *src, size_t n)
{
	size_t i;
	if (!n)
		return;
	for (i = 0; i + 1 < n && src && src[i]; i++) {
		char c = src[i];
		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
		if (c == '\\')
			c = '/';
		dst[i] = c;
	}
	dst[i] = '\0';
}

pvr_ptr_t
lab_vram_alloc(uint32_t bytes, pvr_ptr_t *base_out, uint32_t *alloc_out)
{
	uint32_t need = bytes + LAB_TEX_ALIGN - 1u;
	pvr_ptr_t base;
	uintptr_t addr, aligned;

	need = (need + 31u) & ~31u;
	base = pvr_mem_malloc(need);
	if (!base)
		return NULL;
	addr = (uintptr_t)base;
	aligned = (addr + (LAB_TEX_ALIGN - 1u)) &
		~(uintptr_t)(LAB_TEX_ALIGN - 1u);
	if (base_out)
		*base_out = base;
	if (alloc_out)
		*alloc_out = need;
	return (pvr_ptr_t)aligned;
}

void
lab_tex_free(lab_tex_t *t)
{
	if (!t)
		return;
	if (t->ok && t->vram_base)
		pvr_mem_free(t->vram_base);
	if (t->cpu_pixels)
		free(t->cpu_pixels);
	memset(t, 0, sizeof(*t));
}

int
lab_tex_load_pvr(const uint8_t *data, uint32_t size, lab_tex_t *out)
{
	uint32_t pos = 0, len, type, w, h, code, fmt;
	uint32_t payload_off, payload_len;
	uint32_t cb_bytes, idx_min, level0;
	uint32_t fmt16, idx_off;
	int is_vq;
	const uint8_t *payload;
	uint8_t *tmp;
	pvr_ptr_t vram, vram_base;
	uint32_t alloc_bytes, i;

	if (!out)
		return 0;
	memset(out, 0, sizeof(*out));
	if (!data || size < 16)
		return 0;
	if (memcmp(data, "GBIX", 4) == 0) {
		if (size < 12)
			return 0;
		len = rd32(data + 4);
		if (len + 8 > size)
			return 0;
		pos = len + 8;
	}
	if (size < pos + 16 || memcmp(data + pos, "PVRT", 4) != 0)
		return 0;
	len = rd32(data + pos + 4);
	(void)len;
	type = rd32(data + pos + 8);
	w = rd16(data + pos + 12);
	h = rd16(data + pos + 14);
	code = (type >> 8) & 0xff;
	fmt = type & 0xff;
	payload_off = pos + 16;
	payload_len = size - payload_off;
	payload = data + payload_off;

	/* Optional trailing MKOO original dims chunk (same rule as engine). */
	{
		uint32_t orig_w = 0, orig_h = 0;
		if (payload_len >= 12 &&
		    memcmp(payload + payload_len - 12, "MKOO", 4) == 0) {
			uint32_t mklen = rd32(payload + payload_len - 8);
			uint32_t ow = rd16(payload + payload_len - 4);
			uint32_t oh = rd16(payload + payload_len - 2);
			if (mklen == 12 && ow > 0 && oh > 0) {
				orig_w = ow;
				orig_h = oh;
				payload_len -= 12;
			}
		}
		out->width = (uint16_t)(orig_w ? orig_w : w);
		out->height = (uint16_t)(orig_h ? orig_h : h);
	}
	if (w == 0 || h == 0 || w > 2048 || h > 2048)
		return 0;
	out->upload_w = (uint16_t)w;
	out->upload_h = (uint16_t)h;

	switch (fmt) {
	case 0: fmt16 = PVR_TXRFMT_ARGB1555; break;
	case 1: fmt16 = PVR_TXRFMT_RGB565; break;
	case 2: fmt16 = PVR_TXRFMT_ARGB4444; break;
	default: return 0;
	}

	is_vq = (code == 3 || code == 4 || code == 16 || code == 17);
	if (is_vq) {
		int cb_entries;
		int mip = (code == 4 || code == 17);
		int small = (code == 16 || code == 17);
		if (small) {
			uint32_t px = w;
			if (px <= 16) cb_entries = 16;
			else if (px <= 32) cb_entries = mip ? 64 : 32;
			else if (px <= 64) cb_entries = mip ? 256 : 128;
			else cb_entries = 256;
		} else {
			cb_entries = 256;
		}
		cb_bytes = (uint32_t)cb_entries * 8;
		idx_min = (w / 2) * (h / 2);
		if (payload_len < cb_bytes + idx_min)
			return 0;
		/* Full VQ file layout == hardware layout (2 KB codebook window
		 * + twiddled indices). Small VQ files are compact (cb_bytes +
		 * indices) but hardware always reads indices at base+0x800: place
		 * the active codebook at the end of the 2 KB window and remap
		 * index bytes into the upper entries (Handbook 2.6.5). */
		level0 = 2048u + idx_min;
		tmp = NULL;
		if (small) {
			tmp = (uint8_t *)malloc(level0);
			if (!tmp)
				return 0;
			memset(tmp, 0, level0);
			memcpy(tmp + (2048u - cb_bytes), payload, cb_bytes);
			idx_off = 256u - (uint32_t)cb_entries;
			for (i = 0; i < idx_min; i++)
				tmp[2048u + i] =
					(uint8_t)(payload[cb_bytes + i] + idx_off);
		}
		vram = lab_vram_alloc(level0, &vram_base, &alloc_bytes);
		if (!vram) {
			if (tmp)
				free(tmp);
			return 0;
		}
		if (small) {
			pvr_txr_load((void *)tmp, vram, level0);
			free(tmp);
		} else {
			pvr_txr_load((void *)payload, vram, level0);
		}
		out->vram = vram;
		out->vram_base = vram_base;
		out->fmt = PVR_TXRFMT_VQ_ENABLE | PVR_TXRFMT_TWIDDLED | fmt16;
		out->bytes = alloc_bytes;
		out->kind = small ? 2 : 1;
		out->ok = 1;
		return 1;
	}

	/* Raw 16bpp: code 1/13 are already twiddled hardware layout (pvrtex
	 * SQR_TWID / RECT_TWID); code 9 (cook write_stride_pvr) is linear. */
	if (payload_len != w * h * 2)
		return 0;
	vram = lab_vram_alloc(payload_len, &vram_base, &alloc_bytes);
	if (!vram)
		return 0;
	if (code == 1 || code == 13) {
		pvr_txr_load((void *)payload, vram, payload_len);
		out->fmt = PVR_TXRFMT_TWIDDLED | fmt16;
	} else if ((w & (w - 1)) == 0 && (h & (h - 1)) == 0) {
		pvr_txr_load_ex((void *)payload, vram, w, h,
				PVR_TXRLOAD_16BPP);
		out->fmt = PVR_TXRFMT_TWIDDLED | fmt16;
	} else {
		pvr_txr_load((void *)payload, vram, payload_len);
		out->fmt = PVR_TXRFMT_NONTWIDDLED | fmt16;
	}
	out->vram = vram;
	out->vram_base = vram_base;
	out->bytes = alloc_bytes;
	out->kind = 0;
	out->ok = 1;
	return 1;
}

static uint32_t
lab_twiddle_index(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
	uint32_t mn = w < h ? w : h;
	uint32_t mask = mn - 1u;
	uint32_t xm = x & mask, ym = y & mask;
	uint32_t tx = 0, ty = 0;
	int i;

	for (i = 0; i < 11; i++) {
		if (ym & (1u << i))
			ty |= 1u << (2 * i);
		if (xm & (1u << i))
			tx |= 1u << (2 * i + 1);
	}
	return (ty | tx) + (x / mn + y / mn) * mn * mn;
}

/* Decode a PVR (VQ full/small, raw twiddled or raw linear) to linear
 * RGB565 CPU pixels. Used only for GLOW_VERTEX offset-color sampling. */
static void
lab_tex_decode_cpu(const uint8_t *data, uint32_t size, lab_tex_t *t)
{
	uint32_t pos = 0, len, type, w, h, code, fmt;
	uint32_t payload_len;
	const uint8_t *payload;
	uint16_t *pix;
	uint32_t x, y;

	if (!data || size < 16 || !t)
		return;
	if (memcmp(data, "GBIX", 4) == 0) {
		len = rd32(data + 4);
		if (len + 8 > size)
			return;
		pos = len + 8;
	}
	if (size < pos + 16 || memcmp(data + pos, "PVRT", 4) != 0)
		return;
	type = rd32(data + pos + 8);
	w = rd16(data + pos + 12);
	h = rd16(data + pos + 14);
	code = (type >> 8) & 0xff;
	fmt = type & 0xff;
	if (fmt != 1 || w == 0 || h == 0 || w > 1024 || h > 1024)
		return;
	payload = data + pos + 16;
	payload_len = size - pos - 16;
	if (payload_len >= 12 && memcmp(payload + payload_len - 12, "MKOO", 4) == 0)
		payload_len -= 12;
	pix = (uint16_t *)malloc((size_t)w * h * 2);
	if (!pix)
		return;

	if (code == 3 || code == 4 || code == 16 || code == 17) {
		int cb_entries;
		int mip = (code == 4 || code == 17);
		uint32_t cb_bytes, iw = w / 2, ih = h / 2;
		uint32_t bx, by;
		if (code == 16 || code == 17) {
			if (w <= 16) cb_entries = 16;
			else if (w <= 32) cb_entries = mip ? 64 : 32;
			else if (w <= 64) cb_entries = mip ? 256 : 128;
			else cb_entries = 256;
		} else {
			cb_entries = 256;
		}
		cb_bytes = (uint32_t)cb_entries * 8u;
		if (payload_len < cb_bytes + iw * ih) {
			free(pix);
			return;
		}
		for (by = 0; by < ih; by++) {
			for (bx = 0; bx < iw; bx++) {
				uint32_t idx = lab_twiddle_index(bx, by, iw, ih);
				uint8_t ent = payload[cb_bytes + idx];
				const uint8_t *cb;
				uint16_t p[4];
				if (ent >= cb_entries)
					ent = 0;
				cb = payload + (uint32_t)ent * 8u;
				memcpy(p, cb, 8);
				pix[(by * 2) * w + bx * 2] = p[0];
				pix[(by * 2 + 1) * w + bx * 2] = p[1];
				pix[(by * 2) * w + bx * 2 + 1] = p[2];
				pix[(by * 2 + 1) * w + bx * 2 + 1] = p[3];
			}
		}
	} else if (code == 1 || code == 13) {
		const uint16_t *src = (const uint16_t *)payload;
		if (payload_len < w * h * 2) {
			free(pix);
			return;
		}
		for (y = 0; y < h; y++) {
			for (x = 0; x < w; x++)
				pix[y * w + x] =
					src[lab_twiddle_index(x, y, w, h)];
		}
	} else {
		if (payload_len < w * h * 2) {
			free(pix);
			return;
		}
		memcpy(pix, payload, (size_t)w * h * 2);
	}
	t->cpu_pixels = pix;
	t->cpu_w = (uint16_t)w;
	t->cpu_h = (uint16_t)h;
}

int
lab_tex_load_entry(lab_pak_t *pak, const char *entry, lab_tex_t *out,
		   int keep_pixels)
{
	uint32_t sz = 0;
	uint8_t *buf;
	int ok;

	if (!pak || !entry || !out)
		return 0;
	memset(out, 0, sizeof(*out));
	buf = lab_pak_load(pak, entry, &sz);
	if (!buf)
		return 0;
	ok = lab_tex_load_pvr(buf, sz, out);
	if (ok && keep_pixels)
		lab_tex_decode_cpu(buf, sz, out);
	free(buf);
	return ok;
}

static int
image_find(lab_map_t *m, const char *entry)
{
	int i;
	for (i = 0; i < m->nimages; i++) {
		if (strcmp(m->images[i].name, entry) == 0)
			return i;
	}
	return -1;
}

static int
image_add(lab_map_t *m, const char *entry, const lab_tex_t *tex)
{
	int idx;
	if (!m->images) {
		m->images_cap = LAB_MAX_IMAGES;
		m->images = (lab_image_t *)calloc((size_t)m->images_cap,
						  sizeof(lab_image_t));
		if (!m->images)
			return -1;
	}
	if (m->nimages >= m->images_cap)
		return -1;
	idx = m->nimages++;
	snprintf(m->images[idx].name, sizeof(m->images[idx].name), "%.*s",
		 (int)sizeof(m->images[idx].name) - 1, entry);
	m->images[idx].tex = *tex;
	m->images[idx].used = 1;
	if (tex->kind == 2)
		m->nimg_smallvq++;
	else if (tex->kind == 1)
		m->nimg_vq++;
	else
		m->nimg_raw++;
	return idx;
}

/* Load textures/<name>.pvr or textures/common/<base>.pvr if present. */
static int
map_load_texname(lab_map_t *m, lab_pak_t *pak, const char *texname,
		 int glow, int *missing)
{
	char low[128];
	char cand[160];
	const char *slash;
	int slot, i;

	to_lower_copy(low, texname, sizeof(low));
	if (!low[0])
		return -1;
	for (i = 0; i < 2; i++) {
		if (i == 0) {
			snprintf(cand, sizeof(cand), "textures/%s%s.pvr",
				 low, glow ? "_glow" : "");
		} else {
			slash = strrchr(low, '/');
			if (!slash)
				break;
			snprintf(cand, sizeof(cand), "textures/common/%s%s.pvr",
				 slash + 1, glow ? "_glow" : "");
		}
		slot = image_find(m, cand);
		if (slot >= 0)
			return slot;
		/* Only probe existing entries; avoid repeated failed loads on
		 * every duplicate texinfo. Missing probes are cheap. */
		if (lab_pak_find(pak, cand) >= 0) {
			lab_tex_t tex;
			if (lab_tex_load_entry(pak, cand, &tex, glow)) {
				slot = image_add(m, cand, &tex);
				if (slot < 0) {
					lab_tex_free(&tex);
					if (missing)
						(*missing)++;
				}
				return slot;
			}
		}
	}
	if (missing)
		(*missing)++;
	return -1;
}

static int
load_sky(lab_map_t *m, lab_pak_t *pak)
{
	static const char *sides[6] = { "rt", "bk", "lf", "ft", "up", "dn" };
	char base[64];
	size_t len;
	int i, ok = 1;

	m->sky_ok = 0;
	if (!m->sky_prefix[0])
		return 0;
	strncpy(base, m->sky_prefix, sizeof(base) - 1);
	base[sizeof(base) - 1] = '\0';
	len = strlen(base);
	if (len > 0 && base[len - 1] == '_')
		base[len - 1] = '\0';
	for (i = 0; i < 6; i++) {
		char cand[160];
		lab_tex_t tex;
		int loaded = 0;
		snprintf(cand, sizeof(cand), "env/%s_%s.pvr", base, sides[i]);
		if (lab_pak_find(pak, cand) >= 0 &&
		    lab_tex_load_entry(pak, cand, &tex, 0)) {
			m->sky[i] = tex;
			loaded = 1;
		} else {
			snprintf(cand, sizeof(cand), "env/%s%s.pvr", base,
				 sides[i]);
			if (lab_pak_find(pak, cand) >= 0 &&
			    lab_tex_load_entry(pak, cand, &tex, 0)) {
				m->sky[i] = tex;
				loaded = 1;
			}
		}
		if (loaded) {
			m->nsky_loaded++;
		} else {
			ok = 0;
		}
	}
	if (ok)
		m->sky_ok = 1;
	return ok;
}

static int
sec_ok(int sid, const int32_t *soff, const int32_t *slen)
{
	(void)soff;
	return sid >= 0 && sid < RAW_MAX_SECTIONS && slen[sid] > 0;
}

/* Remove duplicate, continuing-collinear and zero-area spike vertices from a
 * face ring. Positions live at base[i * BS_VERTEXSIZE]. Keeps ring order and
 * never removes index 0: the baked/fused ring uses vertex 0 as its fan origin,
 * and shifting it can break fan triangulation on concave (door/frame) faces.
 * alive[] is filled (1 = keep) and the number of survivors returned. */
static int
lab_clean_ring(const float *base, int n, uint8_t *alive)
{
	int i, p, r, count, changed;

	if (n <= 0)
		return 0;
	for (i = 0; i < n; i++)
		alive[i] = 1;
	count = n;
	if (n < 3)
		return count;
	changed = 1;
	while (changed && count > 3) {
		changed = 0;
		for (i = 1; i < n; i++) {
			const float *vp, *vq, *vr;
			float ax, ay, az, bx, by, bz;
			float dot, l1, l2, cx, cy, cz, cr2;

			/* One pass can otherwise retire several corners and drop a
			 * quad/face below 3 vertices (door frames vanished). */
			if (count <= 3)
				break;
			if (!alive[i])
				continue;
			p = i;
			do {
				p = (p + n - 1) % n;
			} while (!alive[p]);
			r = i;
			do {
				r = (r + 1) % n;
			} while (!alive[r]);
			if (p == i || r == i || p == r)
				continue;
			vp = base + (size_t)p * BS_VERTEXSIZE;
			vq = base + (size_t)i * BS_VERTEXSIZE;
			vr = base + (size_t)r * BS_VERTEXSIZE;
			/* exact duplicate of a neighbour */
			if ((vq[0] == vp[0] && vq[1] == vp[1] && vq[2] == vp[2]) ||
			    (vq[0] == vr[0] && vq[1] == vr[1] && vq[2] == vr[2])) {
				alive[i] = 0;
				count--;
				changed = 1;
				continue;
			}
			/* zero-area spike A -> B -> A */
			if (vp[0] == vr[0] && vp[1] == vr[1] && vp[2] == vr[2]) {
				alive[i] = 0;
				count--;
				changed = 1;
				continue;
			}
			/* continuing straight: (q-p) and (r-q) same direction, cross ~0 */
			ax = vq[0] - vp[0];
			ay = vq[1] - vp[1];
			az = vq[2] - vp[2];
			bx = vr[0] - vq[0];
			by = vr[1] - vq[1];
			bz = vr[2] - vq[2];
			l1 = ax * ax + ay * ay + az * az;
			l2 = bx * bx + by * by + bz * bz;
			dot = ax * bx + ay * by + az * bz;
			cx = ay * bz - az * by;
			cy = az * bx - ax * bz;
			cz = ax * by - ay * bx;
			cr2 = cx * cx + cy * cy + cz * cz;
			if (dot > 0.0f && l1 > 1e-12f && l2 > 1e-12f &&
			    cr2 <= 1e-6f * l1 * l2) {
				alive[i] = 0;
				count--;
				changed = 1;
			}
		}
	}
	return count;
}

int
lab_map_load(lab_map_t *m, lab_pak_t *pak, const bs_map_desc_t *desc,
	     char *err, int errlen)
{
	uint32_t sz = 0;
	uint8_t *raw;
	uint32_t nsec, i;
	int32_t soff[RAW_MAX_SECTIONS], slen[RAW_MAX_SECTIONS];
	uint64_t t0, t1;
	uint32_t total_edges = 0;
	int ti, nraw;
	uint8_t alive[1024];

#define FAIL(...) do { \
		if (err && errlen) snprintf(err, errlen, __VA_ARGS__); \
		goto fail; \
	} while (0)

	if (!m || !pak || !desc)
		return 0;
	memset(m, 0, sizeof(*m));
	memset(soff, 0, sizeof(soff));
	memset(slen, 0, sizeof(slen));
	snprintf(m->name, sizeof(m->name), "%s", desc->name);
	snprintf(m->sky_prefix, sizeof(m->sky_prefix), "%s", desc->sky);
	memcpy(m->default_view, desc->view, sizeof(m->default_view));

	t0 = (uint64_t)timer_ms_gettime64();
	raw = lab_pak_load(pak, desc->map_entry, &sz);
	if (!raw)
		FAIL("bundle missing %s", desc->map_entry);
	m->raw = raw;
	m->raw_size = sz;
	if (sz < 32 || memcmp(raw, "MCB1", 4) != 0 || rd32(raw + 4) != 2)
		FAIL("bad MCB1 header in %s", desc->map_entry);
	nsec = rd32(raw + 20);
	if (nsec > 64)
		FAIL("bad MCB1 section count %lu", (unsigned long)nsec);
	if (32 + nsec * 12 > sz)
		FAIL("truncated MCB1 directory");
	for (i = 0; i < nsec; i++) {
		const uint8_t *e = raw + 32 + i * 12;
		uint32_t sid = rd32(e);
		uint32_t ofs = rd32(e + 4);
		uint32_t len = rd32(e + 8);
		if (sid >= RAW_MAX_SECTIONS)
			continue;
		if (ofs + len > sz)
			FAIL("section %lu out of range", (unsigned long)sid);
		soff[sid] = (int32_t)ofs;
		slen[sid] = (int32_t)len;
	}
	if (!sec_ok(SEC_RVERTEX, soff, slen) ||
	    !sec_ok(SEC_REDGE, soff, slen) ||
	    !sec_ok(SEC_RSURFEDGE, soff, slen) ||
	    !sec_ok(SEC_RPLANE, soff, slen) ||
	    !sec_ok(SEC_RTEXINFO, soff, slen) ||
	    !sec_ok(SEC_RTEXNAME, soff, slen) ||
	    !sec_ok(SEC_RFACE, soff, slen) ||
	    !sec_ok(SEC_RLEAF, soff, slen) ||
	    !sec_ok(SEC_RNODE, soff, slen))
		FAIL("missing required render section");

	m->verts = (const float *)(raw + soff[SEC_RVERTEX]);
	m->nverts = slen[SEC_RVERTEX] / 12;
	m->edges = raw + soff[SEC_REDGE];
	m->nedges = slen[SEC_REDGE] / 8;
	m->surfedges = (const int32_t *)(raw + soff[SEC_RSURFEDGE]);
	m->nsurfedges = slen[SEC_RSURFEDGE] / 4;
	m->planes = (const lab_plane_t *)(raw + soff[SEC_RPLANE]);
	m->nplanes = slen[SEC_RPLANE] / 20;

	m->ntexinfo = slen[SEC_RTEXINFO] / 44;
	if (m->ntexinfo <= 0 || m->ntexinfo > LAB_MAX_TEXINFO)
		FAIL("bad texinfo count %d", m->ntexinfo);
	if (slen[SEC_RTEXNAME] < m->ntexinfo * 32)
		FAIL("short texname table");
	m->texinfo = (lab_texinfo_t *)calloc((size_t)m->ntexinfo,
					    sizeof(lab_texinfo_t));
	if (!m->texinfo)
		FAIL("out of RAM (texinfo)");

	for (ti = 0; ti < m->ntexinfo; ti++) {
		const raw_texinfo_t *ri = (const raw_texinfo_t *)
			(raw + soff[SEC_RTEXINFO] + ti * 44);
		const char *nm = (const char *)(raw + soff[SEC_RTEXNAME] + ti * 32);
		lab_texinfo_t *to = &m->texinfo[ti];
		int j, dup = -1;

		memcpy(to->vecs, ri->vecs, sizeof(to->vecs));
		to->flags = ri->flags;
		to->numframes = ri->numframes;
		to->next_idx = ri->next_idx;
		strncpy(to->name, nm, sizeof(to->name) - 1);
		to->name[sizeof(to->name) - 1] = '\0';
		for (j = 0; j < ti; j++) {
			if (strcmp(m->texinfo[j].name, to->name) == 0) {
				dup = j;
				break;
			}
		}
		if (dup >= 0) {
			to->image = m->texinfo[dup].image;
			to->glow = m->texinfo[dup].glow;
			continue;
		}
		if (to->name[0]) {
			to->image = map_load_texname(m, pak, to->name, 0,
				&m->ntex_missing);
			if (to->image >= 0)
				m->ntex_loaded++;
			to->glow = map_load_texname(m, pak, to->name, 1,
				&m->nglow_missing);
			if (to->glow >= 0)
				m->nglow_loaded++;
		} else {
			to->image = -1;
			to->glow = -1;
		}
	}

	if (sec_ok(SEC_RMARKSURF, soff, slen)) {
		m->marksurfaces = (const uint32_t *)(raw + soff[SEC_RMARKSURF]);
		m->nmarks = slen[SEC_RMARKSURF] / 4;
	} else {
		m->marksurfaces = NULL;
		m->nmarks = 0;
	}
	if (sec_ok(SEC_RLEAF, soff, slen)) {
		nraw = slen[SEC_RLEAF] / 44;
		m->nleaves = nraw;
		m->leaves = (lab_leaf_t *)calloc((size_t)nraw,
						 sizeof(lab_leaf_t));
		if (!m->leaves)
			FAIL("out of RAM (leaves)");
		for (i = 0; i < (uint32_t)nraw; i++) {
			const raw_leaf_t *rl = (const raw_leaf_t *)
				(raw + soff[SEC_RLEAF] + i * 44);
			lab_leaf_t *l = &m->leaves[i];
			memcpy(l->minmaxs, rl->minmaxs, sizeof(l->minmaxs));
			l->contents = rl->contents;
			l->cluster = rl->cluster;
			l->area = rl->area;
			l->firstmarksurface_idx = rl->firstmarksurface_idx;
			l->nummarksurfaces = rl->nummarksurfaces;
			l->parent_node = -1;
			if (l->firstmarksurface_idx + l->nummarksurfaces >
			    (uint32_t)m->nmarks)
				FAIL("leaf %lu marksurface out of range",
				     (unsigned long)i);
		}
	}
	if (sec_ok(SEC_RNODE, soff, slen)) {
		nraw = slen[SEC_RNODE] / 44;
		m->nnodes = nraw;
		m->nodes = (lab_node_t *)calloc((size_t)nraw,
						sizeof(lab_node_t));
		if (!m->nodes)
			FAIL("out of RAM (nodes)");
		for (i = 0; i < (uint32_t)nraw; i++) {
			const raw_node_t *rn = (const raw_node_t *)
				(raw + soff[SEC_RNODE] + i * 44);
			lab_node_t *nd = &m->nodes[i];
			memcpy(nd->minmaxs, rn->minmaxs, sizeof(nd->minmaxs));
			nd->contents = rn->contents;
			nd->plane_idx = rn->plane_idx;
			nd->children[0] = rn->children[0];
			nd->children[1] = rn->children[1];
			nd->firstsurface = rn->firstsurface;
			nd->numsurfaces = rn->numsurfaces;
			nd->parent_node = -1;
		}
		for (i = 0; i < (uint32_t)nraw; i++) {
			int c;
			for (c = 0; c < 2; c++) {
				int32_t ch = m->nodes[i].children[c];
				if (ch >= 0) {
					if ((uint32_t)ch < (uint32_t)nraw)
						m->nodes[ch].parent_node = (int)i;
				} else {
					uint32_t li = (uint32_t)(-1 - ch);
					if (li < (uint32_t)m->nleaves)
						m->leaves[li].parent_node = (int)i;
				}
			}
		}
	}

	if (sec_ok(SEC_RVIS, soff, slen)) {
		const uint8_t *rv = raw + soff[SEC_RVIS];
		if (slen[SEC_RVIS] >= 4) {
			int nc = (int)rd32(rv);
			if (nc > 0 && 4 + (int64_t)nc * 8 <= slen[SEC_RVIS]) {
				m->vis = rv;
				m->vis_len = slen[SEC_RVIS];
				m->vis_clusters = nc;
				m->vis_bitofs = (const int32_t *)(rv + 4);
				m->pvs_rowbytes = (nc + 7) >> 3;
				m->pvs_buf = (uint8_t *)malloc(
					(size_t)m->pvs_rowbytes);
				if (!m->pvs_buf)
					FAIL("out of RAM (pvs)");
			}
		}
	}
	if (!m->vis && sec_ok(SEC_VIS, soff, slen)) {
		const uint8_t *rv = raw + soff[SEC_VIS];
		if (slen[SEC_VIS] >= 4) {
			int nc = (int)rd32(rv);
			if (nc > 0 && 4 + (int64_t)nc * 8 <= slen[SEC_VIS]) {
				m->vis = rv;
				m->vis_len = slen[SEC_VIS];
				m->vis_clusters = nc;
				m->vis_bitofs = (const int32_t *)(rv + 4);
				m->pvs_rowbytes = (nc + 7) >> 3;
				m->pvs_buf = (uint8_t *)malloc(
					(size_t)m->pvs_rowbytes);
				if (!m->pvs_buf)
					FAIL("out of RAM (pvs)");
			}
		}
	}
	if (sec_ok(SEC_LIGHTDATA, soff, slen)) {
		m->lightdata = raw + soff[SEC_LIGHTDATA];
		m->lightdata_len = slen[SEC_LIGHTDATA];
	}

	/* Faces -> lab_surface_t + polygon vertex storage. */
	m->nsurfaces = slen[SEC_RFACE] / 32;
	if (m->nsurfaces <= 0)
		FAIL("no surfaces");
	m->surfaces = (lab_surface_t *)calloc((size_t)m->nsurfaces,
					     sizeof(lab_surface_t));
	if (!m->surfaces)
		FAIL("out of RAM (surfaces)");
	for (i = 0; i < (uint32_t)m->nsurfaces; i++) {
		const raw_face_t *rf = (const raw_face_t *)
			(raw + soff[SEC_RFACE] + i * 32);
		if (rf->numedges > 1024)
			FAIL("face %lu numedges %u", (unsigned long)i,
			     (unsigned)rf->numedges);
		total_edges += rf->numedges;
	}
	if (total_edges == 0)
		FAIL("no edges in faces");
	m->polyverts = (float *)malloc((size_t)total_edges *
				       BS_VERTEXSIZE * sizeof(float));
	if (!m->polyverts)
		FAIL("out of RAM (polyverts)");
	m->polyverts_cap = (int)total_edges;
	m->npolyverts = 0;

	for (i = 0; i < (uint32_t)m->nsurfaces; i++) {
		const raw_face_t *rf = (const raw_face_t *)
			(raw + soff[SEC_RFACE] + i * 32);
		lab_surface_t *s = &m->surfaces[i];
		lab_texinfo_t *to;
		int e;
		s->firstedge = rf->firstedge;
		s->numedges = rf->numedges;
		s->flags = rf->flags;
		s->plane_idx = rf->plane_idx;
		s->texinfo_idx = rf->texinfo_idx;
		s->texturemins[0] = rf->texturemins[0];
		s->texturemins[1] = rf->texturemins[1];
		s->extents[0] = rf->extents[0];
		s->extents[1] = rf->extents[1];
		memcpy(s->styles, rf->styles, sizeof(s->styles));
		s->lightofs = rf->lightofs;
		if (rf->texinfo_idx < 0 || rf->texinfo_idx >= m->ntexinfo ||
		    rf->plane_idx >= (uint32_t)m->nplanes)
			FAIL("face %lu bad texinfo/plane", (unsigned long)i);
		to = &m->texinfo[rf->texinfo_idx];
		s->image = to->image;
		s->glow = to->glow;
		if (rf->lightofs >= 0 &&
		    (uint32_t)rf->lightofs < (uint32_t)m->lightdata_len)
			s->samples = m->lightdata + rf->lightofs;
		s->poly_ofs = m->npolyverts;
		s->clean_ofs = 0;
		s->clean_edges = 0;
		s->visframe = -1;
		s->chain_next = -1;
		s->glow_next = -1;
		s->lm_next = -1;
		s->lm_atlas = -1;
		s->convex = -1;
		s->clean_convex = -1;
		s->has_glow = 0;
		if (to->image >= 0 && to->image < m->nimages &&
		    m->images[to->image].tex.width > 0)
			s->image = to->image;
		for (e = 0; e < rf->numedges; e++) {
			int32_t se;
			uint32_t ei, vi;
			const raw_edge_t *edge;
			const raw_vert_t *v;
			float *dst = m->polyverts +
				(size_t)m->npolyverts * BS_VERTEXSIZE;
			float invw = 1.0f / 64.0f, invh = 1.0f / 64.0f;
			float s0, t0;
			if (rf->firstedge + e < 0 ||
			    rf->firstedge + e >= m->nsurfedges)
				break;
			se = m->surfedges[rf->firstedge + e];
			ei = (uint32_t)(se >= 0 ? se : -se);
			if (ei >= (uint32_t)m->nedges)
				break;
			edge = (const raw_edge_t *)(m->edges + ei * 8);
			vi = (se >= 0) ? edge->v[0] : edge->v[1];
			if (vi >= (uint32_t)m->nverts)
				break;
			v = (const raw_vert_t *)(m->verts + vi * 3);
			if (s->image >= 0 && s->image < m->nimages &&
			    m->images[s->image].tex.ok) {
				lab_tex_t *lt = &m->images[s->image].tex;
				if (lt->width) invw = 1.0f / (float)lt->width;
				if (lt->height) invh = 1.0f / (float)lt->height;
			}
			s0 = v->pos[0] * to->vecs[0][0] +
			     v->pos[1] * to->vecs[0][1] +
			     v->pos[2] * to->vecs[0][2] + to->vecs[0][3];
			t0 = v->pos[0] * to->vecs[1][0] +
			     v->pos[1] * to->vecs[1][1] +
			     v->pos[2] * to->vecs[1][2] + to->vecs[1][3];
			dst[0] = v->pos[0];
			dst[1] = v->pos[1];
			dst[2] = v->pos[2];
			dst[3] = s0 * invw;
			dst[4] = t0 * invh;
			dst[5] = 0.0f;
			dst[6] = 0.0f;
			m->npolyverts++;
		}
	}

	/* Build the cleaned ring copies (drop duplicate/collinear/spike verts). */
	m->cleanverts = (float *)malloc((size_t)total_edges *
					BS_VERTEXSIZE * sizeof(float));
	if (!m->cleanverts)
		FAIL("out of RAM (cleanverts)");
	m->ncleanverts = 0;
	for (i = 0; i < (uint32_t)m->nsurfaces; i++) {
		lab_surface_t *s = &m->surfaces[i];
		const float *src = m->polyverts +
			(size_t)s->poly_ofs * BS_VERTEXSIZE;
		int e, cn;

		cn = lab_clean_ring(src, s->numedges, alive);
		s->clean_ofs = m->ncleanverts;
		s->clean_edges = (uint16_t)cn;
		for (e = 0; e < s->numedges; e++) {
			if (!alive[e])
				continue;
			memcpy(m->cleanverts + (size_t)m->ncleanverts *
			       BS_VERTEXSIZE,
			       src + (size_t)e * BS_VERTEXSIZE,
			       BS_VERTEXSIZE * sizeof(float));
			m->ncleanverts++;
		}
	}

	if (!lab_lightmaps_build(m))
		FAIL("lightmap bake failed");
	load_sky(m, pak);
	t1 = (uint64_t)timer_ms_gettime64();
	m->load_ms = (uint32_t)(t1 - t0);
	return 1;

fail:
	lab_map_free(m);
	return 0;
#undef FAIL
}

void
lab_map_free(lab_map_t *m)
{
	int i;
	if (!m)
		return;
	if (m->images) {
		for (i = 0; i < m->nimages; i++) {
			if (m->images[i].used)
				lab_tex_free(&m->images[i].tex);
		}
		free(m->images);
	}
	for (i = 0; i < 6; i++)
		lab_tex_free(&m->sky[i]);
	if (m->lm_atlas) {
		for (i = 0; i < m->n_lm_atlas; i++)
			lab_tex_free(&m->lm_atlas[i]);
		free(m->lm_atlas);
	}
	if (m->lm_i_atlas) {
		for (i = 0; i < m->n_lm_i_atlas; i++)
			lab_tex_free(&m->lm_i_atlas[i]);
		free(m->lm_i_atlas);
	}
	free(m->polycolors);
	free(m->chromacolors);
	free(m->glowcolors);
	free(m->cleanverts);
	free(m->cleanpolycolors);
	free(m->cleanchromacolors);
	free(m->cleanglowcolors);
	free(m->texinfo);
	free(m->surfaces);
	free(m->leaves);
	free(m->nodes);
	free(m->polyverts);
	free(m->pvs_buf);
	free(m->raw);
	memset(m, 0, sizeof(*m));
}

const uint8_t *
lab_map_cluster_pvs(lab_map_t *m, int cluster)
{
	const uint8_t *in, *end;
	uint8_t *out;
	int row, outn, c;

	if (!m || !m->pvs_buf || !m->vis)
		return NULL;
	row = m->pvs_rowbytes;
	out = m->pvs_buf;
	if (cluster < 0 || cluster >= m->vis_clusters)
		return NULL;
	{
		int32_t bitofs = m->vis_bitofs[cluster * 2];
		if (bitofs < 0 || bitofs >= m->vis_len)
			return NULL;
		in = m->vis + bitofs;
	}
	end = m->vis + m->vis_len;
	outn = 0;
	while (outn < row && in < end) {
		if (*in) {
			out[outn++] = *in++;
			continue;
		}
		if (in + 1 >= end)
			break;
		c = in[1];
		in += 2;
		while (c > 0 && outn < row) {
			out[outn++] = 0;
			c--;
		}
	}
	while (outn < row)
		out[outn++] = 0xff;
	return out;
}

int
lab_map_point_leaf(const lab_map_t *m, const float pos[3])
{
	int node = 0;
	int guard = 0;

	if (!m || !m->nodes || m->nnodes <= 0)
		return -1;
	while (node >= 0 && guard++ < 100000) {
		const lab_node_t *nd;
		const lab_plane_t *pl;
		float d;
		int child;
		if (node >= m->nnodes)
			return -1;
		nd = &m->nodes[node];
		if (nd->plane_idx >= (uint32_t)m->nplanes)
			return -1;
		pl = &m->planes[nd->plane_idx];
		d = pl->normal[0] * pos[0] + pl->normal[1] * pos[1] +
		    pl->normal[2] * pos[2] - pl->dist;
		child = nd->children[d >= 0.0f ? 0 : 1];
		if (child < 0) {
			int li = -1 - child;
			return (li >= 0 && li < m->nleaves) ? li : -1;
		}
		node = child;
	}
	return -1;
}

int
lab_map_texinfo_frame(const lab_map_t *m, int ti, int frame)
{
	int cur, nf, i;

	if (!m || ti < 0 || ti >= m->ntexinfo)
		return -1;
	cur = ti;
	nf = m->texinfo[ti].numframes;
	if (nf < 1)
		nf = 1;
	frame %= nf;
	if (frame < 0)
		frame += nf;
	for (i = 0; i < frame; i++) {
		int nxt = m->texinfo[cur].next_idx;
		if (nxt < 0 || nxt >= m->ntexinfo || nxt == cur)
			break;
		cur = nxt;
	}
	return m->texinfo[cur].image;
}

int
lab_map_texinfo_glow_frame(const lab_map_t *m, int ti, int frame)
{
	int cur, nf, i;

	if (!m || ti < 0 || ti >= m->ntexinfo)
		return -1;
	cur = ti;
	nf = m->texinfo[ti].numframes;
	if (nf < 1)
		nf = 1;
	frame %= nf;
	if (frame < 0)
		frame += nf;
	for (i = 0; i < frame; i++) {
		int nxt = m->texinfo[cur].next_idx;
		if (nxt < 0 || nxt >= m->ntexinfo || nxt == cur)
			break;
		cur = nxt;
	}
	return m->texinfo[cur].glow;
}
