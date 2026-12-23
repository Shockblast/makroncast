/*
 * bsplab - native PVR world renderer (KOS, Dreamcast).
 *
 * World-only subset of the engine's PVR path: production PVR config
 * (store queues, 1 MB vertex buffer, strip_len 6), software backface /
 * PVS / frustum walk, convex zig-zag strip + near-plane clipper, base
 * textured OP pass, additive glow TR pass, minimal HUD.
 */
#include "lab_pvr.h"

#include <kos.h>
#include <kos/timer.h>
#include <dc/pvr.h>
#include <dc/video.h>
#include <dc/asic.h>
#include <sh4zam/shz_matrix.h>
#include <sh4zam/shz_vector.h>
#include <sh4zam/shz_mem.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifdef PLATFORM_DC

#define LAB_W 640
#define LAB_H 480
#define LAB_NEARCLIP 4.0f
#define LAB_VBUF_SIZE (1024 * 1024)
#define LAB_NEAR_EPS 1e-4f
#define LAB_CLIP_PARALLEL_EPS 1e-8f
#define LAB_FOV_Y_DEG 73.739795f
#define LAB_2D_Z 1.0f
#define LAB_HUD_SCALE 1.0f
#define LAB_GLYPH_PX 8
#define LAB_GLYPH_SIZE ((int)(LAB_GLYPH_PX * LAB_HUD_SCALE))
#define LAB_GLYPH_UV 0.0625f
#define LAB_HUD_X 48
#define LAB_HUD_Y 24
#define LAB_HUD_STEP LAB_GLYPH_SIZE

#define DEG2U16(d) ((uint16_t)(int32_t)((d) * (65536.0f / 360.0f)))

static pvr_ptr_t g_vram;
static uint32_t g_fmt;
static uint16_t g_font_w, g_font_h;
static int g_pvr_ready;
static size_t g_vram_used, g_vram_peak;

/* TA/CORE fault hooks (same set as engine PVR_Backend): stock KOS only
 * hooks these under PVR_RENDER_DBG; count silently for capture reports. */
static volatile unsigned g_err_mask;
static unsigned g_err_counts[5];

static void
lab_pvr_err_hook(uint32_t code, void *data)
{
	(void)data;
	if (code == ASIC_EVT_PVR_STRIP_HALT)
		g_err_mask |= 1u;
	else if (code == ASIC_EVT_PVR_TA_INPUT_ERR)
		g_err_mask |= 2u;
	else if (code == ASIC_EVT_PVR_TA_INPUT_OVERFLOW)
		g_err_mask |= 4u;
	else if (code == ASIC_EVT_PVR_OPB_OUTOFMEM)
		g_err_mask |= 8u;
	else if (code == ASIC_EVT_PVR_ISP_OUTOFMEM)
		g_err_mask |= 16u;
}

static void
lab_pvr_hook_errors(void)
{
	asic_evt_set_handler(ASIC_EVT_PVR_STRIP_HALT, lab_pvr_err_hook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_STRIP_HALT, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_TA_INPUT_ERR, lab_pvr_err_hook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_TA_INPUT_ERR, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_TA_INPUT_OVERFLOW, lab_pvr_err_hook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_TA_INPUT_OVERFLOW, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_OPB_OUTOFMEM, lab_pvr_err_hook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_OPB_OUTOFMEM, ASIC_IRQ_DEFAULT);
	asic_evt_set_handler(ASIC_EVT_PVR_ISP_OUTOFMEM, lab_pvr_err_hook, NULL);
	asic_evt_enable(ASIC_EVT_PVR_ISP_OUTOFMEM, ASIC_IRQ_DEFAULT);
}

static const lab_tex_t *g_font_tex;

/* KOS hybrid vertex DMA buffers (main RAM, split in two frame halves by
 * pvr_set_vertbuf). Per-frame halves: OP 320 KiB, TR 320 KiB, PT 128 KiB;
 * enough for the heaviest captured view (~220 KiB total TA bytes) with a
 * safe margin. Lab only: pvrlab already validated SQ vs DMA in Flycast. */
#define LAB_DMA_OP_BYTES (640 * 1024)
#define LAB_DMA_TR_BYTES (640 * 1024)
#define LAB_DMA_PT_BYTES (256 * 1024)
#define LAB_DMA_MARGIN   64	/* KOS blank header + zero end marker */

static uint8_t g_dma_buf_op[LAB_DMA_OP_BYTES] __attribute__((aligned(32)));
static uint8_t g_dma_buf_tr[LAB_DMA_TR_BYTES] __attribute__((aligned(32)));
static uint8_t g_dma_buf_pt[LAB_DMA_PT_BYTES] __attribute__((aligned(32)));
static int g_dma_mode;		/* buffers assigned via pvr_set_vertbuf */
static int g_dma_active;	/* current list writes to DMA buffer */
static int g_dma_cur_list;
static uint8_t *g_dma_start, *g_dma_write, *g_dma_end;
static int g_dma_overflow;

static size_t
lab_dma_list_bytes(int list)
{
	switch (list) {
	case PVR_LIST_OP_POLY: return LAB_DMA_OP_BYTES;
	case PVR_LIST_TR_POLY: return LAB_DMA_TR_BYTES;
	case PVR_LIST_PT_POLY: return LAB_DMA_PT_BYTES;
	default: return 0;
	}
}

static void
lab_set_dma_mode(int on)
{
	if (on == g_dma_mode)
		return;
	pvr_set_vertbuf(PVR_LIST_OP_POLY,
		on ? (void *)g_dma_buf_op : NULL,
		on ? LAB_DMA_OP_BYTES : 0);
	pvr_set_vertbuf(PVR_LIST_TR_POLY,
		on ? (void *)g_dma_buf_tr : NULL,
		on ? LAB_DMA_TR_BYTES : 0);
	pvr_set_vertbuf(PVR_LIST_PT_POLY,
		on ? (void *)g_dma_buf_pt : NULL,
		on ? LAB_DMA_PT_BYTES : 0);
	g_dma_mode = on;
}

static void
lab_list_begin(int list)
{
	pvr_list_begin(list);
	g_dma_cur_list = list;
	if (g_dma_mode) {
		size_t total = lab_dma_list_bytes(list);
		size_t usable = total / 2 - LAB_DMA_MARGIN;
		g_dma_start = (uint8_t *)pvr_vertbuf_tail(list);
		g_dma_write = g_dma_start;
		g_dma_end = g_dma_start + usable;
		g_dma_active = 1;
	} else {
		g_dma_active = 0;
	}
}

static void
lab_list_finish(void)
{
	if (g_dma_mode && g_dma_active) {
		size_t bytes = (size_t)(g_dma_write - g_dma_start);
		if (bytes > 0)
			pvr_vertbuf_written(g_dma_cur_list, bytes);
	}
	pvr_list_finish();
	g_dma_active = 0;
	g_dma_cur_list = PVR_LIST_NONE;
}

static void
lab_put_raw(const void *data, size_t size)
{
	if (!g_dma_active) {
		pvr_prim(data, size);
		return;
	}
	if (g_dma_write + size > g_dma_end) {
		g_dma_overflow = 1;
		return;
	}
	/* Allocate the full 32-byte cache lines without fetching stale RAM
	 * first (MOVCA.L); the destination is 32B aligned and all raw writes
	 * are whole 32B blocks (headers/sprites). */
	if ((((uintptr_t)g_dma_write & 31u) == 0) && ((size & 31u) == 0)) {
		size_t off;
		for (off = 0; off < size; off += 32)
			shz_dcache_alloc_line(g_dma_write + off);
	}
	memcpy(g_dma_write, data, size);
	g_dma_write += size;
}

static int
lab_dma_room(size_t bytes)
{
	if (!g_dma_active)
		return 1;
	if (g_dma_write + bytes > g_dma_end) {
		g_dma_overflow = 1;
		return 0;
	}
	return 1;
}

static inline int
lab_emit_vertex(uint32_t flags, float x, float y, float z,
		float u, float v, uint32_t argb, uint32_t oargb, uint32_t *dr)
{
	pvr_vertex_t *vp;

	if (g_dma_active) {
		if (!lab_dma_room(sizeof(pvr_vertex_t)))
			return 0;
		vp = (pvr_vertex_t *)g_dma_write;
		/* Every pvr_vertex_t is exactly one 32B cache line and we
		 * overwrite all 8 words below: claim the line with MOVCA.L
		 * instead of paying a write-allocate fetch from RAM. */
		shz_dcache_alloc_line(vp);
		g_dma_write += sizeof(pvr_vertex_t);
	} else {
		*dr ^= 32;
		vp = (pvr_vertex_t *)(uintptr_t)*dr;
	}
	vp->flags = flags;
	vp->x = x;
	vp->y = y;
	vp->z = z;
	vp->u = u;
	vp->v = v;
	vp->argb = argb;
	vp->oargb = oargb;
	if (!g_dma_active)
		pvr_dr_commit(vp);
	return 1;
}

/* ------------------------------------------------------------------ */
/* Header/state cache (same model as engine PVR_FlushState, reduced)   */
/* ------------------------------------------------------------------ */
typedef struct {
	int valid;
	int list;
	int blend_src, blend_dst;
	int texenv;		/* 0=modulate, 1=replace, 2=modulatealpha */
	int wrap_clamp;
	int filter_bilinear;
	int depth_test;
	int depth_write;	/* -1=auto (OP writes, TR not), 0/1 forced */
	int cull;
	int specular;
	int textured;
	const void *vram;
	uint32_t fmt;
	uint16_t tw, th;
} hdr_key_t;

static hdr_key_t g_hkey;
static int g_state_list = PVR_LIST_NONE;
static int g_state_blend_src, g_state_blend_dst;
static int g_state_texenv;
static int g_state_wrap_clamp;
static int g_state_filter;
static int g_state_depth_test;
static int g_state_depth_write;
static int g_state_cull;
static int g_state_specular;
static const lab_tex_t *g_bound_tex;
static bs_frame_stats_t *g_stats_ptr;

/* Per-frame clipped screen-space geometry cache (base pass -> LM/glow).
 * Each record is already projected/clipped and carries both UV sets. */
typedef struct {
	float x, y, z;
	float u, v;
	float lu, lv;
	uint32_t flags;
} lab_cache_vert_t;

/* Preallocated once at init: never realloc during a render frame (dynamic
 * growth in the render thread froze the console at the first cac capture).
 * Only fast-strip geometry is cached; clipped/fan surfaces fall back to the
 * regular emitter, which keeps the cache append/load path simple and safe.
 * If the capacity is ever exhausted mid-frame, caching disables itself for
 * the rest of that frame (fallback emits normally, no allocation). */
#define LAB_CACHE_MAX_VERTS 16384

static lab_cache_vert_t *g_cache;
static int g_cache_n, g_cache_cap;
static int g_cache_write, g_cache_oom;
static int g_cache_frame;
static int g_pal_lm_mode = -1;

#define LAB_CACHE_STORE(X, Y, Z, U, V, LU, LV, FL) do { \
	if (!g_cache_oom && g_cache_n < g_cache_cap) { \
		g_cache[g_cache_n].x = (X); \
		g_cache[g_cache_n].y = (Y); \
		g_cache[g_cache_n].z = (Z); \
		g_cache[g_cache_n].u = (U); \
		g_cache[g_cache_n].v = (V); \
		g_cache[g_cache_n].lu = (LU); \
		g_cache[g_cache_n].lv = (LV); \
		g_cache[g_cache_n].flags = (FL); \
		g_cache_n++; \
	} else { \
		g_cache_oom = 1; \
	} \
} while (0)

static void
lab_state_reset(void)
{
	memset(&g_hkey, 0, sizeof(g_hkey));
	g_hkey.valid = 0;
	g_state_list = PVR_LIST_NONE;
	g_bound_tex = NULL;
	g_state_blend_src = PVR_BLEND_ONE;
	g_state_blend_dst = PVR_BLEND_ZERO;
	g_state_texenv = 0;
	g_state_wrap_clamp = 0;
	g_state_filter = 1;
	g_state_depth_test = 1;
	g_state_depth_write = -1;
	g_state_cull = PVR_CULLING_NONE;
	g_state_specular = 0;
}

static void
lab_state_list(int list)
{
	if (g_state_list == list)
		return;
	if (g_state_list != PVR_LIST_NONE)
		lab_list_finish();
	lab_list_begin(list);
	g_state_list = list;
	g_hkey.valid = 0;
}

static void
lab_state_end_lists(void)
{
	if (g_state_list != PVR_LIST_NONE) {
		lab_list_finish();
		g_state_list = PVR_LIST_NONE;
	}
}

static void
lab_state_bind(const lab_tex_t *tex)
{
	const lab_tex_t *nt = (tex && tex->ok) ? tex : NULL;
	if (nt != g_bound_tex && g_stats_ptr)
		g_stats_ptr->binds++;
	g_bound_tex = nt;
}

static void
lab_pvr_setup_lm_palette(int lm_mode)
{
	pvr_palfmt_t fmt;
	int i, want;

	if (lm_mode == BS_LM_SPLIT16)
		want = 1;
	else if (lm_mode == BS_LM_SPLIT88)
		want = 2;
	else
		return;
	if (g_pal_lm_mode == want)
		return;
	/* Palette format is one global PVR register and must not change while
	 * a render is still reading palette RAM. pvr_wait_ready() only waits
	 * for the TA; wait for the previous render too before rewriting. */
	pvr_wait_render_done();
	fmt = (want == 1) ? PVR_PAL_RGB565 : PVR_PAL_ARGB8888;
	pvr_set_pal_format(fmt);
	for (i = 0; i < 256; i++) {
		uint32_t v;
		if (want == 1) {
			uint32_t r = (uint32_t)i >> 3;
			uint32_t g = (uint32_t)i >> 2;
			uint32_t b = (uint32_t)i >> 3;
			v = (r << 11) | (g << 5) | b;
		} else {
			v = 0xff000000u | ((uint32_t)i << 16) |
			    ((uint32_t)i << 8) | (uint32_t)i;
		}
		pvr_set_pal_entry(256u + (uint32_t)i, v);
	}
	g_pal_lm_mode = want;
}

static void
lab_flush_state(void)
{
	hdr_key_t k;
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;

	if (g_state_list == PVR_LIST_NONE)
		return;
	memset(&k, 0, sizeof(k));
	k.valid = 1;
	k.list = g_state_list;
	k.blend_src = g_state_blend_src;
	k.blend_dst = g_state_blend_dst;
	k.texenv = g_state_texenv;
	k.wrap_clamp = g_state_wrap_clamp;
	k.filter_bilinear = g_state_filter;
	k.depth_test = g_state_depth_test;
	k.depth_write = g_state_depth_write;
	k.cull = g_state_cull;
	k.specular = g_state_specular;
	if (g_bound_tex) {
		k.textured = 1;
		k.vram = g_bound_tex->vram;
		k.fmt = g_bound_tex->fmt;
		k.tw = g_bound_tex->upload_w;
		k.th = g_bound_tex->upload_h;
	}
	if (g_hkey.valid && memcmp(&k, &g_hkey, sizeof(k)) == 0)
		return;

	if (g_bound_tex) {
		pvr_poly_cxt_txr(&cxt, (pvr_list_t)g_state_list,
				 g_bound_tex->fmt,
				 g_bound_tex->upload_w,
				 g_bound_tex->upload_h,
				 g_bound_tex->vram,
				 g_state_filter ? PVR_FILTER_BILINEAR
						: PVR_FILTER_NONE);
		if (g_state_texenv == 1)
			cxt.txr.env = PVR_TXRENV_REPLACE;
		else if (g_state_texenv == 2)
			cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
		else
			cxt.txr.env = PVR_TXRENV_MODULATE;
		cxt.txr.alpha = (g_state_list == PVR_LIST_OP_POLY);
		cxt.txr.uv_clamp = g_state_wrap_clamp ?
			PVR_UVCLAMP_UV : PVR_UVCLAMP_NONE;
	} else {
		pvr_poly_cxt_col(&cxt, (pvr_list_t)g_state_list);
	}
	if (g_state_list != PVR_LIST_OP_POLY) {
		cxt.blend.src = (pvr_blend_mode_t)g_state_blend_src;
		cxt.blend.dst = (pvr_blend_mode_t)g_state_blend_dst;
	}
	cxt.depth.comparison = g_state_depth_test ? PVR_DEPTHCMP_GEQUAL
						  : PVR_DEPTHCMP_ALWAYS;
	if (g_state_depth_write < 0)
		cxt.depth.write = (g_state_list == PVR_LIST_TR_POLY) ?
			PVR_DEPTHWRITE_DISABLE : PVR_DEPTHWRITE_ENABLE;
	else
		cxt.depth.write = g_state_depth_write ?
			PVR_DEPTHWRITE_ENABLE : PVR_DEPTHWRITE_DISABLE;
	cxt.gen.culling = g_state_cull;
	cxt.gen.specular = g_state_specular ? PVR_SPECULAR_ENABLE
					     : PVR_SPECULAR_DISABLE;
	cxt.gen.fog_type = PVR_FOG_DISABLE;
	cxt.gen.strip_len = PVR_STRIP_LEN_6;
	pvr_poly_compile(&hdr, &cxt);
	lab_put_raw(&hdr, sizeof(hdr));
	g_hkey = k;
	if (g_stats_ptr)
		g_stats_ptr->header_compiles++;
}

/* ------------------------------------------------------------------ */
/* Near-plane clipping (engine pvr_clip.c semantics)                    */
/* ------------------------------------------------------------------ */
typedef struct {
	shz_vec4_t pos;
	float u, v, lu, lv;
	uint32_t argb;
	uint32_t oargb;
} lab_clipvert_t;

static inline unsigned
lab_vis_mask_tri(const lab_clipvert_t *v)
{
	unsigned mask = 0;
	if (v[0].pos.w >= v[0].pos.z + LAB_NEAR_EPS) mask |= 1u;
	if (v[1].pos.w >= v[1].pos.z + LAB_NEAR_EPS) mask |= 2u;
	if (v[2].pos.w >= v[2].pos.z + LAB_NEAR_EPS) mask |= 4u;
	return mask;
}

static inline float
lab_lerpf(float a, float b, float t)
{
	return a + (b - a) * t;
}

static inline uint32_t
lab_lerp_argb(uint32_t c1, uint32_t c2, int ti)
{
	int a1 = (int)(c1 >> 24) & 0xff;
	int r1 = (int)(c1 >> 16) & 0xff;
	int g1 = (int)(c1 >> 8) & 0xff;
	int b1 = (int)c1 & 0xff;
	int a = a1 + ((((int)(c2 >> 24) & 0xff) - a1) * ti >> 8);
	int r = r1 + ((((int)(c2 >> 16) & 0xff) - r1) * ti >> 8);
	int g = g1 + ((((int)(c2 >> 8) & 0xff) - g1) * ti >> 8);
	int b = b1 + (((int)(c2 & 0xff) - b1) * ti >> 8);
	if (a < 0) a = 0; else if (a > 255) a = 255;
	if (r < 0) r = 0; else if (r > 255) r = 255;
	if (g < 0) g = 0; else if (g > 255) g = 255;
	if (b < 0) b = 0; else if (b > 255) b = 255;
	return ((uint32_t)a << 24) | ((uint32_t)r << 16) |
	       ((uint32_t)g << 8) | (uint32_t)b;
}

static inline void
lab_clip_edge(const lab_clipvert_t *v1, const lab_clipvert_t *v2,
	      lab_clipvert_t *out)
{
	const float d0 = v1->pos.w - v1->pos.z - LAB_NEAR_EPS;
	const float d1 = v2->pos.w - v2->pos.z - LAB_NEAR_EPS;
	const float denom = d0 - d1;
	float t;
	int ti;

	t = (fabsf(denom) < LAB_CLIP_PARALLEL_EPS) ? 0.0f : (d0 / denom);
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;
	out->pos.x = lab_lerpf(v1->pos.x, v2->pos.x, t);
	out->pos.y = lab_lerpf(v1->pos.y, v2->pos.y, t);
	out->pos.z = lab_lerpf(v1->pos.z, v2->pos.z, t);
	out->pos.w = lab_lerpf(v1->pos.w, v2->pos.w, t);
	out->u = lab_lerpf(v1->u, v2->u, t);
	out->v = lab_lerpf(v1->v, v2->v, t);
	out->lu = lab_lerpf(v1->lu, v2->lu, t);
	out->lv = lab_lerpf(v1->lv, v2->lv, t);
	ti = (int)(t * 255.0f);
	if (ti < 0) ti = 0;
	if (ti > 255) ti = 255;
	out->argb = lab_lerp_argb(v1->argb, v2->argb, ti);
	out->oargb = lab_lerp_argb(v1->oargb, v2->oargb, ti);
}

static inline void
lab_submit_vert_dr(const lab_clipvert_t *cv, uint32_t flags, uint32_t *dr)
{
	float invw, vx, vy;

	invw = shz_invf_fsrra(cv->pos.w);
	invw = invw * (2.0f - cv->pos.w * invw);
	vx = cv->pos.x * invw;
	vy = cv->pos.y * invw;
	lab_emit_vertex(flags, vx, vy, invw, cv->u, cv->v,
			cv->argb, cv->oargb, dr);
}

static void
lab_clip_triangle(shz_vec4_t p0, shz_vec4_t p1, shz_vec4_t p2,
		  const float *v0, const float *v1, const float *v2,
		  int uv_off,
		  uint32_t c0, uint32_t c1, uint32_t c2,
		  uint32_t o0, uint32_t o1, uint32_t o2,
		  bs_frame_stats_t *st)
{
	lab_clipvert_t verts[4];
	unsigned n_verts = 3;
	unsigned vismask;
	uint32_t dr;

	verts[0].pos = p0; verts[0].u = v0[uv_off]; verts[0].v = v0[uv_off + 1];
	verts[0].lu = v0[5]; verts[0].lv = v0[6];
	verts[0].argb = c0; verts[0].oargb = o0;
	verts[1].pos = p1; verts[1].u = v1[uv_off]; verts[1].v = v1[uv_off + 1];
	verts[1].lu = v1[5]; verts[1].lv = v1[6];
	verts[1].argb = c1; verts[1].oargb = o1;
	verts[2].pos = p2; verts[2].u = v2[uv_off]; verts[2].v = v2[uv_off + 1];
	verts[2].lu = v2[5]; verts[2].lv = v2[6];
	verts[2].argb = c2; verts[2].oargb = o2;
	vismask = lab_vis_mask_tri(verts);
	if (vismask == 0) {
		if (st)
			st->clips_dropped++;
		return;
	}
	if (!lab_dma_room(32 + 4 * sizeof(pvr_vertex_t))) {
		if (st)
			st->clips_dropped++;
		return;
	}
	lab_flush_state();
	dr = pvr_dr_addr;
	if (vismask == 7u) {
		lab_submit_vert_dr(&verts[0], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[1], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[2], PVR_CMD_VERTEX_EOL, &dr);
		pvr_dr_addr = dr;
		if (st)
			st->verts_emitted += 3;
		return;
	}
	if (st)
		st->near_clip++;
	switch (vismask) {
	case 1u:
		lab_clip_edge(&verts[0], &verts[1], &verts[1]);
		lab_clip_edge(&verts[0], &verts[2], &verts[2]);
		break;
	case 2u:
		lab_clip_edge(&verts[1], &verts[0], &verts[0]);
		lab_clip_edge(&verts[1], &verts[2], &verts[2]);
		break;
	case 3u:
		n_verts = 4;
		lab_clip_edge(&verts[1], &verts[2], &verts[3]);
		lab_clip_edge(&verts[0], &verts[2], &verts[2]);
		break;
	case 4u:
		lab_clip_edge(&verts[2], &verts[0], &verts[0]);
		lab_clip_edge(&verts[2], &verts[1], &verts[1]);
		break;
	case 5u:
		n_verts = 4;
		lab_clip_edge(&verts[1], &verts[2], &verts[3]);
		lab_clip_edge(&verts[0], &verts[1], &verts[1]);
		break;
	case 6u:
		n_verts = 4;
		verts[3] = verts[2];
		lab_clip_edge(&verts[0], &verts[2], &verts[2]);
		lab_clip_edge(&verts[0], &verts[1], &verts[0]);
		break;
	}
	if (n_verts == 3) {
		lab_submit_vert_dr(&verts[0], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[1], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[2], PVR_CMD_VERTEX_EOL, &dr);
	} else {
		lab_submit_vert_dr(&verts[0], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[1], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[2], PVR_CMD_VERTEX, &dr);
		lab_submit_vert_dr(&verts[3], PVR_CMD_VERTEX_EOL, &dr);
	}
	pvr_dr_addr = dr;
	if (st)
		st->verts_emitted += (int)n_verts;
}

/* ------------------------------------------------------------------ */
/* View transform + frustum box cull                                   */
/* ------------------------------------------------------------------ */
static float g_fwd[3], g_right[3], g_up[3];
static float g_frustum_n[4][3];	/* visible halfspace: dot(p-origin,n) >= 0 */
static float g_frustum_d[4];

static void
lab_angle_vectors(float pitch, float yaw, float fwd[3], float right[3],
		  float up[3])
{
	const float d2r = 3.14159265358979323846f / 180.0f;
	float sy = sinf(yaw * d2r);
	float cy = cosf(yaw * d2r);
	float sp = sinf(pitch * d2r);
	float cp = cosf(pitch * d2r);

	fwd[0] = cp * cy;
	fwd[1] = cp * sy;
	fwd[2] = -sp;
	right[0] = sy;
	right[1] = -cy;
	right[2] = 0.0f;
	up[0] = sp * cy;
	up[1] = sp * sy;
	up[2] = cp;
}

static void
lab_setup_view(const float view[5])
{
	const float fov_x_deg = 90.0f;
	const float hx = 1.0f;		/* tan(90/2) */
	const float hy = 0.75f;		/* tan(fov_y/2) */
	int i;

	lab_angle_vectors(view[4], view[3], g_fwd, g_right, g_up);
	{
		float n[3];
		/* right: fwd*hx - right >= 0 */
		for (i = 0; i < 3; i++)
			n[i] = g_fwd[i] * hx - g_right[i];
		memcpy(g_frustum_n[0], n, sizeof(n));
		/* left: fwd*hx + right */
		for (i = 0; i < 3; i++)
			n[i] = g_fwd[i] * hx + g_right[i];
		memcpy(g_frustum_n[1], n, sizeof(n));
		/* top: fwd*hy - up */
		for (i = 0; i < 3; i++)
			n[i] = g_fwd[i] * hy - g_up[i];
		memcpy(g_frustum_n[2], n, sizeof(n));
		/* bottom: fwd*hy + up */
		for (i = 0; i < 3; i++)
			n[i] = g_fwd[i] * hy + g_up[i];
		memcpy(g_frustum_n[3], n, sizeof(n));
	}
	for (i = 0; i < 4; i++)
		g_frustum_d[i] = g_frustum_n[i][0] * view[0] +
				 g_frustum_n[i][1] * view[1] +
				 g_frustum_n[i][2] * view[2];
	(void)fov_x_deg;

	shz_xmtrx_init_identity();
	shz_xmtrx_screen((float)LAB_W, (float)LAB_H);
	shz_xmtrx_perspective((float)(LAB_FOV_Y_DEG * 3.14159265358979323846 / 180.0),
			      (float)LAB_W / (float)LAB_H, LAB_NEARCLIP);
	shz_xmtrx_rotate_x_u16(DEG2U16(-90.0f));
	shz_xmtrx_rotate_z_u16(DEG2U16(90.0f));
	shz_xmtrx_rotate_x_u16(DEG2U16(0.0f));
	shz_xmtrx_rotate_y_u16(DEG2U16(-view[4]));
	shz_xmtrx_rotate_z_u16(DEG2U16(-view[3]));
	shz_xmtrx_translate(-view[0], -view[1], -view[2]);
}

static int
lab_box_culled(const float minmaxs[6])
{
	float cx = (minmaxs[0] + minmaxs[3]) * 0.5f;
	float cy = (minmaxs[1] + minmaxs[4]) * 0.5f;
	float cz = (minmaxs[2] + minmaxs[5]) * 0.5f;
	float ex = (minmaxs[3] - minmaxs[0]) * 0.5f;
	float ey = (minmaxs[4] - minmaxs[1]) * 0.5f;
	float ez = (minmaxs[5] - minmaxs[2]) * 0.5f;
	int i;

	for (i = 0; i < 4; i++) {
		const float *n = g_frustum_n[i];
		float maxdot = n[0] * cx + n[1] * cy + n[2] * cz +
			fabsf(n[0]) * ex + fabsf(n[1]) * ey + fabsf(n[2]) * ez;
		if (maxdot < g_frustum_d[i])
			return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* Convexity + polygon emit                                            */
/* ------------------------------------------------------------------ */
static int
lab_ring_is_convex(const float *base, int n)
{
	float nx = 0, ny = 0, nz = 0, ax, ay, az, bx, by, bz;
	float ex1, ey1, ex2, ey2, l1sq, l2sq, cr, sgn = 0;
	float qx0, qy0, qx1, qy1, qx2, qy2;
	int i, drop;

	for (i = 0; i < n; i++) {
		ax = base[i * BS_VERTEXSIZE];
		ay = base[i * BS_VERTEXSIZE + 1];
		az = base[i * BS_VERTEXSIZE + 2];
		bx = base[((i + 1) % n) * BS_VERTEXSIZE];
		by = base[((i + 1) % n) * BS_VERTEXSIZE + 1];
		bz = base[((i + 1) % n) * BS_VERTEXSIZE + 2];
		nx += (ay - by) * (az + bz);
		ny += (az - bz) * (ax + bx);
		nz += (ax - bx) * (ay + by);
	}
	ax = (nx < 0.0f) ? -nx : nx;
	ay = (ny < 0.0f) ? -ny : ny;
	az = (nz < 0.0f) ? -nz : nz;
	drop = (ax >= ay && ax >= az) ? 0 : ((ay >= az) ? 1 : 2);
	for (i = 0; i < n; i++) {
		qx0 = base[i * BS_VERTEXSIZE + ((drop + 1) % 3)];
		qy0 = base[i * BS_VERTEXSIZE + ((drop + 2) % 3)];
		qx1 = base[((i + 1) % n) * BS_VERTEXSIZE + ((drop + 1) % 3)];
		qy1 = base[((i + 1) % n) * BS_VERTEXSIZE + ((drop + 2) % 3)];
		qx2 = base[((i + 2) % n) * BS_VERTEXSIZE + ((drop + 1) % 3)];
		qy2 = base[((i + 2) % n) * BS_VERTEXSIZE + ((drop + 2) % 3)];
		ex1 = qx1 - qx0; ey1 = qy1 - qy0;
		ex2 = qx2 - qx1; ey2 = qy2 - qy1;
		l1sq = ex1 * ex1 + ey1 * ey1;
		l2sq = ex2 * ex2 + ey2 * ey2;
		if (l1sq < 1e-24f || l2sq < 1e-24f)
			continue;
		cr = ex1 * ey2 - ey1 * ex2;
		if (cr == 0.0f)
			continue;
		if (sgn == 0.0f)
			sgn = (cr > 0.0f) ? 1.0f : -1.0f;
		else if ((cr > 0.0f && sgn < 0.0f) ||
			 (cr < 0.0f && sgn > 0.0f))
			return 0;
	}
	return 1;
}

/* Clip a 2D polygon to one viewport half-plane (Sutherland-Hodgman). */
static int
lab_clip_axis(float *xs, float *ys, int n, int axis, float bound,
	      int keep_ge)
{
	float ox[16], oy[16];
	int i, m = 0;

	if (n > 8)
		n = 8;
	for (i = 0; i < n; i++) {
		int j = (i + 1 == n) ? 0 : i + 1;
		float ai = axis ? ys[i] : xs[i];
		float aj = axis ? ys[j] : xs[j];
		int ini = keep_ge ? (ai >= bound) : (ai <= bound);
		int inj = keep_ge ? (aj >= bound) : (aj <= bound);
		if (ini) {
			ox[m] = xs[i];
			oy[m] = ys[i];
			m++;
		}
		if (ini != inj) {
			float t = (bound - ai) / (aj - ai);
			if (m < 16) {
				ox[m] = xs[i] + (xs[j] - xs[i]) * t;
				oy[m] = ys[i] + (ys[j] - ys[i]) * t;
				m++;
			}
		}
	}
	for (i = 0; i < m; i++) {
		xs[i] = ox[i];
		ys[i] = oy[i];
	}
	return m;
}

/* Approximate per-surface raster cost proxy: projected polygon area in
 * screen pixels (near-clipped and clamped to the 640x480 viewport).
 * Fan triangulation matches how lab_emit_poly emits non-strip surfaces. */
static float
lab_poly_screen_area(const shz_vec4_t *clip, int n, float bbox[4])
{
	float total = 0.0f;
	float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
	int t, i;

	for (t = 1; t + 1 < n; t++) {
		shz_vec4_t in[3], out[4];
		float xs[16], ys[16];
		int nin = 3, nout = 0, ns = 0;
		float a2 = 0.0f;

		in[0] = clip[0];
		in[1] = clip[t];
		in[2] = clip[t + 1];
		for (i = 0; i < nin; i++) {
			shz_vec4_t a = in[i];
			shz_vec4_t b = in[(i + 1 == nin) ? 0 : i + 1];
			float da = a.w - a.z - LAB_NEAR_EPS;
			float db = b.w - b.z - LAB_NEAR_EPS;
			int ina = da >= 0.0f;
			int inb = db >= 0.0f;
			if (ina != inb) {
				float k = da / (da - db);
				shz_vec4_t p;
				p.x = a.x + (b.x - a.x) * k;
				p.y = a.y + (b.y - a.y) * k;
				p.z = a.z + (b.z - a.z) * k;
				p.w = a.w + (b.w - a.w) * k;
				out[nout++] = p;
			}
			if (inb)
				out[nout++] = b;
		}
		if (nout < 3)
			continue;
		for (i = 0; i < nout; i++) {
			if (out[i].w < 1e-6f)
				continue;
			xs[ns] = out[i].x / out[i].w;
			ys[ns] = out[i].y / out[i].w;
			ns++;
		}
		if (ns < 3)
			continue;
		ns = lab_clip_axis(xs, ys, ns, 0, 0.0f, 1);
		ns = lab_clip_axis(xs, ys, ns, 0, (float)LAB_W, 0);
		ns = lab_clip_axis(xs, ys, ns, 1, 0.0f, 1);
		ns = lab_clip_axis(xs, ys, ns, 1, (float)LAB_H, 0);
		if (ns < 3)
			continue;
		for (i = 0; i < ns; i++) {
			int j = (i + 1 == ns) ? 0 : i + 1;
			a2 += xs[i] * ys[j] - xs[j] * ys[i];
			if (xs[i] < minx) minx = xs[i];
			if (xs[i] > maxx) maxx = xs[i];
			if (ys[i] < miny) miny = ys[i];
			if (ys[i] > maxy) maxy = ys[i];
		}
		if (a2 < 0.0f)
			a2 = -a2;
		total += a2 * 0.5f;
	}
	bbox[0] = minx;
	bbox[1] = miny;
	bbox[2] = maxx;
	bbox[3] = maxy;
	return total;
}

static uint16_t g_tile_hits[BS_TILES_Y][BS_TILES_X];

static void
lab_heat_record(bs_frame_stats_t *st, float area, const float bbox[4])
{
	uint32_t pa;
	int tx0, ty0, tx1, ty1, tx, ty;

	if (!st || area <= 0.0f)
		return;
	pa = (uint32_t)(area + 0.5f);
	st->heat_total_px += pa;
	if (pa > st->heat_max_px)
		st->heat_max_px = pa;
	tx0 = (int)(bbox[0] / (float)BS_TILE_SIZE);
	ty0 = (int)(bbox[1] / (float)BS_TILE_SIZE);
	tx1 = (int)(bbox[2] / (float)BS_TILE_SIZE);
	ty1 = (int)(bbox[3] / (float)BS_TILE_SIZE);
	if (tx0 < 0) tx0 = 0;
	if (ty0 < 0) ty0 = 0;
	if (tx1 >= BS_TILES_X) tx1 = BS_TILES_X - 1;
	if (ty1 >= BS_TILES_Y) ty1 = BS_TILES_Y - 1;
	if (tx0 > tx1 || ty0 > ty1)
		return;
	for (ty = ty0; ty <= ty1; ty++) {
		for (tx = tx0; tx <= tx1; tx++) {
			if (g_tile_hits[ty][tx] < 65535)
				g_tile_hits[ty][tx]++;
		}
	}
}

static uint32_t
lab_heat_color(float area)
{
	float t = area / ((float)LAB_W * (float)LAB_H * 0.5f);
	unsigned r, g;

	if (!(t > 0.0f))
		t = 0.0f;
	if (t > 1.0f)
		t = 1.0f;
	if (t < 0.5f) {
		g = 255;
		r = (unsigned)(t * 2.0f * 255.0f + 0.5f);
	} else {
		r = 255;
		g = (unsigned)((1.0f - t) * 2.0f * 255.0f + 0.5f);
	}
	return 0xff000000u | (r << 16) | (g << 8);
}

static void
lab_emit_poly(lab_map_t *m, lab_surface_t *s, bs_frame_stats_t *st,
	      int heat, int lm_uv, int lm_color, int glow_vertex)
{
	shz_vec4_t clip[64];
	const float *base;
	const uint32_t *colors = NULL;
	const uint32_t *glowcol = NULL;
	uint32_t uniform_argb = 0xffffffffu;
	int n, i, uv_off, ofs;
	uint64_t vismask = 0, allvis;
	int lo, hi, emitted;
	int raw_n = m->use_clean ? s->clean_edges : s->numedges;
	int32_t *cvx = m->use_clean ? &s->clean_convex : &s->convex;

	if (raw_n < 3)
		return;
	ofs = m->use_clean ? s->clean_ofs : s->poly_ofs;
	base = (m->use_clean ? m->cleanverts : m->polyverts) +
		(size_t)ofs * BS_VERTEXSIZE;
	if (lm_color == 1)
		colors = m->use_clean ? m->cleanpolycolors : m->polycolors;
	else if (lm_color == 2)
		colors = m->use_clean ? m->cleanchromacolors : m->chromacolors;
	if (glow_vertex)
		glowcol = m->use_clean ? m->cleanglowcolors : m->glowcolors;

	n = raw_n > 64 ? 64 : raw_n;
	for (i = 0; i < n; i++) {
		const float *v = base + i * BS_VERTEXSIZE;
		clip[i] = shz_xmtrx_transform_vec4(
			shz_vec4_init(v[0], v[1], v[2], 1.0f));
		if (clip[i].w >= clip[i].z + LAB_NEAR_EPS)
			vismask |= (1ull << i);
	}
	if (vismask == 0)
		return;
	if (!lab_dma_room(32 + (size_t)(4 * (n > 2 ? n - 2 : 1)) *
			 sizeof(pvr_vertex_t)))
		return;
	if (heat) {
		float bbox[4];
		float area = lab_poly_screen_area(clip, n, bbox);
		uniform_argb = lab_heat_color(area);
		lab_heat_record(st, area, bbox);
	}
	uv_off = lm_uv ? 5 : 3;
	allvis = (n == 64) ? ~0ull : ((1ull << n) - 1ull);
	if (*cvx < 0)
		*cvx = lab_ring_is_convex(base, n) ? 1 : 0;
	st->polys++;
	st->verts_tried += n;

#define VARG(vi) (heat ? uniform_argb : \
	((lm_color && colors) ? colors[ofs + (vi)] : 0xffffffffu))
#define VOARG(vi) ((glow_vertex && glowcol) ? glowcol[ofs + (vi)] : 0u)

	if (vismask == allvis && *cvx) {
		st->strip_fast++;
		lab_flush_state();
		lo = 2;
		hi = n - 1;
		emitted = 0;
		if (g_dma_active) {
#define EMITV_DMA(idx) do { \
			float invw, sx, sy; \
			uint32_t fl; \
			int vi = (idx); \
			const float *v = base + vi * BS_VERTEXSIZE; \
			pvr_vertex_t *vp; \
			invw = shz_invf_fsrra(clip[vi].w); \
			invw = invw * (2.0f - clip[vi].w * invw); \
			sx = clip[vi].x * invw; \
			sy = clip[vi].y * invw; \
			fl = (++emitted == n) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX; \
			vp = (pvr_vertex_t *)g_dma_write; \
			shz_dcache_alloc_line(vp); \
			g_dma_write += sizeof(pvr_vertex_t); \
			vp->flags = fl; \
			vp->x = sx; \
			vp->y = sy; \
			vp->z = invw; \
			vp->u = v[uv_off]; \
			vp->v = v[uv_off + 1]; \
			vp->argb = VARG(vi); \
			vp->oargb = VOARG(vi); \
			if (g_cache_write) \
				LAB_CACHE_STORE(sx, sy, invw, v[3], v[4], \
						v[5], v[6], fl); \
		} while (0)
			EMITV_DMA(0);
			EMITV_DMA(1);
			while (lo <= hi) {
				EMITV_DMA(hi);
				hi--;
				if (lo <= hi) {
					EMITV_DMA(lo);
					lo++;
				}
			}
#undef EMITV_DMA
		} else {
			uint32_t dr = pvr_dr_addr;
#define EMITV_SQ(idx) do { \
			float invw, sx, sy; \
			uint32_t fl; \
			int vi = (idx); \
			const float *v = base + vi * BS_VERTEXSIZE; \
			pvr_vertex_t *vp; \
			invw = shz_invf_fsrra(clip[vi].w); \
			invw = invw * (2.0f - clip[vi].w * invw); \
			sx = clip[vi].x * invw; \
			sy = clip[vi].y * invw; \
			fl = (++emitted == n) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX; \
			dr ^= 32; \
			vp = (pvr_vertex_t *)(uintptr_t)dr; \
			vp->flags = fl; \
			vp->x = sx; \
			vp->y = sy; \
			vp->z = invw; \
			vp->u = v[uv_off]; \
			vp->v = v[uv_off + 1]; \
			vp->argb = VARG(vi); \
			vp->oargb = VOARG(vi); \
			if (g_cache_write) \
				LAB_CACHE_STORE(sx, sy, invw, v[3], v[4], \
						v[5], v[6], fl); \
			pvr_dr_commit(vp); \
		} while (0)
			EMITV_SQ(0);
			EMITV_SQ(1);
			while (lo <= hi) {
				EMITV_SQ(hi);
				hi--;
				if (lo <= hi) {
					EMITV_SQ(lo);
					lo++;
				}
			}
#undef EMITV_SQ
			pvr_dr_addr = dr;
		}
		st->verts_emitted += n;
	} else if (*cvx) {
		int seq[64], mcount = 0, a, b, c, tmp;
		st->strip_fan++;
		seq[mcount++] = 0;
		seq[mcount++] = 1;
		lo = 2;
		hi = n - 1;
		while (lo <= hi) {
			seq[mcount++] = hi;
			hi--;
			if (lo <= hi) {
				seq[mcount++] = lo;
				lo++;
			}
		}
		for (i = 0; i < n - 2; i++) {
			const float *va, *vb, *vc;
			a = seq[i];
			b = seq[i + 1];
			c = seq[i + 2];
			if (i & 1) {
				tmp = b; b = c; c = tmp;
			}
			va = base + a * BS_VERTEXSIZE;
			vb = base + b * BS_VERTEXSIZE;
			vc = base + c * BS_VERTEXSIZE;
			lab_clip_triangle(clip[a], clip[b], clip[c],
					  va, vb, vc, uv_off,
					  VARG(a), VARG(b), VARG(c),
					  VOARG(a), VOARG(b), VOARG(c), st);
		}
	} else {
		st->strip_fan++;
		for (i = 1; i < n - 1; i++) {
			const float *v0 = base;
			const float *v1 = base + i * BS_VERTEXSIZE;
			const float *v2 = base + (i + 1) * BS_VERTEXSIZE;
			lab_clip_triangle(clip[0], clip[i], clip[i + 1],
					  v0, v1, v2, uv_off,
					  VARG(0), VARG(i), VARG(i + 1),
					  VOARG(0), VOARG(i), VOARG(i + 1), st);
		}
	}
#undef VARG
#undef VOARG
}

/* Replay geometry cached during the base pass (already transformed and
 * near-clipped, with both base and lightmap UVs). No FTRV, no near clip. */
static int
lab_replay_poly_cached(const lab_surface_t *s, bs_frame_stats_t *st,
		       int lm_uv, int frame)
{
	const lab_cache_vert_t *rec;
	uint32_t dr;
	int i, n;

	if (!g_cache || !s || s->cache_frame != frame ||
	    s->cache_cnt <= 0 || s->cache_ofs < 0)
		return 0;
	if (s->cache_ofs + s->cache_cnt > g_cache_n)
		return 0;
	n = s->cache_cnt;
	if (!lab_dma_room(32 + (size_t)n * sizeof(pvr_vertex_t)))
		return 0;
	lab_flush_state();
	if (g_dma_active) {
		for (i = 0; i < n; i++) {
			pvr_vertex_t *vp;
			rec = &g_cache[s->cache_ofs + i];
			vp = (pvr_vertex_t *)g_dma_write;
			shz_dcache_alloc_line(vp);
			g_dma_write += sizeof(pvr_vertex_t);
			vp->flags = rec->flags;
			vp->x = rec->x;
			vp->y = rec->y;
			vp->z = rec->z;
			vp->u = lm_uv ? rec->lu : rec->u;
			vp->v = lm_uv ? rec->lv : rec->v;
			vp->argb = 0xffffffffu;
			vp->oargb = 0;
		}
	} else {
		dr = pvr_dr_addr;
		for (i = 0; i < n; i++) {
			pvr_vertex_t *vp;
			rec = &g_cache[s->cache_ofs + i];
			dr ^= 32;
			vp = (pvr_vertex_t *)(uintptr_t)dr;
			vp->flags = rec->flags;
			vp->x = rec->x;
			vp->y = rec->y;
			vp->z = rec->z;
			vp->u = lm_uv ? rec->lu : rec->u;
			vp->v = lm_uv ? rec->lv : rec->v;
			vp->argb = 0xffffffffu;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
		pvr_dr_addr = dr;
	}
	if (st) {
		st->polys++;
		st->verts_emitted += n;
		st->cached_surfaces++;
	}
	return 1;
}

/* ------------------------------------------------------------------ */
/* World walk (PVS + software backface + frustum box cull)             */
/* ------------------------------------------------------------------ */
typedef struct {
	int base_head[LAB_MAX_IMAGES + 1];
	int glow_head[LAB_MAX_IMAGES];
	int lm_head[LAB_LM_MAX_ATLAS];
	int nimages;
} lab_chains_t;

static int g_frame_seq;

static void
mark_visible(lab_map_t *m, const float view[5], int frame)
{
	int i;
	int li = lab_map_point_leaf(m, view);
	int cluster = (li >= 0) ? m->leaves[li].cluster : -1;
	const uint8_t *pvs;

	if (!m->vis || !m->pvs_buf) {
		for (i = 0; i < m->nleaves; i++)
			m->leaves[i].visframe = frame;
		for (i = 0; i < m->nnodes; i++)
			m->nodes[i].visframe = frame;
		return;
	}
	/* Outside the map / in solid void: point_leaf lands on a -1 cluster.
	 * Do NOT fall back to "all visible": that exposes the whole BSP in
	 * one frame and overruns the 1 MB TA vertex buffer (hard freeze).
	 * Leave everything unmarked for this frame (empty/background view). */
	if (cluster < 0 || cluster >= m->vis_clusters)
		return;
	pvs = lab_map_cluster_pvs(m, cluster);
	if (!pvs)
		return;
	{
		int rowbytes = m->pvs_rowbytes;
		for (i = 0; i < m->nleaves; i++) {
			int c = m->leaves[i].cluster;
			int p;
			if (c < 0 || (c >> 3) >= rowbytes)
				continue;
			if (!(pvs[c >> 3] & (1 << (c & 7))))
				continue;
			m->leaves[i].visframe = frame;
			p = m->leaves[i].parent_node;
			while (p >= 0 && p < m->nnodes) {
				if (m->nodes[p].visframe == frame)
					break;
				m->nodes[p].visframe = frame;
				p = m->nodes[p].parent_node;
			}
		}
	}
}

static void
add_chain(lab_chains_t *ch, lab_surface_t *s, int idx, int animframe,
	  lab_map_t *m)
{
	int ti = s->texinfo_idx;
	int img = lab_map_texinfo_frame(m, ti, animframe);
	int glow = lab_map_texinfo_glow_frame(m, ti, animframe);

	if (img < 0 || img >= LAB_MAX_IMAGES)
		img = ch->nimages;	/* untextured bucket */
	s->chain_next = ch->base_head[img];
	ch->base_head[img] = idx;
	s->has_glow = 0;
	if (glow >= 0 && glow < LAB_MAX_IMAGES) {
		s->glow_next = ch->glow_head[glow];
		ch->glow_head[glow] = idx;
		s->has_glow = 1;
	}
	if (s->lm_atlas >= 0 && s->lm_atlas < LAB_LM_MAX_ATLAS) {
		s->lm_next = ch->lm_head[s->lm_atlas];
		ch->lm_head[s->lm_atlas] = idx;
	}
}

static void
walk_leaf(lab_map_t *m, int li, int frame)
{
	const lab_leaf_t *l;
	uint32_t k;

	if (li < 0 || li >= m->nleaves)
		return;
	l = &m->leaves[li];
	if (l->visframe != frame)
		return;
	for (k = 0; k < l->nummarksurfaces; k++) {
		uint32_t idx = l->firstmarksurface_idx + k;
		if (idx < (uint32_t)m->nmarks) {
			uint32_t si = m->marksurfaces[idx];
			if (si < (uint32_t)m->nsurfaces)
				m->surfaces[si].visframe = frame;
		}
	}
}

static void
walk_node(lab_map_t *m, int ni, const float modelorg[3], int frame,
	  int animframe, lab_chains_t *ch)
{
	const lab_node_t *nd;
	const lab_plane_t *pl;
	float dot;
	int side, sidebit, j, c0, c1;

	if (ni < 0 || ni >= m->nnodes)
		return;
	nd = &m->nodes[ni];
	if (nd->visframe != frame)
		return;
	if (lab_box_culled(nd->minmaxs))
		return;
	if (nd->plane_idx >= (uint32_t)m->nplanes)
		return;
	pl = &m->planes[nd->plane_idx];
	dot = pl->normal[0] * modelorg[0] +
	      pl->normal[1] * modelorg[1] +
	      pl->normal[2] * modelorg[2] - pl->dist;
	if (dot >= 0.0f) {
		side = 0;
		sidebit = 0;
	} else {
		side = 1;
		sidebit = 0x02;	/* SURF_PLANEBACK */
	}
	c0 = nd->children[side];
	if (c0 >= 0)
		walk_node(m, c0, modelorg, frame, animframe, ch);
	else
		walk_leaf(m, -1 - c0, frame);

	for (j = 0; j < nd->numsurfaces; j++) {
		int si = nd->firstsurface + j;
		lab_surface_t *s;
		if (si < 0 || si >= m->nsurfaces)
			continue;
		s = &m->surfaces[si];
		if (s->visframe != frame)
			continue;
		if ((s->flags & 0x02) != sidebit)
			continue;
		if (s->texinfo_idx < 0 || s->texinfo_idx >= m->ntexinfo)
			continue;
		if (m->texinfo[s->texinfo_idx].flags & 0x04)
			continue;	/* SURF_SKY: sky pass later */
		add_chain(ch, s, si, animframe, m);
	}
	c1 = nd->children[!side];
	if (c1 >= 0)
		walk_node(m, c1, modelorg, frame, animframe, ch);
	else
		walk_leaf(m, -1 - c1, frame);
}

/* ------------------------------------------------------------------ */
/* HUD (conchars sprite packets, same 64-byte TA form as engine)       */
/* ------------------------------------------------------------------ */
static void
lab_hud_draw(const char *lines[], int n)
{
	pvr_sprite_cxt_t sc;
	pvr_sprite_hdr_t shdr;
	int i, j;

	if (!n || !g_font_tex || !g_font_tex->ok)
		return;
	lab_state_list(PVR_LIST_PT_POLY);
	pvr_sprite_cxt_txr(&sc, PVR_LIST_PT_POLY, g_font_tex->fmt,
			   g_font_tex->upload_w, g_font_tex->upload_h,
			   g_font_tex->vram, PVR_FILTER_NEAREST);
	sc.txr.env = PVR_TXRENV_REPLACE;
	sc.txr.alpha = 0;
	sc.txr.uv_clamp = PVR_UVCLAMP_UV;
	sc.gen.culling = PVR_CULLING_NONE;
	sc.blend.src = PVR_BLEND_SRCALPHA;
	sc.blend.dst = PVR_BLEND_INVSRCALPHA;
	sc.depth.comparison = PVR_DEPTHCMP_ALWAYS;
	sc.depth.write = PVR_DEPTHWRITE_DISABLE;
	pvr_sprite_compile(&shdr, &sc);
	lab_put_raw(&shdr, sizeof(shdr));

	for (i = 0; i < n; i++) {
		const char *s = lines[i];
		int y = LAB_HUD_Y + i * LAB_HUD_STEP;
		if (y + LAB_GLYPH_SIZE + 1 > LAB_H)
			break;
		for (j = 0; s && s[j] && j < 60; j++) {
			unsigned char ch = (unsigned char)s[j];
			float u0, v0, u1, v1, x0, x1, y0, y1;
			pvr_sprite_txr_t sp;
			if (ch < 32 || ch >= 128)
				ch = '?';
			if (ch == ' ')
				continue;
			u0 = (ch & 15) * LAB_GLYPH_UV;
			v0 = (ch >> 4) * LAB_GLYPH_UV;
			u1 = u0 + LAB_GLYPH_UV;
			v1 = v0 + LAB_GLYPH_UV;
			x0 = (float)(LAB_HUD_X + j * LAB_GLYPH_SIZE);
			x1 = x0 + LAB_GLYPH_SIZE;
			y0 = (float)y;
			y1 = y0 + LAB_GLYPH_SIZE;
			sp.flags = PVR_CMD_VERTEX_EOL;
			sp.ax = x0; sp.ay = y1; sp.az = LAB_2D_Z;
			sp.bx = x0; sp.by = y0; sp.bz = LAB_2D_Z;
			sp.cx = x1; sp.cy = y0; sp.cz = LAB_2D_Z;
			sp.dx = x1; sp.dy = y1;
			sp.dummy = 0;
			sp.auv = PVR_PACK_16BIT_UV(u0, v1);
			sp.buv = PVR_PACK_16BIT_UV(u0, v0);
			sp.cuv = PVR_PACK_16BIT_UV(u1, v0);
			lab_put_raw(&sp, sizeof(sp));
		}
	}
}

/* ------------------------------------------------------------------ */
/* Public API                                                           */
/* ------------------------------------------------------------------ */
int
lab_pvr_init(void)
{
	pvr_init_params_t params;

	vid_set_mode(DM_640x480, PM_RGB565);
	params = pvr_default_params;
	params.opb_sizes[0] = PVR_BINSIZE_16;
	params.opb_sizes[1] = PVR_BINSIZE_0;
	params.opb_sizes[2] = PVR_BINSIZE_16;
	params.opb_sizes[3] = PVR_BINSIZE_0;
	params.opb_sizes[4] = PVR_BINSIZE_16;
	params.vertex_buf_size = LAB_VBUF_SIZE;
	params.dma_enabled = 1;	/* hybrid: direct SQ until buffers assigned */
	params.fsaa_enabled = 0;
	params.autosort_disabled = 0;
	params.opb_overflow_count = 4;
	params.vbuf_doublebuf_disabled = 0;
	if (pvr_init(&params) < 0)
		return -1;
	g_cache_cap = LAB_CACHE_MAX_VERTS;
	g_cache = (lab_cache_vert_t *)malloc(
		(size_t)g_cache_cap * sizeof(*g_cache));
	if (!g_cache)
		g_cache_cap = 0;
	lab_pvr_hook_errors();
	pvr_set_pal_format(PVR_PAL_ARGB1555);
	g_pal_lm_mode = -1;
	pvr_set_bg_color(0.0f, 0.0f, 0.0f);
	g_pvr_ready = 1;
	g_vram_used = 0;
	g_vram_peak = 0;
	lab_state_reset();
	return 0;
}

void
lab_pvr_shutdown(void)
{
	if (g_pvr_ready) {
		lab_state_end_lists();
		pvr_shutdown();
		g_pvr_ready = 0;
	}
	if (g_cache) {
		free(g_cache);
		g_cache = NULL;
		g_cache_cap = 0;
	}
}

int
lab_pvr_load_font(lab_pak_t *pak)
{
	lab_tex_t t;
	if (!pak || !lab_tex_load_entry(pak, "pics/conchars.pvr", &t, 0))
		return 0;
	/* keep the font in a static lab_tex_t inside this file */
	{
		static lab_tex_t font_store;
		font_store = t;
		g_font_tex = &font_store;
		g_vram_used += t.bytes;
		if (g_vram_used > g_vram_peak)
			g_vram_peak = g_vram_used;
	}
	g_font_w = t.upload_w;
	g_font_h = t.upload_h;
	g_vram = t.vram;
	g_fmt = t.fmt;
	return 1;
}

void
lab_pvr_render_map(lab_map_t *m, const float view[5], unsigned flags,
		   int lm_mode, int glow_mode, float time,
		   const char *hud_lines[], int nhud,
		   bs_frame_stats_t *stats)
{
	lab_chains_t ch;
	int img, si, frame, animframe;
	int use_base = (flags & BS_F_BASE) != 0;
	int use_tex = (flags & BS_F_TEXTURES) != 0;
	int use_near = (flags & BS_F_NEAREST) != 0;
	int use_glow_add = (glow_mode == BS_GLOW_ADD);
	int use_glow_vtx = (glow_mode == BS_GLOW_VERTEX) && use_tex;
	int use_lm_chroma = (lm_mode == BS_LM_SPLIT16 ||
			     lm_mode == BS_LM_SPLIT88);
	int use_lm_pix = (lm_mode == BS_LM_PIXEL || use_lm_chroma);
	int use_lm_vtx = (lm_mode == BS_LM_VERTEX);
	int use_cache = ((flags & BS_F_CACHE) != 0) && use_tex;
	int filter = use_near ? 0 : 1;
	int i, p0;
	uint64_t t0, t1, t_base0, t_base1, t_lm0, t_lm1;
	uint64_t t_glow0, t_glow1, t_hud0, t_hud1;

	if (!stats)
		return;
	memset(stats, 0, sizeof(*stats));
	if (!m || !m->surfaces || !m->nodes || !g_pvr_ready)
		return;
	if (lm_mode < 0 || lm_mode >= BS_LM_MODES)
		lm_mode = BS_LM_OFF;
	if (glow_mode < 0 || glow_mode >= BS_GLOW_MODES)
		glow_mode = BS_GLOW_OFF;
	m->use_clean = (flags & BS_F_CLEAN) != 0;
	g_stats_ptr = stats;

	t0 = (uint64_t)timer_us_gettime64();
	g_vram_used = 0;
	for (i = 0; i < m->nimages; i++) {
		if (m->images[i].used)
			g_vram_used += m->images[i].tex.bytes;
	}
	for (i = 0; i < 6; i++)
		g_vram_used += m->sky[i].bytes;
	for (i = 0; i < m->n_lm_atlas; i++)
		g_vram_used += m->lm_atlas[i].bytes;
	for (i = 0; i < m->n_lm_i_atlas; i++)
		g_vram_used += m->lm_i_atlas[i].bytes;
	if (g_font_tex)
		g_vram_used += g_font_tex->bytes;
	if (g_vram_used > g_vram_peak)
		g_vram_peak = g_vram_used;

	frame = ++g_frame_seq;
	if (frame <= 0) {
		g_frame_seq = 1;
		frame = 1;
	}
	lab_setup_view(view);
	g_cache_n = 0;
	g_cache_write = 0;
	g_cache_oom = 0;
	g_cache_frame = frame;
	memset(&ch, 0, sizeof(ch));
	ch.nimages = m->nimages;
	for (i = 0; i <= LAB_MAX_IMAGES; i++)
		ch.base_head[i] = -1;
	for (i = 0; i < LAB_MAX_IMAGES; i++)
		ch.glow_head[i] = -1;
	for (i = 0; i < LAB_LM_MAX_ATLAS; i++)
		ch.lm_head[i] = -1;

	memset(g_tile_hits, 0, sizeof(g_tile_hits));
	mark_visible(m, view, frame);
	animframe = (int)(time * 2.0f);
	if (m->nnodes > 0)
		walk_node(m, 0, view, frame, animframe, &ch);

	/* Count visible surfaces from the chains and prepare counters. */
	for (img = 0; img <= ch.nimages && img <= LAB_MAX_IMAGES; img++) {
		for (si = ch.base_head[img]; si >= 0;
		     si = m->surfaces[si].chain_next) {
			stats->visible_surfaces++;
		}
	}
	if (m->ntex_missing)
		stats->textures_missing = m->ntex_missing;
	if (m->nglow_missing)
		stats->glow_missing = m->nglow_missing;
	stats->textures_loaded = m->ntex_loaded;
	stats->glow_loaded = m->nglow_loaded;
	t1 = (uint64_t)timer_us_gettime64();
	stats->cpu_prep_us = (uint32_t)(t1 - t0);

	/* Frame lifecycle: wait previous TA, begin scene, open lists lazily. */
	pvr_wait_ready();
	lab_set_dma_mode((flags & BS_F_DMA) != 0);
	g_dma_overflow = 0;
	lab_pvr_setup_lm_palette(lm_mode);
	lab_state_reset();
	pvr_scene_begin();

	/* OP base pass: always open OP first (same list order as pvrlab),
	 * even if base or all chains are empty. */
	t_base0 = (uint64_t)timer_us_gettime64();
	lab_state_list(PVR_LIST_OP_POLY);
	g_state_blend_src = PVR_BLEND_ONE;
	g_state_blend_dst = PVR_BLEND_ZERO;
	g_state_texenv = 0;
	g_state_wrap_clamp = 0;
	g_state_filter = filter;
	g_state_depth_test = 1;
	g_state_depth_write = -1;
	g_state_cull = PVR_CULLING_CCW;
	g_state_specular = use_glow_vtx ? 1 : 0;
	g_hkey.valid = 0;
	p0 = stats->polys;
	if (use_base) {
		for (img = 0; img <= ch.nimages && img <= LAB_MAX_IMAGES;
		     img++) {
			if (ch.base_head[img] < 0)
				continue;
			if (use_tex && img < m->nimages)
				lab_state_bind(&m->images[img].tex);
			else
				lab_state_bind(NULL);
			for (si = ch.base_head[img]; si >= 0;
			     si = m->surfaces[si].chain_next) {
				lab_surface_t *s = &m->surfaces[si];
				int need_cache;
				stats->drawn_surfaces++;
				need_cache = use_cache &&
					((use_lm_pix && s->lm_atlas >= 0) ||
					 (use_glow_add && s->has_glow));
				if (need_cache) {
					s->cache_ofs = g_cache_n;
					s->cache_cnt = 0;
					s->cache_frame = frame;
					g_cache_write = 1;
				} else {
					s->cache_cnt = 0;
				}
				lab_emit_poly(m, s, stats, !use_tex, 0,
					      use_lm_vtx ? 1 :
					      (use_lm_chroma ? 2 : 0),
					      use_glow_vtx);
				if (need_cache) {
					g_cache_write = 0;
					if (!g_cache_oom &&
					    g_cache_n > s->cache_ofs)
						s->cache_cnt = g_cache_n - s->cache_ofs;
				}
			}
		}
	}
	stats->base_polys = stats->polys - p0;
	if (!use_tex) {
		int ty, tx, maxh = 0, active = 0;
		for (ty = 0; ty < BS_TILES_Y; ty++) {
			for (tx = 0; tx < BS_TILES_X; tx++) {
				int h = g_tile_hits[ty][tx];
				if (h > 0) {
					active++;
					if (h > maxh)
						maxh = h;
				}
			}
		}
		stats->tile_max = maxh;
		stats->tile_active = active;
	}
	t_base1 = (uint64_t)timer_us_gettime64();
	stats->cpu_base_us = (uint32_t)(t_base1 - t_base0);

	/* Pixel lightmap multiply pass: TR, DST_COLOR/ZERO, white base. */
	t_lm0 = (uint64_t)timer_us_gettime64();
	{
		lab_tex_t *lmtexs = use_lm_chroma ? m->lm_i_atlas : m->lm_atlas;
		int nlm = use_lm_chroma ? m->n_lm_i_atlas : m->n_lm_atlas;
		int any = 0;
		if (use_lm_pix && use_tex && nlm > 0 && lmtexs) {
		for (i = 0; i < nlm && i < LAB_LM_MAX_ATLAS; i++) {
			if (ch.lm_head[i] >= 0 && lmtexs[i].ok) {
				any = 1;
				break;
			}
		}
		if (any) {
			lab_state_list(PVR_LIST_TR_POLY);
			g_state_blend_src = PVR_BLEND_DESTCOLOR;
			g_state_blend_dst = PVR_BLEND_ZERO;
			g_state_texenv = 0;	/* MODULATE: white * lightmap */
			g_state_wrap_clamp = 1;
			g_state_filter = filter;
			g_state_depth_test = 1;
			g_state_depth_write = 0;
			g_state_cull = PVR_CULLING_CCW;
			g_state_specular = 0;
			g_hkey.valid = 0;
			p0 = stats->polys;
			for (i = 0; i < nlm && i < LAB_LM_MAX_ATLAS; i++) {
				if (ch.lm_head[i] < 0)
					continue;
				if (!lmtexs[i].ok)
					continue;
				lab_state_bind(&lmtexs[i]);
				for (si = ch.lm_head[i]; si >= 0;
				     si = m->surfaces[si].lm_next) {
					stats->lm_surfaces++;
					if (!(use_cache &&
					      lab_replay_poly_cached(&m->surfaces[si],
							     stats, 1, frame)))
						lab_emit_poly(m, &m->surfaces[si],
							      stats, 0, 1, 0, 0);
				}
			}
			stats->lm_polys = stats->polys - p0;
		}
		}
	}
	t_lm1 = (uint64_t)timer_us_gettime64();
	stats->cpu_lm_us = (uint32_t)(t_lm1 - t_lm0);

	/* Additive glow pass (TR, ONE/ONE, full surface redraw). */
	t_glow0 = (uint64_t)timer_us_gettime64();
	if (use_glow_add && use_tex) {
		int any = 0;
		for (img = 0; img < ch.nimages && img < LAB_MAX_IMAGES; img++) {
			if (ch.glow_head[img] >= 0) {
				any = 1;
				break;
			}
		}
		if (any) {
			lab_state_list(PVR_LIST_TR_POLY);
			g_state_blend_src = PVR_BLEND_ONE;
			g_state_blend_dst = PVR_BLEND_ONE;
			g_state_texenv = 0;
			g_state_wrap_clamp = 0;
			g_state_filter = filter;
			g_state_depth_test = 1;
			g_state_depth_write = 0;
			g_state_cull = PVR_CULLING_NONE;
			g_state_specular = 0;
			g_hkey.valid = 0;
			p0 = stats->polys;
			for (img = 0; img < ch.nimages && img < LAB_MAX_IMAGES;
			     img++) {
				if (ch.glow_head[img] < 0)
					continue;
				if (img >= m->nimages ||
				    !m->images[img].tex.ok)
					continue;
				lab_state_bind(&m->images[img].tex);
				for (si = ch.glow_head[img]; si >= 0;
				     si = m->surfaces[si].glow_next) {
					stats->glow_surfaces++;
					if (!(use_cache &&
					      lab_replay_poly_cached(&m->surfaces[si],
							     stats, 0, frame)))
						lab_emit_poly(m, &m->surfaces[si],
							      stats, 0, 0, 0, 0);
				}
			}
			stats->glow_polys = stats->polys - p0;
		}
	}
	t_glow1 = (uint64_t)timer_us_gettime64();
	stats->cpu_glow_us = (uint32_t)(t_glow1 - t_glow0);

	/* PT HUD: always open PT (also guarantees a list after empty frames). */
	t_hud0 = (uint64_t)timer_us_gettime64();
	lab_state_list(PVR_LIST_PT_POLY);
	if (nhud > 0)
		lab_hud_draw(hud_lines, nhud);
	t_hud1 = (uint64_t)timer_us_gettime64();
	stats->cpu_hud_us = (uint32_t)(t_hud1 - t_hud0);
	lab_state_end_lists();
	pvr_scene_finish();
	g_stats_ptr = NULL;
}

size_t
lab_pvr_vram_used(void)
{
	return g_vram_used;
}

size_t
lab_pvr_vram_peak(void)
{
	return g_vram_peak;
}

int
lab_pvr_dma_overflow(void)
{
	return g_dma_overflow;
}

void
lab_pvr_dma_buf_kb(unsigned *op, unsigned *tr, unsigned *pt)
{
	if (op)
		*op = LAB_DMA_OP_BYTES / 1024;
	if (tr)
		*tr = LAB_DMA_TR_BYTES / 1024;
	if (pt)
		*pt = LAB_DMA_PT_BYTES / 1024;
}

void
lab_pvr_get_errors(unsigned out[5])
{
	unsigned mask;
	irq_mask_t flags;
	int b;

	if (!out)
		return;
	flags = irq_disable();
	mask = g_err_mask;
	g_err_mask = 0;
	irq_restore(flags);
	for (b = 0; b < 5; b++) {
		if (mask & (1u << b))
			g_err_counts[b]++;
		out[b] = g_err_counts[b];
	}
}

void
lab_pvr_get_stats(uint64_t *reg_ns, uint64_t *rnd_ns,
		  uint64_t *frame_ns, uint64_t *vtx_bytes)
{
	pvr_stats_t st;
	if (pvr_get_stats(&st) != 0)
		return;
	if (reg_ns)
		*reg_ns = st.reg_last_time;
	if (rnd_ns)
		*rnd_ns = st.rnd_last_time;
	if (frame_ns)
		*frame_ns = st.frame_last_time;
	if (vtx_bytes)
		*vtx_bytes = st.vtx_buffer_used;
}

#endif /* PLATFORM_DC */
