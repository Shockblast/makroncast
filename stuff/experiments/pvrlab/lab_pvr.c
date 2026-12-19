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
#define LAB_GLYPH_PX 16		/* 8x8 conchars cell rendered at 2x */
#define LAB_GLYPH_ADV 18		/* 16 px glyph + 2 px gap */
#define LAB_GLYPH_UV 0.0625f
#define LAB_2D_Z 1.0f
#define LAB_HUD_X 48
#define LAB_HUD_Y 24
#define LAB_HUD_STEP 20
#define LAB_HUD_PANEL_X 40
#define LAB_HUD_PANEL_Y 16
#define LAB_HUD_PANEL_W 560
#define LAB_HUD_MAX_Y 456
#define LAB_DEG2U16(d) ((uint16_t)(int32_t)((d) * (65536.0f / 360.0f)))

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

/* screen-space cache from the base transform, replayed by the glow pass */
static float g_sx[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static float g_sy[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static float g_sz[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static uint8_t g_vis[LAB_SUBMIT_MAX_INST][LAB_MAX_VERTS];
static uint32_t g_vcol[LAB_MAX_VERTS];

static shz_mat4x4_t g_view_mvp __attribute__((aligned(32)));

size_t lab_pvr_vram_used(void) { return g_vram_used; }
size_t lab_pvr_vram_peak(void) { return g_vram_peak; }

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
	params.vertex_buf_size = 1024 * 1024;
	params.dma_enabled = 0;
	params.fsaa_enabled = 0;
	params.autosort_disabled = 0;
	params.opb_overflow_count = 4;
	params.vbuf_doublebuf_disabled = 0;
	if (pvr_init(&params) < 0)
		return -1;
	pvr_set_bg_color(0.5f, 0.5f, 0.5f);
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
					pvr_vertex_t *vp = pvr_dr_target(NULL);
					vp->flags = (k == 2) ?
						PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
					vp->x = g_sx[inst][idx[k]];
					vp->y = g_sy[inst][idx[k]];
					vp->z = g_sz[inst][idx[k]];
					{
						const int32_t *q;
						float u, v;
						if (k == 0) q = order;
						else if (k == 1) q = order + i * 3;
						else q = order + (i + 1) * 3;
						memcpy(&u, &q[0], 4);
						memcpy(&v, &q[1], 4);
						vp->u = u;
						vp->v = v;
					}
					vp->argb = colors ? colors[idx[k]] : 0xffffffffU;
					vp->oargb = 0;
					pvr_dr_commit(vp);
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
					pvr_vertex_t *vp = pvr_dr_target(NULL);
					float u, v;
					memcpy(&u, &order[i * 3], 4);
					memcpy(&v, &order[i * 3 + 1], 4);
					vp->flags = (i == count - 1) ?
						PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
					vp->x = g_sx[inst][xyz];
					vp->y = g_sy[inst][xyz];
					vp->z = g_sz[inst][xyz];
					vp->u = u;
					vp->v = v;
					vp->argb = colors ? colors[xyz] : 0xffffffffU;
					vp->oargb = 0;
					pvr_dr_commit(vp);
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
			pvr_vertex_t *vp = pvr_dr_target(NULL);
			vp->flags = (k == 2) ?
				PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = g_sx[inst][xyz[k]];
			vp->y = g_sy[inst][xyz[k]];
			vp->z = g_sz[inst][xyz[k]];
			vp->u = u[k];
			vp->v = v[k];
			vp->argb = 0xffffffffU;
			vp->oargb = 0;
			pvr_dr_commit(vp);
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
	pvr_vertex_t *vp;
	static const float xs[4] = { 0, LAB_W, LAB_W, 0 };
	static const float ys[4] = { 0, 0, LAB_H, LAB_H };
	static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
	int t, k;

	lab_pvr_begin_header(&cxt, PVR_LIST_OP_POLY, 0, 0, 0, 0,
		PVR_TXRENV_MODULATE, PVR_BLEND_ONE, PVR_BLEND_ZERO,
		1, 0, 1);
	pvr_poly_compile(&hdr, &cxt);
	pvr_prim(&hdr, sizeof(hdr));
	/* Two explicit triangles, depth far behind models. */
	for (t = 0; t < 2; t++) {
		for (k = 0; k < 3; k++) {
			int vi = idx[t * 3 + k];
			vp = pvr_dr_target(NULL);
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL
					     : PVR_CMD_VERTEX;
			vp->x = xs[vi]; vp->y = ys[vi]; vp->z = 0.0001f;
			vp->u = 0; vp->v = 0;
			vp->argb = 0xff808080U; vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
}

static void
lab_solid_quad(float x0, float y0, float x1, float y1, uint32_t argb)
{
	pvr_vertex_t *vp;
	int tri, k;
	float xs[4], ys[4];
	int idx[6] = { 0, 1, 2, 0, 2, 3 };

	xs[0] = x0; ys[0] = y0;
	xs[1] = x1; ys[1] = y0;
	xs[2] = x1; ys[2] = y1;
	xs[3] = x0; ys[3] = y1;
	for (tri = 0; tri < 2; tri++) {
		for (k = 0; k < 3; k++) {
			int vi = idx[tri * 3 + k];
			vp = pvr_dr_target(NULL);
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = xs[vi]; vp->y = ys[vi];
			vp->z = LAB_2D_Z; vp->u = 0; vp->v = 0;
			vp->argb = argb; vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
}

static void
lab_hud_draw(const lab_hud_t *hud)
{
	pvr_poly_cxt_t cxt;
	pvr_poly_hdr_t hdr;
	pvr_vertex_t *vp;
	int i, j, pass;
	int panel_h;
	uint32_t bg = 0xff000000U;	/* CRT: opaque black panel */
	uint32_t white = 0xffffffffU;

	if (!hud || hud->n <= 0)
		return;
	panel_h = 12 + hud->n * LAB_HUD_STEP;
	if (LAB_HUD_PANEL_Y + panel_h > LAB_HUD_MAX_Y)
		panel_h = LAB_HUD_MAX_Y - LAB_HUD_PANEL_Y;

	/* opaque dark panel inside CRT safe area (two triangles) */
	lab_pvr_begin_header(&cxt, PVR_LIST_PT_POLY, 0, 0, 0, 0,
		PVR_TXRENV_MODULATE, PVR_BLEND_SRCALPHA,
		PVR_BLEND_INVSRCALPHA, 0, 1, 1);
	pvr_poly_compile(&hdr, &cxt);
	pvr_prim(&hdr, sizeof(hdr));
	lab_solid_quad((float)LAB_HUD_PANEL_X, (float)LAB_HUD_PANEL_Y,
		(float)(LAB_HUD_PANEL_X + LAB_HUD_PANEL_W),
		(float)(LAB_HUD_PANEL_Y + panel_h), bg);

	if (!g_font_ok)
		return;

	/* crisp text: nearest sampling, bold by drawing each glyph at x and x+1 */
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
		pvr_prim(&hdr, sizeof(hdr));
	}
	for (i = 0; i < hud->n; i++) {
		const char *s = hud->line[i];
		int y = LAB_HUD_Y + i * LAB_HUD_STEP;
		if (y + LAB_GLYPH_PX + 1 > LAB_HUD_MAX_Y)
			break;
		for (j = 0; s[j] && j < LAB_HUD_COLS; j++) {
			unsigned char ch = (unsigned char)s[j];
			float u0, v0, u1, v1;
			float x0, x1, y0, y1;
			if (ch < 32 || ch >= 128)
				ch = '?';
			if (ch == ' ')
				continue;
			u0 = (ch & 15) * LAB_GLYPH_UV;
			v0 = (ch >> 4) * LAB_GLYPH_UV;
			u1 = u0 + LAB_GLYPH_UV;
			v1 = v0 + LAB_GLYPH_UV;
			x0 = (float)(LAB_HUD_X + j * LAB_GLYPH_ADV);
			x1 = x0 + LAB_GLYPH_PX;
			y0 = (float)y;
			y1 = y0 + LAB_GLYPH_PX;
			for (pass = 0; pass < 2; pass++) {
				float ox = x0 + (float)pass;
				float ex = x1 + (float)pass;
				float oy = y0 + (float)pass;
				float ey = y1 + (float)pass;
				vp = pvr_dr_target(NULL);
				vp->flags = PVR_CMD_VERTEX; vp->x = ox; vp->y = oy;
				vp->z = LAB_2D_Z; vp->u = u0; vp->v = v0;
				vp->argb = white; vp->oargb = 0; pvr_dr_commit(vp);
				vp = pvr_dr_target(NULL);
				vp->flags = PVR_CMD_VERTEX; vp->x = ex; vp->y = oy;
				vp->z = LAB_2D_Z; vp->u = u1; vp->v = v0;
				vp->argb = white; vp->oargb = 0; pvr_dr_commit(vp);
				vp = pvr_dr_target(NULL);
				vp->flags = PVR_CMD_VERTEX; vp->x = ex; vp->y = ey;
				vp->z = LAB_2D_Z; vp->u = u1; vp->v = v1;
				vp->argb = white; vp->oargb = 0; pvr_dr_commit(vp);
				vp = pvr_dr_target(NULL);
				vp->flags = PVR_CMD_VERTEX_EOL; vp->x = ox; vp->y = ey;
				vp->z = LAB_2D_Z; vp->u = u0; vp->v = v1;
				vp->argb = white; vp->oargb = 0; pvr_dr_commit(vp);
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
	pvr_prim(&hdr, sizeof(hdr));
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
	pvr_prim(&hdr, sizeof(hdr));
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

	if (!g_pvr_ready)
		return;
	if (lit < 0) lit = 0;
	if (lit > 255) lit = 255;

	lab_view_setup(fr->cam_yaw, fr->cam_pitch, fr->cam_dist);
	pvr_wait_ready();
	pvr_scene_begin();

	need_glow = glow_on && !is_vertex && fr->ninst > 0;

	/* OP list */
	pvr_list_begin(PVR_LIST_OP_POLY);
	lab_bg_quad();

	for (i = 0; i < fr->ninst && i < LAB_SUBMIT_MAX_INST; i++) {
		const lab_draw_inst_t *di = &fr->inst[i];
		const lab_model_t *m;
		const lab_model_asset_t *ma;
		int skin = di->skin;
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
			lab_emit_glcmds(m, i, di->verts, di->scale, di->pos,
				g_vcol);
		}
	}
	pvr_list_finish();

	if (need_glow) {
		pvr_list_begin(PVR_LIST_TR_POLY);
		for (i = 0; i < fr->ninst; i++) {
			const lab_draw_inst_t *di = &fr->inst[i];
			const lab_model_t *m;
			const lab_model_asset_t *ma;
			int skin = di->skin;
			int slot;
			if (di->model < 0 || di->model >= lab_num_models)
				continue;
			m = &lab_model_state[di->model];
			ma = &lab_models[di->model];
			if (skin < 0 || skin >= ma->nskins)
				skin = 0;
			slot = combined ? 2 : 1;
			lab_pvr_header_tr(di->model, skin, slot, tex_on,
				combined);
			if (mask_on && (fr->method == LAB_GLOW_SEPARATE_MASK ||
					fr->method == LAB_GLOW_COMBINED_MASK)) {
				lab_emit_mask(ma, m, i, skin);
			} else {
				lab_emit_glcmds(m, i, di->verts, di->scale,
					di->pos, NULL);
			}
		}
		pvr_list_finish();
	}

	/* PT HUD (also guarantees a list after empty decode-only frames) */
	pvr_list_begin(PVR_LIST_PT_POLY);
	lab_hud_draw(hud);
	pvr_list_finish();

	pvr_scene_finish();
}

#endif /* PLATFORM_DC */
