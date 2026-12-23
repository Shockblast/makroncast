/*
 * bsplab - standalone Dreamcast world (MCBSP + textures + glow) lab.
 *
 * Controls:
 *   stick      : look (yaw/pitch, inverted)
 *   Y / A      : move forward / backward
 *   X / B      : strafe left / right
 *   D-pad up/down : select option (tex, near, cache, clean, lm, gl, cap, rst, dma)
 *   D-pad left/right: toggle/cycle option (or action):
 *     tex  off/on (off = heatmap), near 0/1, cache 0/1, clean 0/1,
 *     lm off/pix/vtx/s16/s88, gl off/add/vtx, cap stop/start, rst reset view,
 *     dma 0/1 (KOS hybrid vertex DMA, all lists buffered vs direct SQ)
 *   START      : run the automatic capture suite on the current map at the
 *                current view (START again aborts); map/view are not reset
 *   L / R trig : previous / next map (edges)
 *   both trig+START: exit (like pvrlab)
 */
#include "bsplab.h"
#include "lab_bundle.h"
#include "lab_bsp.h"
#include "lab_pvr.h"

#include <kos.h>
#include <kos/thread.h>
#include <kos/timer.h>
#include <dc/pvr.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

KOS_INIT_FLAGS(INIT_IRQ | INIT_CDROM | INIT_MAPLE_ALL | INIT_CONTROLLER);

#define CAP_WARMUP 30
#define CAP_FRAMES 180

#define OPT_TEX   0
#define OPT_NEAR  1
#define OPT_CACHE 2
#define OPT_CLEAN 3
#define OPT_LM    4
#define OPT_GLOW  5
#define OPT_CAP   6
#define OPT_RST   7
#define OPT_DMA   8
#define NOPTS     9

/* Automatic suite: one capture per relevant A/B combination, same map/view.
 * Kept intentionally focused (16 cases, ~1.2 min/map); edit this table to
 * add/remove cases without touching the loop logic. */
typedef struct {
	const char *name;
	unsigned flags;	/* CLEAN/CACHE/NEAREST bits; base+tex+sky implied */
	int lm;
	int glow;
} lab_auto_case_t;

static const lab_auto_case_t g_auto_cases[] = {
	{ "raw_base",              0,
	  BS_LM_OFF,    BS_GLOW_OFF },
	{ "cln_base",              BS_F_CLEAN,
	  BS_LM_OFF,    BS_GLOW_OFF },
	{ "cln_glow_add",          BS_F_CLEAN,
	  BS_LM_OFF,    BS_GLOW_ADD },
	{ "cln_glow_vtx",          BS_F_CLEAN,
	  BS_LM_OFF,    BS_GLOW_VERTEX },
	{ "cln_pix",               BS_F_CLEAN,
	  BS_LM_PIXEL,  BS_GLOW_OFF },
	{ "cln_pix_glow_add",      BS_F_CLEAN,
	  BS_LM_PIXEL,  BS_GLOW_ADD },
	{ "cln_pix_glow_add_cac",  BS_F_CLEAN | BS_F_CACHE,
	  BS_LM_PIXEL,  BS_GLOW_ADD },
	{ "cln_pix_glow_add_near", BS_F_CLEAN | BS_F_NEAREST,
	  BS_LM_PIXEL,  BS_GLOW_ADD },
	{ "cln_pix_glow_vtx",      BS_F_CLEAN,
	  BS_LM_PIXEL,  BS_GLOW_VERTEX },
	{ "cln_vtx_glow_add",      BS_F_CLEAN,
	  BS_LM_VERTEX, BS_GLOW_ADD },
	{ "cln_s16_glow_add",      BS_F_CLEAN,
	  BS_LM_SPLIT16, BS_GLOW_ADD },
	{ "cln_s16_glow_add_cac",  BS_F_CLEAN | BS_F_CACHE,
	  BS_LM_SPLIT16, BS_GLOW_ADD },
	{ "cln_s88_glow_add",      BS_F_CLEAN,
	  BS_LM_SPLIT88, BS_GLOW_ADD },
	{ "raw_pix_glow_add",      0,
	  BS_LM_PIXEL,  BS_GLOW_ADD },
	{ "cln_pix_glow_add_dma",  BS_F_CLEAN | BS_F_DMA,
	  BS_LM_PIXEL,  BS_GLOW_ADD },
	{ "cln_pix_glow_add_cac_dma", BS_F_CLEAN | BS_F_CACHE | BS_F_DMA,
	  BS_LM_PIXEL,  BS_GLOW_ADD },
};
#define AUTO_CASE_COUNT ((int)(sizeof(g_auto_cases) / sizeof(g_auto_cases[0])))

typedef struct {
	uint32_t frames;
	uint64_t sum_frame, min_frame, max_frame;
	uint64_t sum_render, min_render, max_render;
	uint64_t sum_reg, min_reg, max_reg;
	uint64_t sum_buf, min_buf, max_buf;
	uint64_t sum_rnd, min_rnd, max_rnd;
	uint64_t sum_pframe, min_pframe, max_pframe;
	uint64_t sum_vtx, min_vtx, max_vtx;
	uint64_t sum_surf, min_surf, max_surf;
	uint64_t sum_polys, min_polys, max_polys;
	uint64_t sum_verts, min_verts, max_verts;
	uint64_t sum_stripf, min_stripf, max_stripf;
	uint64_t sum_stripfan, min_stripfan, max_stripfan;
	uint64_t sum_clip, min_clip, max_clip;
	uint64_t sum_glow, min_glow, max_glow;
	uint64_t sum_lmsurf, min_lmsurf, max_lmsurf;
	uint64_t sum_prep, min_prep, max_prep;
	uint64_t sum_base, min_base, max_base;
	uint64_t sum_lm, min_lm, max_lm;
	uint64_t sum_glowcpu, min_glowcpu, max_glowcpu;
	uint64_t sum_hud, min_hud, max_hud;
} lab_cap_t;

static lab_pak_t g_pak;
static bs_map_desc_t g_maps[BS_MAX_MAPS];
static int g_nmaps;
static int g_map_idx;
static lab_map_t g_map;
static int g_map_ok;
static float g_view[5];
static unsigned g_flags = BS_F_BASE | BS_F_TEXTURES | BS_F_SKY;
static int g_lm_mode = BS_LM_OFF;
static int g_glow_mode = BS_GLOW_ADD;
static float g_time;
static bs_lm_state_t g_lm;
static bs_frame_stats_t g_stats;
static lab_cap_t g_cap;
static int g_cap_active;
static int g_cap_dma_overflow;
static int g_cap_warmup_left;
static int g_auto_active;
static int g_auto_idx;
static unsigned g_auto_saved_flags;
static int g_auto_saved_lm;
static int g_auto_saved_glow;
static int g_opt_sel;
static int g_exit_requested;
static char g_report_msg[96];
static uint64_t g_last_frame_us, g_last_render_us;
static pvr_stats_t g_last_pvr;
static int g_last_pvr_ok;

static uint64_t
lab_now_us(void)
{
	return (uint64_t)timer_us_gettime64();
}

static int
edge(uint32_t cur, uint32_t *prev, uint32_t bit)
{
	int e = (cur & bit) && !(*prev & bit);
	if (e)
		*prev |= bit;
	else if (!(cur & bit))
		*prev &= ~bit;
	return e;
}

static void
minmax_add(uint64_t v, uint64_t *sum, uint64_t *mn, uint64_t *mx, int first)
{
	*sum += v;
	if (first || v < *mn)
		*mn = v;
	if (first || v > *mx)
		*mx = v;
}

static void
cap_clear(void)
{
	memset(&g_cap, 0, sizeof(g_cap));
	g_cap_active = 0;
	g_cap_dma_overflow = 0;
	g_cap_warmup_left = 0;
}

static void
auto_apply_case(int idx)
{
	const lab_auto_case_t *c = &g_auto_cases[idx];

	g_flags = BS_F_BASE | BS_F_TEXTURES | BS_F_SKY | c->flags;
	g_lm_mode = c->lm;
	g_glow_mode = c->glow;
	cap_clear();
	g_cap_active = 1;
	g_cap_warmup_left = CAP_WARMUP;
	snprintf(g_report_msg, sizeof(g_report_msg), "auto %d/%d %s",
		 idx + 1, AUTO_CASE_COUNT, c->name);
}

static void
auto_start(void)
{
	if (!g_map_ok || g_auto_active)
		return;
	g_auto_saved_flags = g_flags;
	g_auto_saved_lm = g_lm_mode;
	g_auto_saved_glow = g_glow_mode;
	g_auto_active = 1;
	g_auto_idx = 0;
	auto_apply_case(0);
	printf("bsplab: auto suite start %d cases map %s\n",
	       AUTO_CASE_COUNT,
	       g_maps[g_map_idx % (g_nmaps ? g_nmaps : 1)].name);
}

static void
auto_restore(int completed)
{
	int done = completed ? AUTO_CASE_COUNT : g_auto_idx;

	g_auto_active = 0;
	cap_clear();
	g_flags = g_auto_saved_flags;
	g_lm_mode = g_auto_saved_lm;
	g_glow_mode = g_auto_saved_glow;
	snprintf(g_report_msg, sizeof(g_report_msg),
		 completed ? "auto done %d/%d" : "auto stop %d/%d",
		 done, AUTO_CASE_COUNT);
	printf("bsplab: %s\n", g_report_msg);
}

static void
auto_advance(void)
{
	if (!g_auto_active || g_cap_active)
		return;
	if (g_auto_idx + 1 >= AUTO_CASE_COUNT) {
		auto_restore(1);
		return;
	}
	g_auto_idx++;
	auto_apply_case(g_auto_idx);
}

static int
parse_manifest(char *text)
{
	char *line;
	g_nmaps = 0;
	line = text;
	while (line && *line && g_nmaps < BS_MAX_MAPS) {
		char *nl = strchr(line, '\n');
		char name[32], entry[80], sky[32], dash[4];
		float v0, v1, v2, v3, v4;
		if (nl)
			*nl = '\0';
		if (strncmp(line, "MAP ", 4) == 0) {
			sky[0] = '\0';
			if (sscanf(line, "MAP %31s %79s %31s %f %f %f %f %f",
				   name, entry, sky, &v0, &v1, &v2, &v3, &v4) == 8) {
				bs_map_desc_t *d = &g_maps[g_nmaps++];
				memset(d, 0, sizeof(*d));
				snprintf(d->name, sizeof(d->name), "%s", name);
				snprintf(d->map_entry, sizeof(d->map_entry), "%s",
					 entry);
				if (strcmp(sky, "-") == 0 || strcmp(sky, "0") == 0)
					sky[0] = '\0';
				snprintf(d->sky, sizeof(d->sky), "%s", sky);
				d->view[0] = v0;
				d->view[1] = v1;
				d->view[2] = v2;
				d->view[3] = v3;
				d->view[4] = v4;
			}
			(void)dash;
		}
		if (!nl)
			break;
		line = nl + 1;
	}
	return g_nmaps;
}

static int
load_current_map(void)
{
	char err[96];
	bs_map_desc_t *d;

	if (!g_nmaps)
		return 0;
	d = &g_maps[g_map_idx % g_nmaps];
	if (g_map_ok) {
		pvr_wait_ready();
		lab_map_free(&g_map);
		g_map_ok = 0;
	}
	cap_clear();
	if (!lab_map_load(&g_map, &g_pak, d, err, sizeof(err))) {
		g_report_msg[0] = '\0';
		printf("bsplab: map load failed: %s\n", err);
		return 0;
	}
	g_map_ok = 1;
	memcpy(g_view, d->view, sizeof(g_view));
	g_time = 0.0f;
	g_report_msg[0] = '\0';
	printf("bsplab: loaded %s (%lu ms, %d surfaces, tex %d/%d, glow %d/%d)\n",
	       d->name, (unsigned long)g_map.load_ms, g_map.nsurfaces,
	       g_map.ntex_loaded, g_map.ntex_missing,
	       g_map.nglow_loaded, g_map.nglow_missing);
	return 1;
}

static void
build_report(char *b, size_t n)
{
	bs_map_desc_t *d = &g_maps[g_map_idx % g_nmaps];
	unsigned errs[5];
	unsigned dma_op, dma_tr, dma_pt;
	int f = g_cap.frames ? (int)g_cap.frames : 1;
	double s = (double)f;

	lab_pvr_get_errors(errs);
	lab_pvr_dma_buf_kb(&dma_op, &dma_tr, &dma_pt);
	snprintf(b, n,
		"BSPLAB 1\n"
		"map=%s\n"
		"bundle=%s\n"
		"view=%.3f %.3f %.3f yaw=%.3f pitch=%.3f\n"
		"suite=%d/%d case=%s\n"
		"flags=base:%d tex:%d near:%d cache:%d clean:%d dma:%d lm:%d glow:%d sky:%d\n"
		"load_ms=%lu surfaces=%d leaves=%d nodes=%d images=%d\n"
		"map_verts raw=%d clean=%d\n"
		"lm_atlases=%d lm_lit=%d lm_ms=%lu lm_vram_rgb=%lu lm_vram_int=%lu\n"
		"vram_used=%zu vram_peak=%zu\n"
		"tex_loaded=%d tex_missing=%d glow_loaded=%d glow_missing=%d sky_ok=%d\n"
		"tex_fmt raw=%d vq=%d smallvq=%d align=2048\n"
		"pvr_err strip=%u input=%u ovf=%u opb=%u isp=%u\n"
		"dma_bufs_kb op=%u tr=%u pt=%u dma_overflow=%d\n"
		"capture_frames=%lu\n"
		"frame_us avg=%.1f min=%llu max=%llu\n"
		"render_us avg=%.1f min=%llu max=%llu\n"
		"cpu_prep_us avg=%.1f min=%llu max=%llu\n"
		"cpu_base_us avg=%.1f min=%llu max=%llu\n"
		"cpu_lm_us avg=%.1f min=%llu max=%llu\n"
		"cpu_glow_us avg=%.1f min=%llu max=%llu\n"
		"cpu_hud_us avg=%.1f min=%llu max=%llu\n"
		"pvr_reg_us avg=%.1f min=%llu max=%llu\n"
		"pvr_buf_us avg=%.1f min=%llu max=%llu\n"
		"pvr_rnd_us avg=%.1f min=%llu max=%llu\n"
		"pvr_frame_us avg=%.1f min=%llu max=%llu\n"
		"vtx_bytes avg=%.1f min=%llu max=%llu\n"
		"surfaces avg=%.1f min=%llu max=%llu\n"
		"polys avg=%.1f min=%llu max=%llu\n"
		"verts avg=%.1f min=%llu max=%llu\n"
		"strip_fast avg=%.1f min=%llu max=%llu\n"
		"strip_fan avg=%.1f min=%llu max=%llu\n"
		"clip avg=%.1f min=%llu max=%llu\n"
		"glow_surfs avg=%.1f min=%llu max=%llu\n"
		"lm_surfs avg=%.1f min=%llu max=%llu\n"
		"last_stats surfaces=%d drawn=%d polys=%d verts=%d fast=%d fan=%d clip=%d drops=%d binds=%d hdr=%d lm=%d lmpolys=%d basepolys=%d glowpolys=%d cached=%d\n",
		d->name, g_pak.path,
		g_view[0], g_view[1], g_view[2], g_view[3], g_view[4],
		g_auto_active ? g_auto_idx + 1 : 0,
		g_auto_active ? AUTO_CASE_COUNT : 0,
		g_auto_active ? g_auto_cases[g_auto_idx].name : "manual",
		(g_flags & BS_F_BASE) != 0, (g_flags & BS_F_TEXTURES) != 0,
		(g_flags & BS_F_NEAREST) != 0,
		(g_flags & BS_F_CACHE) != 0,
		(g_flags & BS_F_CLEAN) != 0,
		(g_flags & BS_F_DMA) != 0,
		g_lm_mode, g_glow_mode, (g_flags & BS_F_SKY) != 0,
		(unsigned long)g_map.load_ms, g_map.nsurfaces, g_map.nleaves,
		g_map.nnodes, g_map.nimages,
		g_map.npolyverts, g_map.ncleanverts,
		g_map.n_lm_atlas, g_map.lm_lit_surfaces,
		(unsigned long)g_map.lm_ms, (unsigned long)g_map.lm_vram_rgb,
		(unsigned long)g_map.lm_vram_int,
		lab_pvr_vram_used(), lab_pvr_vram_peak(),
		g_map.ntex_loaded,
		g_map.ntex_missing, g_map.nglow_loaded, g_map.nglow_missing,
		g_map.sky_ok,
		g_map.nimg_raw, g_map.nimg_vq, g_map.nimg_smallvq,
		errs[0], errs[1], errs[2], errs[3], errs[4],
		dma_op, dma_tr, dma_pt, g_cap_dma_overflow,
		(unsigned long)g_cap.frames,
		(double)g_cap.sum_frame / s, (unsigned long long)g_cap.min_frame,
		(unsigned long long)g_cap.max_frame,
		(double)g_cap.sum_render / s, (unsigned long long)g_cap.min_render,
		(unsigned long long)g_cap.max_render,
		(double)g_cap.sum_prep / s, (unsigned long long)g_cap.min_prep,
		(unsigned long long)g_cap.max_prep,
		(double)g_cap.sum_base / s, (unsigned long long)g_cap.min_base,
		(unsigned long long)g_cap.max_base,
		(double)g_cap.sum_lm / s, (unsigned long long)g_cap.min_lm,
		(unsigned long long)g_cap.max_lm,
		(double)g_cap.sum_glowcpu / s, (unsigned long long)g_cap.min_glowcpu,
		(unsigned long long)g_cap.max_glowcpu,
		(double)g_cap.sum_hud / s, (unsigned long long)g_cap.min_hud,
		(unsigned long long)g_cap.max_hud,
		(double)g_cap.sum_reg / s, (unsigned long long)g_cap.min_reg,
		(unsigned long long)g_cap.max_reg,
		(double)g_cap.sum_buf / s, (unsigned long long)g_cap.min_buf,
		(unsigned long long)g_cap.max_buf,
		(double)g_cap.sum_rnd / s, (unsigned long long)g_cap.min_rnd,
		(unsigned long long)g_cap.max_rnd,
		(double)g_cap.sum_pframe / s, (unsigned long long)g_cap.min_pframe,
		(unsigned long long)g_cap.max_pframe,
		(double)g_cap.sum_vtx / s, (unsigned long long)g_cap.min_vtx,
		(unsigned long long)g_cap.max_vtx,
		(double)g_cap.sum_surf / s, (unsigned long long)g_cap.min_surf,
		(unsigned long long)g_cap.max_surf,
		(double)g_cap.sum_polys / s, (unsigned long long)g_cap.min_polys,
		(unsigned long long)g_cap.max_polys,
		(double)g_cap.sum_verts / s, (unsigned long long)g_cap.min_verts,
		(unsigned long long)g_cap.max_verts,
		(double)g_cap.sum_stripf / s, (unsigned long long)g_cap.min_stripf,
		(unsigned long long)g_cap.max_stripf,
		(double)g_cap.sum_stripfan / s, (unsigned long long)g_cap.min_stripfan,
		(unsigned long long)g_cap.max_stripfan,
		(double)g_cap.sum_clip / s, (unsigned long long)g_cap.min_clip,
		(unsigned long long)g_cap.max_clip,
		(double)g_cap.sum_glow / s, (unsigned long long)g_cap.min_glow,
		(unsigned long long)g_cap.max_glow,
		(double)g_cap.sum_lmsurf / s, (unsigned long long)g_cap.min_lmsurf,
		(unsigned long long)g_cap.max_lmsurf,
		g_stats.visible_surfaces, g_stats.drawn_surfaces, g_stats.polys,
		g_stats.verts_emitted, g_stats.strip_fast, g_stats.strip_fan,
		g_stats.near_clip, g_stats.clips_dropped, g_stats.binds,
		g_stats.header_compiles, g_stats.lm_surfaces, g_stats.lm_polys,
		g_stats.base_polys, g_stats.glow_polys, g_stats.cached_surfaces);
}

static void
cap_update(uint64_t frame_us, uint64_t render_us)
{
	uint64_t reg = 0, buf = 0, rnd = 0, pfr = 0, vtx = 0;
	int first;

	if (g_cap_warmup_left > 0) {
		g_cap_warmup_left--;
		return;
	}
	if (g_last_pvr_ok) {
		reg = g_last_pvr.reg_last_time / 1000ULL;
		buf = g_last_pvr.buf_last_time / 1000ULL;
		rnd = g_last_pvr.rnd_last_time / 1000ULL;
		pfr = g_last_pvr.frame_last_time / 1000ULL;
		vtx = g_last_pvr.vtx_buffer_used;
	}
	first = (g_cap.frames == 0);
	minmax_add(frame_us, &g_cap.sum_frame, &g_cap.min_frame,
		   &g_cap.max_frame, first);
	minmax_add(render_us, &g_cap.sum_render, &g_cap.min_render,
		   &g_cap.max_render, first);
	minmax_add(reg, &g_cap.sum_reg, &g_cap.min_reg, &g_cap.max_reg, first);
	minmax_add(buf, &g_cap.sum_buf, &g_cap.min_buf, &g_cap.max_buf, first);
	minmax_add(rnd, &g_cap.sum_rnd, &g_cap.min_rnd, &g_cap.max_rnd, first);
	minmax_add(pfr, &g_cap.sum_pframe, &g_cap.min_pframe,
		   &g_cap.max_pframe, first);
	minmax_add(vtx, &g_cap.sum_vtx, &g_cap.min_vtx, &g_cap.max_vtx, first);
	minmax_add((uint64_t)g_stats.visible_surfaces, &g_cap.sum_surf,
		   &g_cap.min_surf, &g_cap.max_surf, first);
	minmax_add((uint64_t)g_stats.polys, &g_cap.sum_polys,
		   &g_cap.min_polys, &g_cap.max_polys, first);
	minmax_add((uint64_t)g_stats.verts_emitted, &g_cap.sum_verts,
		   &g_cap.min_verts, &g_cap.max_verts, first);
	minmax_add((uint64_t)g_stats.strip_fast, &g_cap.sum_stripf,
		   &g_cap.min_stripf, &g_cap.max_stripf, first);
	minmax_add((uint64_t)g_stats.strip_fan, &g_cap.sum_stripfan,
		   &g_cap.min_stripfan, &g_cap.max_stripfan, first);
	minmax_add((uint64_t)g_stats.near_clip, &g_cap.sum_clip,
		   &g_cap.min_clip, &g_cap.max_clip, first);
	minmax_add((uint64_t)g_stats.glow_surfaces, &g_cap.sum_glow,
		   &g_cap.min_glow, &g_cap.max_glow, first);
	minmax_add((uint64_t)g_stats.lm_surfaces, &g_cap.sum_lmsurf,
		   &g_cap.min_lmsurf, &g_cap.max_lmsurf, first);
	minmax_add((uint64_t)g_stats.cpu_prep_us, &g_cap.sum_prep,
		   &g_cap.min_prep, &g_cap.max_prep, first);
	minmax_add((uint64_t)g_stats.cpu_base_us, &g_cap.sum_base,
		   &g_cap.min_base, &g_cap.max_base, first);
	minmax_add((uint64_t)g_stats.cpu_lm_us, &g_cap.sum_lm,
		   &g_cap.min_lm, &g_cap.max_lm, first);
	minmax_add((uint64_t)g_stats.cpu_glow_us, &g_cap.sum_glowcpu,
		   &g_cap.min_glowcpu, &g_cap.max_glowcpu, first);
	minmax_add((uint64_t)g_stats.cpu_hud_us, &g_cap.sum_hud,
		   &g_cap.min_hud, &g_cap.max_hud, first);
	g_cap.frames++;
	if (g_cap.frames >= CAP_FRAMES) {
		char report[4096], path[80];
		int r;
		build_report(report, sizeof(report));
		r = lab_bundle_save_report(BS_REPORT_PREFIX, report, path, sizeof(path));
		if (r == 1)
			snprintf(g_report_msg, sizeof(g_report_msg),
				 "saved %s", path);
		else if (r == 0)
			snprintf(g_report_msg, sizeof(g_report_msg),
				 "SD not mounted");
		else
			snprintf(g_report_msg, sizeof(g_report_msg),
				 "report save failed (%d)", r);
		g_cap_active = 0;
	}
}

static int
hud_build(char lines[][64], int maxlines, const uint64_t *regp,
	  const uint64_t *rndp, const uint64_t *frp, const uint64_t *vtxp)
{
	static const char *oname[NOPTS] = { "tex", "near", "cac", "cln", "lm", "gl", "cap", "rst", "dma" };
	static const char *lmnames[BS_LM_MODES] = { "off", "pix", "vtx", "s16", "s88" };
	static const char *glnames[BS_GLOW_MODES] = { "off", "add", "vtx" };
	bs_map_desc_t *d = &g_maps[g_map_idx % g_nmaps];
	const char *capstate;
	const char *val;
	int n = 0, o;

	if (n < maxlines)
		snprintf(lines[n++], 64, "BSPLAB %s  (map %d/%d)",
			 d->name, g_map_idx + 1, g_nmaps);
	if (n < maxlines)
		snprintf(lines[n++], 64, "pos %.0f %.0f %.0f yaw %.0f pitch %.0f",
			 g_view[0], g_view[1], g_view[2], g_view[3], g_view[4]);
	if (n < maxlines)
		snprintf(lines[n++], 64, "tex:%d%s near:%d cln:%d lm:%s gl:%s dma:%d sky:%d",
			 (g_flags & BS_F_TEXTURES) != 0,
			 (g_flags & BS_F_TEXTURES) ? "" : " heat",
			 (g_flags & BS_F_NEAREST) != 0,
			 (g_flags & BS_F_CLEAN) != 0,
			 lmnames[g_lm_mode % BS_LM_MODES],
			 glnames[g_glow_mode % BS_GLOW_MODES],
			 (g_flags & BS_F_DMA) != 0,
			 (g_flags & BS_F_SKY) != 0);
	if (n < maxlines)
		snprintf(lines[n++], 64, "surf %d polys %d verts %d",
			 g_stats.drawn_surfaces, g_stats.polys,
			 g_stats.verts_emitted);
	if (n < maxlines)
		snprintf(lines[n++], 64, "fast %d fan %d clip %d drop %d",
			 g_stats.strip_fast, g_stats.strip_fan,
			 g_stats.near_clip, g_stats.clips_dropped);
	if (n < maxlines)
		snprintf(lines[n++], 64, "glow %d lm %d tex %d/%d",
			 g_stats.glow_surfaces, g_stats.lm_surfaces,
			 g_map.ntex_loaded, g_map.ntex_missing);
	if (n < maxlines)
		snprintf(lines[n++], 64, "reg %.1f rnd %.1f frame %.1f ms",
			 (double)*regp / 1000000.0, (double)*rndp / 1000000.0,
			 (double)*frp / 1000000.0);
	if (n < maxlines)
		snprintf(lines[n++], 64, "cpu frame %.2f render %.2f ms vtx %llu KB",
			 (double)g_last_frame_us / 1000.0,
			 (double)g_last_render_us / 1000.0,
			 (unsigned long long)(*vtxp / 1024));
	if (n < maxlines)
		snprintf(lines[n++], 64, "load %lu ms lm %lu ms atl %d",
			 (unsigned long)g_map.load_ms,
			 (unsigned long)g_map.lm_ms, g_map.n_lm_atlas);
	if (n < maxlines)
		snprintf(lines[n++], 64, "cpu p%.1f b%.1f l%.1f g%.1f ms",
			 (double)g_stats.cpu_prep_us / 1000.0,
			 (double)g_stats.cpu_base_us / 1000.0,
			 (double)g_stats.cpu_lm_us / 1000.0,
			 (double)g_stats.cpu_glow_us / 1000.0);
	capstate = g_cap_active ? (g_cap_warmup_left ? "warm" : "run") :
		   (g_cap.frames >= CAP_FRAMES ? "done" : "idle");
	if (n < maxlines)
		snprintf(lines[n++], 64, "cap %s %lu/%d %.24s",
			 capstate, (unsigned long)g_cap.frames, CAP_FRAMES,
			 g_report_msg);
	if (g_auto_active && n < maxlines)
		snprintf(lines[n++], 64, "auto %d/%d %s (START stop)",
			 g_auto_idx + 1, AUTO_CASE_COUNT,
			 g_auto_cases[g_auto_idx].name);
	if (!(g_flags & BS_F_TEXTURES) && n < maxlines)
		snprintf(lines[n++], 64, "fill %.1fx max %lu px tile %d/%d",
			 (double)g_stats.heat_total_px / (640.0 * 480.0),
			 (unsigned long)g_stats.heat_max_px,
			 g_stats.tile_max, g_stats.tile_active);

	for (o = 0; o < NOPTS && n < maxlines; o++) {
		if (o == OPT_TEX)
			val = (g_flags & BS_F_TEXTURES) ? "1" : "0";
		else if (o == OPT_NEAR)
			val = (g_flags & BS_F_NEAREST) ? "1" : "0";
		else if (o == OPT_CACHE)
			val = (g_flags & BS_F_CACHE) ? "1" : "0";
		else if (o == OPT_CLEAN)
			val = (g_flags & BS_F_CLEAN) ? "1" : "0";
		else if (o == OPT_DMA)
			val = (g_flags & BS_F_DMA) ? "1" : "0";
		else if (o == OPT_LM)
			val = lmnames[g_lm_mode % BS_LM_MODES];
		else if (o == OPT_GLOW)
			val = glnames[g_glow_mode % BS_GLOW_MODES];
		else if (o == OPT_CAP)
			val = capstate;
		else
			val = NULL;
		if (o == OPT_RST)
			snprintf(lines[n++], 64, "%s%s",
				 o == g_opt_sel ? "> " : "  ", oname[o]);
		else
			snprintf(lines[n++], 64, "%s%s:%s",
				 o == g_opt_sel ? "> " : "  ", oname[o], val);
	}
	if (n < maxlines)
		snprintf(lines[n++], 64,
			 "dpad U/D opt L/R off/on START suite LR map");
	if (n < maxlines)
		snprintf(lines[n++], 64, "Y fwd A back X left B right");
	return n;
}

static void
lab_fpu_setup(void)
{
	unsigned int fpscr = __builtin_sh_get_fpscr();
	fpscr |= (1U << 18);
	fpscr &= ~(1U << 19);
	fpscr &= ~(1U << 20);
	fpscr &= ~0x0001FC7CU;
	__builtin_sh_set_fpscr(fpscr);
}

static void
move_view(float dt, uint32_t buttons)
{
	const float d2r = 3.14159265358979323846f / 180.0f;
	float sy = sinf(g_view[3] * d2r), cy = cosf(g_view[3] * d2r);
	float sp = sinf(g_view[4] * d2r), cp = cosf(g_view[4] * d2r);
	float fwd[3] = { cp * cy, cp * sy, -sp };
	float right[3] = { sy, -cy, 0.0f };
	float speed = 320.0f * dt;
	int i;

	if (buttons & CONT_Y)
		for (i = 0; i < 3; i++) g_view[i] += fwd[i] * speed;
	if (buttons & CONT_A)
		for (i = 0; i < 3; i++) g_view[i] -= fwd[i] * speed;
	if (buttons & CONT_B)
		for (i = 0; i < 3; i++) g_view[i] += right[i] * speed;
	if (buttons & CONT_X)
		for (i = 0; i < 3; i++) g_view[i] -= right[i] * speed;
}

static void
lab_loop(void)
{
	cont_state_t *pad;
	maple_device_t *dev;
	uint32_t prev_buttons = 0;
	int prev_ltrig = 0, prev_rtrig = 0;
	uint64_t prev_time = lab_now_us();
	uint64_t disp_reg = 0, disp_rnd = 0, disp_pfr = 0, disp_vtx = 0;

	dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
	while (!g_exit_requested) {
		uint64_t now = lab_now_us();
		uint64_t t0, t1;
		float dt = (float)(now - prev_time) / 1000000.0f;
		uint32_t buttons = 0;
		int ltrig = 0, rtrig = 0;
		int16_t joyx = 0, joyy = 0;
		char hud[32][64];
		const char *hud_ptrs[32];
		int nhud;
		int hi;
		int left, right;

		if (dt > 0.1f) dt = 0.1f;
		prev_time = now;
		if (!dev)
			dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
		pad = dev ? (cont_state_t *)maple_dev_status(dev) : NULL;
		if (pad) {
			buttons = pad->buttons;
			ltrig = pad->ltrig;
			rtrig = pad->rtrig;
			joyx = pad->joyx;
			joyy = pad->joyy;
		}
		if ((buttons & CONT_START) && ltrig > 180 && rtrig > 180) {
			g_exit_requested = 1;
			break;
		}
		if (edge(buttons, &prev_buttons, CONT_START)) {
			if (g_auto_active)
				auto_restore(0);
			else
				auto_start();
		}
		if (!g_auto_active) {
			if (ltrig > 128 && prev_ltrig <= 128) {
				g_map_idx = (g_map_idx +
					(g_nmaps ? g_nmaps : 1) - 1) %
					(g_nmaps ? g_nmaps : 1);
				load_current_map();
			}
			if (rtrig > 128 && prev_rtrig <= 128) {
				g_map_idx = (g_map_idx + 1) %
					(g_nmaps ? g_nmaps : 1);
				load_current_map();
			}
			if (edge(buttons, &prev_buttons, CONT_DPAD_UP))
				g_opt_sel = (g_opt_sel + NOPTS - 1) % NOPTS;
			if (edge(buttons, &prev_buttons, CONT_DPAD_DOWN))
				g_opt_sel = (g_opt_sel + 1) % NOPTS;
			left = edge(buttons, &prev_buttons, CONT_DPAD_LEFT);
			right = edge(buttons, &prev_buttons, CONT_DPAD_RIGHT);
			if (left || right) {
				switch (g_opt_sel) {
				case OPT_TEX:
					if (right) g_flags |= BS_F_TEXTURES;
					else g_flags &= ~BS_F_TEXTURES;
					cap_clear();
					break;
				case OPT_NEAR:
					if (right) g_flags |= BS_F_NEAREST;
					else g_flags &= ~BS_F_NEAREST;
					cap_clear();
					break;
				case OPT_CACHE:
					if (right) g_flags |= BS_F_CACHE;
					else g_flags &= ~BS_F_CACHE;
					cap_clear();
					break;
				case OPT_CLEAN:
					if (right) g_flags |= BS_F_CLEAN;
					else g_flags &= ~BS_F_CLEAN;
					cap_clear();
					break;
				case OPT_LM:
					if (right)
						g_lm_mode =
							(g_lm_mode + 1) %
							BS_LM_MODES;
					else
						g_lm_mode =
							(g_lm_mode +
							 BS_LM_MODES - 1) %
							BS_LM_MODES;
					cap_clear();
					break;
				case OPT_GLOW:
					if (right)
						g_glow_mode =
							(g_glow_mode + 1) %
							BS_GLOW_MODES;
					else
						g_glow_mode =
							(g_glow_mode +
							 BS_GLOW_MODES - 1) %
							BS_GLOW_MODES;
					cap_clear();
					break;
				case OPT_CAP:
					if (right) {
						if (!g_cap_active) {
							cap_clear();
							g_cap_active = 1;
							g_cap_warmup_left =
								CAP_WARMUP;
						}
					} else {
						cap_clear();
					}
					break;
				case OPT_RST:
					if (g_nmaps)
						memcpy(g_view,
						       g_maps[g_map_idx %
							      g_nmaps].view,
						       sizeof(g_view));
					cap_clear();
					break;
				case OPT_DMA:
					if (right) g_flags |= BS_F_DMA;
					else g_flags &= ~BS_F_DMA;
					cap_clear();
					break;
				}
			}
			if (joyx > 20 || joyx < -20)
				g_view[3] -= (float)joyx / 128.0f *
					     120.0f * dt;
			if (joyy > 20 || joyy < -20) {
				g_view[4] += (float)joyy / 128.0f *
					     70.0f * dt;
				if (g_view[4] > 89.0f)
					g_view[4] = 89.0f;
				if (g_view[4] < -89.0f)
					g_view[4] = -89.0f;
			}
			if (buttons & (CONT_A | CONT_B | CONT_X | CONT_Y))
				move_view(dt, buttons);
		}
		prev_ltrig = ltrig;
		prev_rtrig = rtrig;
		prev_buttons = buttons;
		g_time += dt;

		nhud = hud_build(hud, 32, &disp_reg, &disp_rnd,
				  &disp_pfr, &disp_vtx);
		for (hi = 0; hi < nhud; hi++)
			hud_ptrs[hi] = hud[hi];
		t0 = lab_now_us();
		if (g_map_ok) {
			lab_pvr_render_map(&g_map, g_view, g_flags,
					   g_lm_mode, g_glow_mode, g_time,
					   hud_ptrs, nhud, &g_stats);
		} else {
			thd_pass();
			continue;
		}
		t1 = lab_now_us();
		g_last_frame_us = t1 - t0;
		g_last_render_us = g_last_frame_us;
		if (pvr_get_stats(&g_last_pvr) == 0) {
			g_last_pvr_ok = 1;
			disp_reg = g_last_pvr.reg_last_time;
			disp_rnd = g_last_pvr.rnd_last_time;
			disp_pfr = g_last_pvr.frame_last_time;
			disp_vtx = g_last_pvr.vtx_buffer_used;
		}
		if (g_cap_active && (g_flags & BS_F_DMA) &&
		    lab_pvr_dma_overflow())
			g_cap_dma_overflow = 1;
		if (g_cap_active)
			cap_update(g_last_frame_us, g_last_render_us);
		auto_advance();
		/* Yield */
		thd_pass();
	}
	lab_pvr_shutdown();
}

static unsigned char g_render_stack[64 * 1024] __attribute__((aligned(32)));

static void *
lab_thread_main(void *arg)
{
	(void)arg;
	lab_fpu_setup();
	lab_loop();
	return NULL;
}

int
main(int argc, char **argv)
{
	kthread_attr_t attr;
	kthread_t *th;
	const char *path;
	char *manifest;

	if (argc > 1)
		lab_bundle_set_override_path(argv[1]);
	if (lab_pvr_init() < 0)
		return -1;
	path = lab_bundle_find_path();
	if (!path) {
		printf("bsplab: %s not found (tried /sd/quake2, /sd, /pc, /cd)\n",
		       BS_PAK_NAME);
		lab_pvr_shutdown();
		return -1;
	}
	if (lab_pak_open(&g_pak, path) != 0) {
		printf("bsplab: cannot open bundle %s\n", path);
		lab_pvr_shutdown();
		return -1;
	}
	manifest = lab_pak_load_text(&g_pak, "manifest.txt");
	if (!manifest || parse_manifest(manifest) <= 0) {
		printf("bsplab: bad or missing manifest.txt in %s\n", path);
		if (manifest)
			free(manifest);
		lab_pak_close(&g_pak);
		lab_pvr_shutdown();
		return -1;
	}
	free(manifest);
	printf("bsplab: bundle %s, %d map(s)\n", path, g_nmaps);
	if (!lab_pvr_load_font(&g_pak))
		printf("bsplab: no HUD font (pics/conchars.pvr)\n");
	(void)load_current_map();
	memset(&g_lm, 0, sizeof(g_lm));
	g_lm.epsilon = 0.3f;
	memset(&attr, 0, sizeof(attr));
	attr.create_detached = 0;
	attr.stack_size = sizeof(g_render_stack);
	attr.stack_ptr = g_render_stack;
	attr.prio = PRIO_DEFAULT;
	attr.label = "bsplab";
	th = thd_create_ex(&attr, lab_thread_main, NULL);
	if (!th)
		return -1;
	thd_join(th, NULL);
	lab_map_free(&g_map);
	lab_pak_close(&g_pak);
	return 0;
}
