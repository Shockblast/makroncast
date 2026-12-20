/*
 * pvrlab - native PVR backend (KOS, Dreamcast only).
 *
 * Direct store-queue submission, no GL, no Quake renderer.  Draws:
 *   OP: background + base model pass(es)
 *   TR: additive glow pass(es)
 *   PT: HUD text (conchars PVR)
 */
#include "lab_pvr.h"

#include <kos.h>
#include <dc/pvr.h>
#include <dc/video.h>
#include <sh4zam/shz_matrix.h>
#include <sh4zam/shz_vector.h>

#include <math.h>
#include <string.h>

#ifdef PLATFORM_DC

#define LAB_W 640
#define LAB_H 480
#define LAB_NEARCLIP 4.0f
#define LAB_GLYPH_PX 8		/* conchars cell (engine PVR_GLYPH_PX) */
#define LAB_GLYPH_UV 0.0625f
/* Text scaling parity with engine R_DrawStringRow: one nearest-sampled
 * pass (no bold), glyph box/advance/line pitch = (int)(8 * scale).
 * Engine menu exposes 1x/1.5x/2x...; shipped mkq2.cfg uses 1.5x. */
#define LAB_HUD_SCALE 1.0f
#define LAB_GLYPH_SIZE ((int)(LAB_GLYPH_PX * LAB_HUD_SCALE))
#define LAB_GLYPH_ADV LAB_GLYPH_SIZE
#define LAB_2D_Z 1.0f
#define LAB_HUD_X 48
#define LAB_HUD_Y 24
#define LAB_HUD_STEP LAB_GLYPH_SIZE
#define LAB_HUD_MAX_Y 456
#define LAB_DEG2U16(d) ((uint16_t)(int32_t)((d) * (65536.0f / 360.0f)))
#define LAB_VBUF_SIZE (2 * 1024 * 1024)	/* per TA buffer (double-buffered) */
#define LAB_VBUF_SAFETY 128		/* reserved verts (alignment/bg/etc.) */
#define LAB_BG_QUAD_VERTS 6

/* KOS vertex-DMA buffers, one per enabled list. pvr_set_vertbuf() splits
 * each buffer into two per-frame halves (ram_target ping-pong); the usable
 * per-frame payload is half - 64 bytes (KOS appends a 32B blank header in
 * DMA mode + a 32B zero end-marker). Buffers are in main RAM. */
#define LAB_DMA_OP_BYTES (1536 * 1024)
#define LAB_DMA_TR_BYTES (1536 * 1024)
#define LAB_DMA_PT_BYTES (512 * 1024)
#define LAB_DMA_MARGIN 64		/* bytes reserved per half for KOS tails */

static uint8_t g_dma_buf_op[LAB_DMA_OP_BYTES] __attribute__((aligned(32)));
static uint8_t g_dma_buf_tr[LAB_DMA_TR_BYTES] __attribute__((aligned(32)));
static uint8_t g_dma_buf_pt[LAB_DMA_PT_BYTES] __attribute__((aligned(32)));

static pvr_ptr_t g_vram_tex[LAB_MAX_MODELS][LAB_MAX_SKINS][3];
static pvr_ptr_t g_vram_font;
static uint32_t g_fmt_tex[LAB_MAX_MODELS][LAB_MAX_SKINS][3];
static uint32_t g_fmt_font;
static uint16_t g_w_tex[LAB_MAX_MODELS][LAB_MAX_SKINS][3];
static uint16_t g_h_tex[LAB_MAX_MODELS][LAB_MAX_SKINS][3];
static int g_tex_ok[LAB_MAX_MODELS][LAB_MAX_SKINS][3];
static int g_font_ok;
static int g_pvr_ready;
static size_t g_vram_used;
static size_t g_vram_peak;
static int g_vbuf_verts;
static int g_model_glcmd_verts[LAB_MAX_MODELS];
static int g_last_inst_req;
static int g_last_inst_drawn;
static int g_last_geo_verts;
static int g_last_hud_verts;
static int g_dma_mode;			/* current frame uses vertex DMA */
static int g_dma_overflow;		/* a list tried to overrun its buffer */
static int g_cur_list = PVR_LIST_NONE;
static uint8_t *g_dma_start;
static uint8_t *g_dma_write;
static uint8_t *g_dma_end;

/* screen-space cache from the base transform, replayed by the glow pass */
static float g_sx[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static float g_sy[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static float g_sz[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static uint8_t g_vis[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static uint32_t g_vcol[LAB_MAX_VERTS];

static shz_mat4x4_t g_view_mvp __attribute__((aligned(32)));

size_t lab_pvr_vram_used(void) { return g_vram_used; }
size_t lab_pvr_vram_peak(void) { return g_vram_peak; }
int lab_pvr_last_inst_req(void) { return g_last_inst_req; }
int lab_pvr_last_inst_drawn(void) { return g_last_inst_drawn; }
int lab_pvr_last_geo_verts(void) { return g_last_geo_verts; }
int lab_pvr_last_hud_verts(void) { return g_last_hud_verts; }
int lab_pvr_vbuf_verts(void) { return g_vbuf_verts; }
int lab_pvr_dma_overflow(void) { return g_dma_overflow; }
void lab_pvr_dma_buf_kb(unsigned *op, unsigned *tr, unsigned *pt)
{
	if (op) *op = LAB_DMA_OP_BYTES / 1024;
	if (tr) *tr = LAB_DMA_TR_BYTES / 1024;
	if (pt) *pt = LAB_DMA_PT_BYTES / 1024;
}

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

static uint32_t
lab_dma_cap_blocks(int list)
{
	size_t total = lab_dma_list_bytes(list);
	if (total < LAB_DMA_MARGIN * 2)
		return 0;
	return (uint32_t)((total / 2 - LAB_DMA_MARGIN) / 32);
}

static void
lab_pvr_set_dma(int on)
{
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
	g_cur_list = list;
	if (g_dma_mode) {
		size_t total = lab_dma_list_bytes(list);
		size_t usable = total / 2 - LAB_DMA_MARGIN;
		g_dma_start = (uint8_t *)pvr_vertbuf_tail(list);
		g_dma_write = g_dma_start;
		g_dma_end = g_dma_start + usable;
	}
}

static void
lab_list_finish(void)
{
	if (g_dma_mode) {
		size_t bytes = (size_t)(g_dma_write - g_dma_start);
		if (bytes > 0)
			pvr_vertbuf_written(g_cur_list, bytes);
	}
	pvr_list_finish();
	g_cur_list = PVR_LIST_NONE;
}

static void
lab_put_raw(const void *data, size_t size)
{
	if (!g_dma_mode) {
		pvr_prim(data, size);
		return;
	}
	if (g_dma_write + size > g_dma_end) {
		g_dma_overflow = 1;
		return;
	}
	memcpy(g_dma_write, data, size);
	g_dma_write += size;
}

static inline void
lab_put_vertex(uint32_t flags, float x, float y, float z, float u, float v,
	       uint32_t argb, uint32_t oargb)
{
	pvr_vertex_t *vp;

	if (g_dma_mode) {
		if (g_dma_write + sizeof(pvr_vertex_t) > g_dma_end) {
			g_dma_overflow = 1;
			return;
		}
		vp = (pvr_vertex_t *)g_dma_write;
		g_dma_write += sizeof(pvr_vertex_t);
	} else {
		vp = pvr_dr_target(NULL);
	}
	vp->flags = flags;
	vp->x = x; vp->y = y; vp->z = z;
	vp->u = u; vp->v = v;
	vp->argb = argb;
	vp->oargb = oargb;
	if (!g_dma_mode)
		pvr_dr_commit(vp);
}

static inline void
lab_put_sprite(const pvr_sprite_txr_t *sp)
{
	if (g_dma_mode) {
		if (g_dma_write + sizeof(*sp) > g_dma_end) {
			g_dma_overflow = 1;
			return;
		}
		memcpy(g_dma_write, sp, sizeof(*sp));
		g_dma_write += sizeof(*sp);
	} else {
		pvr_prim(sp, sizeof(*sp));
	}
}

static uint32_t
lab_pvr_fmt(uint8_t fmt)
{
	switch (fmt) {
	case LAB_FMT_ARGB1555: return PVR_TXRFMT_ARGB1555;
	case LAB_FMT_ARGB4444: return PVR_TXRFMT_ARGB4444;
	case LAB_FMT_RGB565:
	default:                return PVR_TXRFMT_RGB565;
	}
}

static int
lab_upload_tex(const lab_tex_t *t, pvr_ptr_t *vram, uint32_t *fmt,
	       uint16_t *w, uint16_t *h)
{
	pvr_ptr_t p;
	uint32_t flags;

	if (!t || !t->data || !t->size || !t->w || !t->h)
		return 0;
	p = pvr_mem_malloc(t->size);
	if (!p)
		return 0;
	pvr_txr_load(t->data, p, t->size);
	flags = lab_pvr_fmt(t->fmt);
	if (t->code == 3 || t->code == 4 || t->code == 16 || t->code == 17)
		flags |= PVR_TXRFMT_VQ_ENABLE | PVR_TXRFMT_TWIDDLED;
	else
		flags |= PVR_TXRFMT_NONTWIDDLED;
	*vram = p;
	*fmt = flags;
	*w = t->w;
	*h = t->h;
	g_vram_used += t->size;
	if (g_vram_used > g_vram_peak)
		g_vram_peak = g_vram_used;
	return 1;
}

static int
lab_glcmd_vertex_count(const lab_model_t *m)
{
	const int32_t *order;
	int total = 0;

	if (!m || !m->glcmds)
		return 0;
	order = m->glcmds;
	for (;;) {
		int count = *order++;
		int fan;
		if (count == 0)
			break;
		fan = count < 0;
		if (fan)
			count = -count;
		if (count < 3 || count > 64) {
			order += count * 3;
			continue;
		}
		total += fan ? (count - 2) * 3 : count;
		order += count * 3;
	}
	return total;
}

static int
lab_hud_blocks_per_glyph(int mode)
{
	if (mode == LAB_HUD_SPRITE)
		return 2;	/* 64-byte sprite packet = 2 TA 32-byte blocks */
	if (mode == LAB_HUD_STRIP4)
		return 4;	/* one zig-zag 4-vertex strip */
	return 6;		/* two explicit triangles */
}

static int
lab_hud_vertex_count(const lab_hud_t *hud, int mode)
{
	int i, j, n = 0;
	int blocks = lab_hud_blocks_per_glyph(mode);

	if (!hud || !g_font_ok)
		return 0;
	for (i = 0; i < hud->n; i++) {
		const char *s = hud->line[i];
		int y = LAB_HUD_Y + i * LAB_HUD_STEP;
		if (y + LAB_GLYPH_SIZE + 1 > LAB_HUD_MAX_Y)
			break;
		for (j = 0; s[j] && j < LAB_HUD_COLS; j++) {
			unsigned char ch = (unsigned char)s[j];
			if (ch < 32 || ch >= 128)
				ch = '?';
			if (ch != ' ')
				n += blocks;
		}
	}
	return n;
}

int
lab_pvr_init(void)
{
	pvr_init_params_t params;
	int i, k, j;

	vid_set_mode(DM_640x480, PM_RGB565);
	params = pvr_default_params;
	params.opb_sizes[0] = PVR_BINSIZE_16;
	params.opb_sizes[1] = PVR_BINSIZE_0;
	params.opb_sizes[2] = PVR_BINSIZE_16;
	params.opb_sizes[3] = PVR_BINSIZE_0;
	params.opb_sizes[4] = PVR_BINSIZE_16;
	params.vertex_buf_size = LAB_VBUF_SIZE;
	/* DMA-capable KOS mode: a list without pvr_set_vertbuf() falls back
	 * to direct SQ submission, so the lab can switch SQ <-> DMA at
	 * runtime with LAB_F_DMA. Non-DMA mode uses the hybrid path. */
	params.dma_enabled = 1;
	params.fsaa_enabled = 0;
	params.autosort_disabled = 0;
	params.opb_overflow_count = 4;
	params.vbuf_doublebuf_disabled = 0;
	if (pvr_init(&params) < 0)
		return -1;
	pvr_set_bg_color(0.0f, 0.0f, 0.0f);
	g_vbuf_verts = LAB_VBUF_SIZE / (int)sizeof(pvr_vertex_t);
	for (i = 0; i < lab_num_models && i < LAB_MAX_MODELS; i++)
		g_model_glcmd_verts[i] =
			lab_glcmd_vertex_count(&lab_model_state[i]);
	g_last_inst_req = g_last_inst_drawn = 0;
	g_last_geo_verts = g_last_hud_verts = 0;
	g_pvr_ready = 1;

	for (i = 0; i < lab_num_models; i++) {
		for (k = 0; k < LAB_MAX_SKINS; k++) {
			for (j = 0; j < 3; j++)
				g_tex_ok[i][k][j] = 0;
		}
	}
	for (i = 0; i < lab_num_models; i++) {
		const lab_model_asset_t *ma = &lab_models[i];
		for (k = 0; k < ma->nskins && k < LAB_MAX_SKINS; k++) {
			const lab_skin_asset_t *sk = &ma->skins[k];
			g_tex_ok[i][k][0] = lab_upload_tex(&sk->base,
				&g_vram_tex[i][k][0], &g_fmt_tex[i][k][0],
				&g_w_tex[i][k][0], &g_h_tex[i][k][0]);
			g_tex_ok[i][k][1] = lab_upload_tex(&sk->glow,
				&g_vram_tex[i][k][1], &g_fmt_tex[i][k][1],
				&g_w_tex[i][k][1], &g_h_tex[i][k][1]);
			g_tex_ok[i][k][2] = lab_upload_tex(&sk->comb,
				&g_vram_tex[i][k][2], &g_fmt_tex[i][k][2],
				&g_w_tex[i][k][2], &g_h_tex[i][k][2]);
		}
	}
	{
		uint16_t fw = 0, fh = 0;
		g_font_ok = lab_upload_tex(&lab_font_tex, &g_vram_font,
			&g_fmt_font, &fw, &fh);
	}
	return 0;
}

void
lab_pvr_shutdown(void)
{
	if (g_pvr_ready) {
		pvr_shutdown();
		g_pvr_ready = 0;
	}
}

static void
lab_view_setup(float yaw, float pitch, float dist)
{
	float cp = cosf(pitch * (3.14159265f / 180.0f));
	float sp = sinf(pitch * (3.14159265f / 180.0f));
	float cy = cosf(yaw * (3.14159265f / 180.0f));
	float sy = sinf(yaw * (3.14159265f / 180.0f));
	float fx = cp * cy;
	float fy = cp * sy;
	float fz = -sp;
	float ox = -fx * dist;
	float oy = -fy * dist;
	float oz = -fz * dist;
	float nearz = LAB_NEARCLIP;
	float fovy = 40.0f * (3.14159265f / 180.0f);

	shz_xmtrx_init_identity();
	shz_xmtrx_screen((float)LAB_W, (float)LAB_H);
	shz_xmtrx_perspective(fovy, (float)LAB_W / (float)LAB_H, nearz);
	shz_xmtrx_rotate_x_u16(LAB_DEG2U16(-90.0f));
	shz_xmtrx_rotate_z_u16(LAB_DEG2U16(90.0f));
	shz_xmtrx_rotate_y_u16(LAB_DEG2U16(-pitch));
	shz_xmtrx_rotate_z_u16(LAB_DEG2U16(-yaw));
	shz_xmtrx_translate(-ox, -oy, -oz);
	shz_xmtrx_store_aligned32_4x4(&g_view_mvp);
}

static void
lab_pvr_begin_header(pvr_poly_cxt_t *cxt, int list, int tex_slot,
		     int model, int skin, int textured, int env,
		     int blend_src, int blend_dst, int depth_write,
		     int depth_always, int disable_tex_alpha)
{
	pvr_poly_cxt_t c;
	uint32_t fmt;
	pvr_ptr_t vram;
	uint16_t w, h;

	if (textured && g_tex_ok[model][skin][tex_slot]) {
		vram = g_vram_tex[model][skin][tex_slot];
		fmt = g_fmt_tex[model][skin][tex_slot];
		w = g_w_tex[model][skin][tex_slot];
		h = g_h_tex[model][skin][tex_slot];
		pvr_poly_cxt_txr(&c, list, fmt, w, h, vram,
			PVR_FILTER_BILINEAR);
		c.txr.env = (pvr_txr_shading_mode_t)env;
		c.txr.alpha = disable_tex_alpha ? 1 : 0;
		c.txr.uv_clamp = PVR_UVCLAMP_NONE;
	} else {
		pvr_poly_cxt_col(&c, list);
	}

	c.gen.culling = PVR_CULLING_NONE;
	if (list != PVR_LIST_PT_POLY) {
		c.blend.src = (pvr_blend_mode_t)blend_src;
		c.blend.dst = (pvr_blend_mode_t)blend_dst;
		c.depth.comparison = depth_always ? PVR_DEPTHCMP_ALWAYS
			: PVR_DEPTHCMP_GEQUAL;
		c.depth.write = depth_write ? PVR_DEPTHWRITE_ENABLE
			: PVR_DEPTHWRITE_DISABLE;
	} else {
		c.blend.src = (pvr_blend_mode_t)blend_src;
		c.blend.dst = (pvr_blend_mode_t)blend_dst;
		c.depth.comparison = PVR_DEPTHCMP_ALWAYS;
		c.depth.write = PVR_DEPTHWRITE_DISABLE;
	}
	*cxt = c;
}

/* Emit one primitive from glcmd stream using cached screen coordinates.
 * First time (with_transform=1) computes screen coords from verts; later
 * (glow pass, with_transform=0) reuses them. Returns vertices emitted. */
static int
lab_emit_glcmds(const lab_model_t *m, int inst, const float *verts,
		float scale, const float *pos, const uint32_t *colors)
{
	const int32_t *order = m->glcmds;
	int total = 0;

	(void)verts;
	(void)scale;
	(void)pos;
	while (1) {
		int count = *order++;
		int fan, i;
		if (count == 0)
			break;
		fan = count < 0;
		if (fan)
			count = -count;
		if (count > 64) {
			order += count * 3;
			continue;
		}
		if (count < 3) {
			order += count * 3;
			continue;
		}
		if (fan) {
			int base_xyz = order[2];
			for (i = 1; i < count - 1; i++) {
				int i0 = base_xyz;
				int i1 = order[(i * 3) + 2];
				int i2 = order[((i + 1) * 3) + 2];
				int k, idx[3];
				idx[0] = i0; idx[1] = i1; idx[2] = i2;
				if (i0 < 0 || i1 < 0 || i2 < 0 ||
				    i0 >= m->nxyz || i1 >= m->nxyz ||
				    i2 >= m->nxyz)
					continue;
				if (!g_vis[inst][i0] || !g_vis[inst][i1] ||
				    !g_vis[inst][i2])
					continue;
				for (k = 0; k < 3; k++) {
					const int32_t *q;
					float u, v;
					if (k == 0) q = order;
					else if (k == 1) q = order + i * 3;
					else q = order + (i + 1) * 3;
					memcpy(&u, &q[0], 4);
					memcpy(&v, &q[1], 4);
					lab_put_vertex((k == 2) ? PVR_CMD_VERTEX_EOL :
						       PVR_CMD_VERTEX,
						g_sx[inst][idx[k]],
						g_sy[inst][idx[k]],
						g_sz[inst][idx[k]], u, v,
						colors ? colors[idx[k]] : 0xffffffffU,
						0);
				}
				total += 3;
			}
		} else {
			int allvis = 1;
			for (i = 0; i < count; i++) {
				int xyz = order[i * 3 + 2];
				if (xyz < 0 || xyz >= m->nxyz ||
				    !g_vis[inst][xyz]) {
					allvis = 0;
					break;
				}
			}
			if (allvis) {
				for (i = 0; i < count; i++) {
					int xyz = order[i * 3 + 2];
					float u, v;
					memcpy(&u, &order[i * 3], 4);
					memcpy(&v, &order[i * 3 + 1], 4);
					lab_put_vertex((i == count - 1) ?
						       PVR_CMD_VERTEX_EOL :
						       PVR_CMD_VERTEX,
						g_sx[inst][xyz],
						g_sy[inst][xyz],
						g_sz[inst][xyz], u, v,
						colors ? colors[xyz] : 0xffffffffU,
						0);
				}
				total += count;
			}
		}
		order += count * 3;
	}
	return total;
}

static int
lab_emit_mask(const lab_model_asset_t *ma, const lab_model_t *m, int inst,
	      int skin)
{
	const uint8_t *soup = NULL;
	int ntris = lab_mask_for_skin(ma, skin, &soup);
	int t, k, total = 0;

	if (ntris <= 0 || !soup)
		return 0;
	for (t = 0; t < ntris; t++) {
		const uint8_t *p = soup + t * 36;
		float u[3], v[3];
		uint16_t xyz[3];
		int ok = 1;
		lab_mask_tri(p, u, v, xyz);
		for (k = 0; k < 3; k++) {
			if (xyz[k] >= m->nxyz || !g_vis[inst][xyz[k]]) {
				ok = 0;
				break;
			}
		}
		if (!ok)
			continue;
		for (k = 0; k < 3; k++) {
			lab_put_vertex((k == 2) ? PVR_CMD_VERTEX_EOL :
				       PVR_CMD_VERTEX,
				g_sx[inst][xyz[k]], g_sy[inst][xyz[k]],
				g_sz[inst][xyz[k]], u[k], v[k],
				0xffffffffU, 0);
		}
		total += 3;
	}
	return total;
}

static void
lab_prepare_instance(const lab_model_t *m, int inst, const float *verts,
		     float scale, const float *pos)
{
	int v;
	shz_xmtrx_load_4x4(&g_view_mvp);
	shz_xmtrx_translate(pos[0], pos[1], pos[2]);
	shz_xmtrx_scale(scale, scale, scale);
	for (v = 0; v < m->nxyz; v++) {
		const float *p = verts + v * 3;
		shz_vec4_t c = shz_xmtrx_transform_vec4(
			shz_vec4_init(p[0], p[1], p[2], 1.0f));
		float invw;
		if (c.w > 0.0001f)
			invw = 1.0f / c.w;
		else
			invw = 0.0f;
		g_sx[inst][v] = c.x * invw;
		g_sy[inst][v] = c.y * invw;
		g_sz[inst][v] = invw + 0.0001f;
		g_vis[inst][v] = (c.w >= c.z + 0.0001f) ? 1 : 0;
	}
}

static void
lab_bg_quad(void)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	static const float xs[4] = { 0, LAB_W, LAB_W, 0 };
	static const float ys[4] = { 0, 0, LAB_H, LAB_H };
	static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
	int t, k;

	lab_pvr_begin_header(&cxt, PVR_LIST_OP_POLY, 0, 0, 0, 0,
		PVR_TXRENV_MODULATE, PVR_BLEND_ONE, PVR_BLEND_ZERO,
		1, 0, 1);
	pvr_poly_compile(&hdr, &cxt);
	lab_put_raw(&hdr, sizeof(hdr));
	/* Two explicit triangles, depth far behind models. */
	for (t = 0; t < 2; t++) {
		for (k = 0; k < 3; k++) {
			int vi = idx[t * 3 + k];
			lab_put_vertex((k == 2) ? PVR_CMD_VERTEX_EOL :
				       PVR_CMD_VERTEX,
				xs[vi], ys[vi], 0.0001f, 0, 0,
				0xff000000U, 0);
		}
	}
}

static void
lab_hud_draw(const lab_hud_t *hud, int mode)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	int i, j;
	uint32_t white = 0xffffffffU;

	if (!hud || hud->n <= 0)
		return;
	if (!g_font_ok)
		return;

	/* Engine R_DrawStringRow parity: nearest sampling, ONE pass, glyph
	 * box = (int)(8 * scale). Three equivalent glyph forms for A/B:
	 *  - TRIS6:  2 explicit triangles (baseline).
	 *  - STRIP4: 1 four-vertex zig-zag strip TL,TR,BL,BR (shares the
	 *            TR-BL diagonal; perimeter order TL,TR,BR,BL would share
	 *            an edge and leave a triangular gap).
	 *  - SPRITE: 1 64-byte TA sprite packet (fourth corner derived from
	 *            the plane of the first three; compact 16-bit UV exact
	 *            for 1/16 glyph cells). */
	if (mode == LAB_HUD_SPRITE) {
		pvr_sprite_cxt_t sc;
		pvr_sprite_hdr_t shdr;

		pvr_sprite_cxt_txr(&sc, PVR_LIST_PT_POLY, g_fmt_font,
			lab_font_tex.w, lab_font_tex.h, g_vram_font,
			PVR_FILTER_NEAREST);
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
		for (i = 0; i < hud->n; i++) {
			const char *s = hud->line[i];
			int y = LAB_HUD_Y + i * LAB_HUD_STEP;
			if (y + LAB_GLYPH_SIZE + 1 > LAB_HUD_MAX_Y)
				break;
			for (j = 0; s[j] && j < LAB_HUD_COLS; j++) {
				unsigned char ch = (unsigned char)s[j];
				float u0, v0, u1, v1;
				float x0, x1, y0, y1;
				pvr_sprite_txr_t sp;
				if (ch < 32 || ch >= 128)
					ch = '?';
				if (ch == ' ')
					continue;
				u0 = (ch & 15) * LAB_GLYPH_UV;
				v0 = (ch >> 4) * LAB_GLYPH_UV;
				u1 = u0 + LAB_GLYPH_UV;
				v1 = v0 + LAB_GLYPH_UV;
				x0 = (float)(LAB_HUD_X + j * LAB_GLYPH_ADV);
				x1 = x0 + LAB_GLYPH_SIZE;
				y0 = (float)y;
				y1 = y0 + LAB_GLYPH_SIZE;
				sp.flags = PVR_CMD_VERTEX_EOL;
				/* A=bottom-left, B=top-left, C=top-right, D=bottom-right
				 * (same corner order as KOS bumpmap sprite example). */
				sp.ax = x0; sp.ay = y1; sp.az = LAB_2D_Z;
				sp.bx = x0; sp.by = y0; sp.bz = LAB_2D_Z;
				sp.cx = x1; sp.cy = y0; sp.cz = LAB_2D_Z;
				sp.dx = x1; sp.dy = y1;
				sp.dummy = 0;
				sp.auv = PVR_PACK_16BIT_UV(u0, v1);
				sp.buv = PVR_PACK_16BIT_UV(u0, v0);
				sp.cuv = PVR_PACK_16BIT_UV(u1, v0);
				lab_put_sprite(&sp);
			}
		}
		return;
	}

	{
		pvr_poly_cxt_t *c = &cxt;
		pvr_poly_cxt_txr(c, PVR_LIST_PT_POLY, g_fmt_font,
			lab_font_tex.w, lab_font_tex.h, g_vram_font,
			PVR_FILTER_NEAREST);
		c->txr.env = PVR_TXRENV_REPLACE;
		c->txr.alpha = 0;
		c->txr.uv_clamp = PVR_UVCLAMP_UV;
		c->gen.culling = PVR_CULLING_NONE;
		c->blend.src = PVR_BLEND_SRCALPHA;
		c->blend.dst = PVR_BLEND_INVSRCALPHA;
		c->depth.comparison = PVR_DEPTHCMP_ALWAYS;
		c->depth.write = PVR_DEPTHWRITE_DISABLE;
		pvr_poly_compile(&hdr, c);
		lab_put_raw(&hdr, sizeof(hdr));
	}
	for (i = 0; i < hud->n; i++) {
		const char *s = hud->line[i];
		int y = LAB_HUD_Y + i * LAB_HUD_STEP;
		if (y + LAB_GLYPH_SIZE + 1 > LAB_HUD_MAX_Y)
			break;
		for (j = 0; s[j] && j < LAB_HUD_COLS; j++) {
			unsigned char ch = (unsigned char)s[j];
			float u0, v0, u1, v1;
			float x0, x1, y0, y1;
			static const int qidx[6] = { 0, 1, 2, 0, 2, 3 };
			static const int qidx4[4] = { 0, 1, 3, 2 };
			float qu[4], qv[4], qx[4], qy[4];
			int k;
			if (ch < 32 || ch >= 128)
				ch = '?';
			if (ch == ' ')
				continue;
			u0 = (ch & 15) * LAB_GLYPH_UV;
			v0 = (ch >> 4) * LAB_GLYPH_UV;
			u1 = u0 + LAB_GLYPH_UV;
			v1 = v0 + LAB_GLYPH_UV;
			x0 = (float)(LAB_HUD_X + j * LAB_GLYPH_ADV);
			x1 = x0 + LAB_GLYPH_SIZE;
			y0 = (float)y;
			y1 = y0 + LAB_GLYPH_SIZE;
			/* quad indices: 0=TL, 1=TR, 2=BR, 3=BL */
			qu[0] = u0; qv[0] = v0;
			qu[1] = u1; qv[1] = v0;
			qu[2] = u1; qv[2] = v1;
			qu[3] = u0; qv[3] = v1;
			qx[0] = x0; qy[0] = y0;
			qx[1] = x1; qy[1] = y0;
			qx[2] = x1; qy[2] = y1;
			qx[3] = x0; qy[3] = y1;
			if (mode == LAB_HUD_STRIP4) {
				for (k = 0; k < 4; k++) {
					int vi = qidx4[k];
					lab_put_vertex((k == 3) ?
						PVR_CMD_VERTEX_EOL :
						PVR_CMD_VERTEX,
						qx[vi], qy[vi], LAB_2D_Z,
						qu[vi], qv[vi], white, 0);
				}
			} else {
				int t;
				for (t = 0; t < 2; t++) {
					for (k = 0; k < 3; k++) {
						int vi = qidx[t * 3 + k];
						lab_put_vertex((k == 2) ?
							PVR_CMD_VERTEX_EOL :
							PVR_CMD_VERTEX,
							qx[vi], qy[vi], LAB_2D_Z,
							qu[vi], qv[vi], white, 0);
					}
				}
			}
		}
	}
}

static void
lab_pvr_header_op(int model, int skin, int tex_slot, int textured)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	lab_pvr_begin_header(&cxt, PVR_LIST_OP_POLY, tex_slot, model, skin,
		textured, PVR_TXRENV_MODULATE, PVR_BLEND_ONE, PVR_BLEND_ZERO,
		1, 0, 1);
	pvr_poly_compile(&hdr, &cxt);
	lab_put_raw(&hdr, sizeof(hdr));
}

static void
lab_pvr_header_tr(int model, int skin, int tex_slot, int textured,
		  int combined)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	lab_pvr_begin_header(&cxt, PVR_LIST_TR_POLY, tex_slot, model, skin,
		textured, PVR_TXRENV_MODULATE,
		combined ? PVR_BLEND_SRCALPHA : PVR_BLEND_ONE,
		PVR_BLEND_ONE, 0, 0, 0);
	pvr_poly_compile(&hdr, &cxt);
	lab_put_raw(&hdr, sizeof(hdr));
}

void
lab_pvr_render(const lab_draw_frame_t *fr, const lab_hud_t *hud)
{
	int i, k;
	int need_glow;
	int base_on = (fr->flags & LAB_F_BASE) ? 1 : 0;
	int tex_on = (fr->flags & LAB_F_TEXTURES) ? 1 : 0;
	int light_on = (fr->flags & LAB_F_LIGHT) ? 1 : 0;
	int glow_on = (fr->flags & LAB_F_GLOW) ? 1 : 0;
	int mask_on = (fr->flags & LAB_F_MASK) ? 1 : 0;
	int is_vertex = (fr->method == LAB_GLOW_VERTEX_WEIGHT);
	int combined = (fr->method == LAB_GLOW_COMBINED_MASK);
	int lit = light_on ? (int)(fr->light * 255.0f + 0.5f) : 255;
	int use_glow_mask;
	int allowed[LAB_SUBMIT_MAX_INST];
	int req = 0, drawn = 0;
	int planned = 0, budget_cap;
	int op_planned, tr_planned;
	uint32_t dma_op_cap, dma_tr_cap, dma_pt_cap;
	int want_dma = (fr->flags & LAB_F_DMA) ? 1 : 0;
	int draw_hud = 1;
	int hud_v, geo_verts;

	g_dma_overflow = 0;
	if (!g_pvr_ready) {
		g_last_inst_req = 0;
		g_last_inst_drawn = 0;
		g_last_geo_verts = 0;
		g_last_hud_verts = 0;
		return;
	}
	if (lit < 0) lit = 0;
	if (lit > 255) lit = 255;

	need_glow = glow_on && !is_vertex && fr->ninst > 0;
	use_glow_mask = need_glow && mask_on &&
		(fr->method == LAB_GLOW_SEPARATE_MASK ||
		 fr->method == LAB_GLOW_COMBINED_MASK);

	/* Vertex-buffer budget: HUD + bg quad + safety are reserved, then
	 * whole instances are admitted only while their worst-case vertex
	 * count fits. The estimate is an upper bound (visibility may skip
	 * more), and instances are never split mid-strip. */
	hud_v = lab_hud_vertex_count(hud, fr->hud_mode);
	dma_op_cap = lab_dma_cap_blocks(PVR_LIST_OP_POLY);
	dma_tr_cap = lab_dma_cap_blocks(PVR_LIST_TR_POLY);
	dma_pt_cap = lab_dma_cap_blocks(PVR_LIST_PT_POLY);
	if (want_dma && (uint32_t)(1 + hud_v + 4) > dma_pt_cap) {
		draw_hud = 0;
		hud_v = 0;
	}
	budget_cap = g_vbuf_verts - hud_v - LAB_BG_QUAD_VERTS -
		LAB_VBUF_SAFETY;
	if (budget_cap < 0)
		budget_cap = 0;
	op_planned = 1 + LAB_BG_QUAD_VERTS;	/* bg header + quad */
	tr_planned = 0;
	for (i = 0; i < fr->ninst && i < LAB_SUBMIT_MAX_INST; i++) {
		const lab_draw_inst_t *di = &fr->inst[i];
		const lab_model_asset_t *ma;
		int skin = di->skin;
		int cost = 0, op_cost = 0, tr_cost = 0;

		allowed[i] = 0;
		if (di->model < 0 || di->model >= lab_num_models)
			continue;
		req++;
		ma = &lab_models[di->model];
		if (skin < 0 || skin >= ma->nskins)
			skin = 0;
		if (base_on) {
			op_cost = 1 + g_model_glcmd_verts[di->model];
			cost += g_model_glcmd_verts[di->model];
		}
		if (need_glow) {
			if (use_glow_mask) {
				int nt = lab_mask_for_skin(ma, skin, NULL);
				tr_cost = 1 + (nt > 0 ? nt * 3 : 0);
				if (nt > 0)
					cost += nt * 3;
			} else {
				tr_cost = 1 + g_model_glcmd_verts[di->model];
				cost += g_model_glcmd_verts[di->model];
			}
		}
		if (planned + cost > budget_cap)
			continue;
		if (want_dma &&
		    (uint32_t)(op_planned + op_cost + 4) > dma_op_cap)
			continue;
		if (want_dma &&
		    (uint32_t)(tr_planned + tr_cost + 4) > dma_tr_cap)
			continue;
		allowed[i] = 1;
		planned += cost;
		op_planned += op_cost;
		tr_planned += tr_cost;
		drawn++;
	}

	geo_verts = LAB_BG_QUAD_VERTS;
	lab_view_setup(fr->cam_yaw, fr->cam_pitch, fr->cam_dist);
	pvr_wait_ready();
	if (want_dma != g_dma_mode)
		lab_pvr_set_dma(want_dma);
	pvr_scene_begin();

	/* OP list */
	lab_list_begin(PVR_LIST_OP_POLY);
	lab_bg_quad();

	for (i = 0; i < fr->ninst && i < LAB_SUBMIT_MAX_INST; i++) {
		const lab_draw_inst_t *di = &fr->inst[i];
		const lab_model_t *m;
		const lab_model_asset_t *ma;
		int skin = di->skin;
		if (!allowed[i])
			continue;
		if (di->model < 0 || di->model >= lab_num_models)
			continue;
		m = &lab_model_state[di->model];
		ma = &lab_models[di->model];
		if (skin < 0 || skin >= ma->nskins)
			skin = 0;

		lab_prepare_instance(m, i, di->verts, di->scale, di->pos);

		if (!base_on)
			continue;

		for (k = 0; k < m->nxyz; k++) {
			int c = lit;
			if (is_vertex && glow_on) {
				const uint8_t *w = ma->skins[skin].weights;
				if (w && (uint32_t)k < ma->skins[skin].weights_size) {
					c += w[k];
					if (c > 255) c = 255;
				}
			}
			g_vcol[k] = 0xff000000U |
				((uint32_t)c << 16) | ((uint32_t)c << 8) |
				(uint32_t)c;
		}
		{
			int slot = combined ? 2 : 0;
			lab_pvr_header_op(di->model, skin, slot, tex_on);
			geo_verts += lab_emit_glcmds(m, i, di->verts,
				di->scale, di->pos, g_vcol);
		}
	}
	lab_list_finish();

	if (need_glow) {
		lab_list_begin(PVR_LIST_TR_POLY);
		for (i = 0; i < fr->ninst && i < LAB_SUBMIT_MAX_INST; i++) {
			const lab_draw_inst_t *di = &fr->inst[i];
			const lab_model_t *m;
			const lab_model_asset_t *ma;
			int skin = di->skin;
			int slot;
			if (!allowed[i])
				continue;
			if (di->model < 0 || di->model >= lab_num_models)
				continue;
			m = &lab_model_state[di->model];
			ma = &lab_models[di->model];
			if (skin < 0 || skin >= ma->nskins)
				skin = 0;
			slot = combined ? 2 : 1;
			lab_pvr_header_tr(di->model, skin, slot, tex_on,
				combined);
			if (use_glow_mask) {
				geo_verts += lab_emit_mask(ma, m, i, skin);
			} else {
				geo_verts += lab_emit_glcmds(m, i, di->verts,
					di->scale, di->pos, NULL);
			}
		}
		lab_list_finish();
	}

	/* PT HUD (also guarantees a list after empty decode-only frames) */
	lab_list_begin(PVR_LIST_PT_POLY);
	if (draw_hud)
		lab_hud_draw(hud, fr->hud_mode);
	lab_list_finish();

	pvr_scene_finish();

	g_last_inst_req = req;
	g_last_inst_drawn = drawn;
	g_last_geo_verts = geo_verts;
	g_last_hud_verts = hud_v;
}

#endif /* PLATFORM_DC */
