/*
 * Makroncast - pvr_context.c
 *
 * Poly-context cache: the PVR wants a compiled poly header (pvr_poly_compile)
 * whenever render state changes -- list, blend mode, texture, filter, tex-env.
 * Recompiling/re-submitting a header per surface would stall the DR stream, so
 * the render modules set GL-style state and this module compiles + submits a
 * header lazily right before the next vertex batch via PVR_FlushState.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

static int st_blendsrc = PVR_GL_ONE;      /* overwritten before first flush */
static int st_blenddst = PVR_GL_ZERO;
static int st_texenv = 0;        /* PVR_GL_MODULATE once set */
static int st_wrap = PVR_WRAP_REPEAT;         /* world tiling */
static int st_filter = PVR_FILTER_BILINEAR;       /* default magnification */
static int st_depthtest = PVR_DEPTH_ON;    /* GEQUAL default */
static int st_depthwrite = -1;     /* -1 = auto (OP writes, TR doesn't) */
static int st_cull = PVR_CULLING_NONE;  /* MD2 HW backface cull; rest stays NONE */
static image_t *st_lasttex;
static void *st_lastvram;     /* VRAM pointer baked into the compiled header */
static uint32_t st_lastfmt;   /* fmt baked into the compiled header */
static int st_lastw, st_lastgh; /* upload dims baked into the header */
static int st_lastlist = PVR_LIST_NONE;
static qboolean st_dirty = true;

static pvr_poly_hdr_t st_hdr;

/* Which header kind currently terminates the TA stream. Poly and sprite
 * headers are both 32-byte packets with their own context/layout, so the
 * cache must force a recompile when the draw path switches kind even if
 * no GL-style state changed. */
enum {
	PVR_HDRK_NONE = 0,
	PVR_HDRK_POLY,
	PVR_HDRK_SPRITE
};
static int st_active_kind = PVR_HDRK_NONE;

/* Separate key for sprite headers: text/2D can alternate between polygon
 * quads and glyph sprites without invalidating each other's cache entry. */
static image_t *st_sptex;
static void *st_spvram;
static uint32_t st_spfmt;
static int st_spw, st_sph;
static int st_splist = PVR_LIST_NONE;

/* GL blend factor -> PVR blend mode (numeric GL constants used to stay free of
 * GLdc headers; values are the standard OpenGL ones). */
static pvr_blend_mode_t PVR_MapBlend(int glfactor)
{
	switch (glfactor) {
	case PVR_GL_ZERO: return PVR_BLEND_ZERO;
	case PVR_GL_ONE: return PVR_BLEND_ONE;
	case PVR_GL_DST_COLOR: return PVR_BLEND_DESTCOLOR;
	case PVR_GL_ONE_MINUS_DST_COLOR: return PVR_BLEND_INVDESTCOLOR;
	case PVR_GL_SRC_ALPHA: return PVR_BLEND_SRCALPHA;
	case PVR_GL_ONE_MINUS_SRC_ALPHA: return PVR_BLEND_INVSRCALPHA;
	case PVR_GL_DST_ALPHA: return PVR_BLEND_DESTALPHA;
	case PVR_GL_ONE_MINUS_DST_ALPHA: return PVR_BLEND_INVDESTALPHA;
	default:     return PVR_BLEND_ONE;
	}
}

void PVR_SetBlend(int src, int dst)
{
	if (src != st_blendsrc || dst != st_blenddst) {
		st_blendsrc = src;
		st_blenddst = dst;
		st_dirty = true;
	}
}

void PVR_SetTexEnv(int env)
{
	if (env != st_texenv) {
		st_texenv = env;
		st_dirty = true;
	}
}

/* Texture UV wrap for the compiled header. World geometry needs REPEAT
 * (Quake UVs run >1 and tile); full-quad draws (flares, lens ghosts)
 * want CLAMP (0..1 must not sample the texture's edge). KOS leaves the
 * default (clamp) otherwise, which tiled UVs wrap to a wrong texel. */
void PVR_SetWrap(int clamp_1_repeat_0)
{
	if (clamp_1_repeat_0 != st_wrap) {
		st_wrap = clamp_1_repeat_0 ? PVR_WRAP_CLAMP : PVR_WRAP_REPEAT;
		st_dirty = true;
	}
}

/* Texture magnification filter for the compiled header. Everything uses
 * BILINEAR except the menu dither stipple, which needs unfiltered point
 * sampling (bilinear would smear the 8x8 checker into gray). Callers that
 * change it must restore the user pref via PVR_ApplyTextureMode
 * afterwards: the state is a global cache. */
void PVR_SetFilter(int linear_1_nearest_0)
{
	int v = linear_1_nearest_0 ? PVR_FILTER_BILINEAR : PVR_FILTER_NEAREST;
	if (v != st_filter) {
		st_filter = v;
		st_dirty = true;
	}
}

/* Shared texture-mode mapping (r_texturemode): no mipmaps on the PVR
 * (everything uploads level-0), so only the magnification part matters:
 * GL_NEAREST* -> point sample, anything else -> bilinear (default). */
void PVR_ApplyTextureMode(void)
{
	const char *v;
	int linear;

	if (!r_texturemode || !r_texturemode->string)
		return;
	v = r_texturemode->string;
	linear = strncmp(v, "GL_NEAREST", sizeof("GL_NEAREST") - 1) != 0;
	PVR_SetFilter(linear);
}

/* Per-poly depth test. The GL flare/lens passes run with the depth test
 * OFF (full quads over walls, occlusion handled by the LOS fade), so
 * they disable it here (PVR_DEPTHCMP_ALWAYS). Every other pass keeps
 * the default GEQUAL. Callers must re-enable when done: the state is
 * a global cache and would otherwise leak into the next pass. */
void PVR_SetDepthTest(int enable_1_disable_0)
{
	int v = enable_1_disable_0 ? PVR_DEPTH_ON : PVR_DEPTH_OFF;
	if (v != st_depthtest) {
		st_depthtest = v;
		st_dirty = true;
	}
}

/* Depth-write override. Auto (-1, default) writes in OP and not in TR.
 * The sky disables it: it renders first at SKY_DIST with 1/w depth, so
 * a written sky plane would fail GEQUAL for EVERYTHING farther away
 * (effective far plane ~= sky distance). Pass -1 to go back to auto.
 * Callers must restore afterwards (a leaked ON makes TR passes write
 * depth, a leaked OFF makes OP stop occluding). */
void PVR_SetDepthWrite(int mode)
{
	int v = (mode < 0) ? -1 : (mode ? PVR_DEPTH_ON : PVR_DEPTH_OFF);
	if (v != st_depthwrite) {
		st_depthwrite = v;
		st_dirty = true;
	}
}

/* HW backface culling. Scoped to alias MD2s (the only pass that sets it):
 * world/brush already cull per-surface in software and every other pass
 * (sprites, beams, particles, water, sky, 2D) needs double-sided quads,
 * so the default stays NONE and callers must restore it afterwards. */
void PVR_SetCulling(int cull)
{
	if (cull != st_cull) {
		st_cull = cull;
		st_dirty = true;
	}
}

/* Reset the header cache. MUST be called at every PVR_BeginFrame: the TA
 * forgets all headers on pvr_scene_begin, so a cache hit carried over from
 * the previous frame would skip the mandatory first header of the new scene
 * and the vertices would be parsed under a stale/wrong header (wrong texture
 * on world geometry is the typical symptom). Also call after any direct
 * pvr_poly_compile submit that bypasses PVR_FlushState (cinematic frames). */
void PVR_ResetState(void)
{
	st_lasttex = NULL;
	st_lastvram = NULL;
	st_lastfmt = 0;
	st_lastw = 0;
	st_lastgh = 0;
	st_lastlist = PVR_LIST_NONE;
	st_wrap = PVR_WRAP_REPEAT;                     /* world tiling default */
	st_filter = PVR_FILTER_BILINEAR;               /* default magnification */
	st_depthtest = PVR_DEPTH_ON;                   /* world expects GEQUAL */
	st_depthwrite = -1;                            /* auto: OP writes, TR doesn't */
	st_cull = PVR_CULLING_NONE;                    /* alias restores it per entity */
	st_sptex = NULL;
	st_spvram = NULL;
	st_spfmt = 0;
	st_spw = 0;
	st_sph = 0;
	st_splist = PVR_LIST_NONE;
	st_active_kind = PVR_HDRK_NONE;
	st_dirty = true;
}

/* Header-dims validator (experiment 1): the TA header USIZE/VSIZE fields
 * only encode POT 8..1024 (see KOS strided_texture: NPOT needs padded POT
 * dims + X32_STRIDE + stride register + scaled UVs, none of which this
 * pipeline sets). A NPOT header does not abort on a stock KOS (asserts
 * compile out) -- it faults the TA silently (STRIP_HALT/INPUT_ERR, unhooked
 * by KOS) and every later wait_ready times out. Validate before compile:
 * fall back to untextured (white, UVs ignored) so the TA stays alive and
 * the serial names the texture instead of hanging. One line per image. */
#define PVR_BAD_MAX 8
static const image_t *pvr_bad_seen[PVR_BAD_MAX];
static int pvr_bad_n;

static qboolean PVR_HeaderDimsOK(image_t *tex)
{
	int i;
	int uw;
	int uh;

	if (!tex || !tex->pvr_vram)
		return false;
	uw = tex->upload_width;
	uh = tex->upload_height;
	if (uw < 8 || uh < 8 || uw > 1024 || uh > 1024 ||
	    (uw & (uw - 1)) || (uh & (uh - 1))) {
		for (i = 0; i < pvr_bad_n; i++) {
			if (pvr_bad_seen[i] == tex)
				return false;
		}
		Com_Printf("PVR: BAD header dims %s %dx%d fmt 0x%x (untextured fallback)\n",
			tex->name, uw, uh, (unsigned)tex->pvr_fmt);
		if (pvr_bad_n < PVR_BAD_MAX)
			pvr_bad_seen[pvr_bad_n++] = tex;
		return false;
	}
	return true;
}

void PVR_FlushState(void)
{
	pvr_poly_cxt_t cxt;
	image_t *tex = pvr_bound_texture;
	int list = pvr_frame_list;
	void *curvram = (tex && tex->pvr_vram) ? tex->pvr_vram : NULL;
	uint32_t wantfmt;
	int wantw, wanth;

	if (list == PVR_LIST_NONE)
		return;                    /* no list open; nothing to submit into */

	/* Invalid textured header would fault the TA (see above): drop to
	 * untextured for this flush. The bind stays so the next flush with
	 * the same texture retries the check (already-logged, silent). */
	if (tex && curvram && !PVR_HeaderDimsOK(tex)) {
		tex = NULL;
		curvram = NULL;
	}
	wantfmt = tex ? tex->pvr_fmt : 0;
	wantw = tex ? tex->upload_width : 0;
	wanth = tex ? tex->upload_height : 0;

	/* NOTE: the VRAM pointer is part of the cache key, not just the image
	 * slot pointer. image_t slots are recycled: if a slot is freed and
	 * reclaimed by another texture, the pointer compares equal but the
	 * compiled header still references the OLD VRAM (particles sampling
	 * the blaster bolt skin is the observed symptom). */
	if (st_active_kind == PVR_HDRK_POLY && !st_dirty &&
	    tex == st_lasttex && list == st_lastlist &&
	    curvram == st_lastvram && wantfmt == st_lastfmt &&
	    wantw == st_lastw && wanth == st_lastgh)
		return;

	if (tex && tex->pvr_vram) {
		pvr_filter_mode_t filt = st_filter ? PVR_FILTER_BILINEAR
						   : PVR_FILTER_NONE;
		pvr_poly_cxt_txr(&cxt, list, (int)tex->pvr_fmt,
				 (int)tex->upload_width, (int)tex->upload_height,
				 (pvr_ptr_t)tex->pvr_vram, filt);
		if (st_texenv == PVR_GL_REPLACE)
			cxt.txr.env = PVR_TXRENV_REPLACE;
		else if (st_texenv == PVR_TEXENV_MODULATEALPHA)
			cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
		else                              /* PVR_GL_MODULATE */
			cxt.txr.env = PVR_TXRENV_MODULATE;
		/* in the opaque list texel/palette alpha is irrelevant; disable it
		 * so index 255 shows its color. */
		cxt.txr.alpha = (list == PVR_LIST_OP_POLY);
		/* UV wrap: world tiles (clamp off), full-quad draws clamp. */
		cxt.txr.uv_clamp = st_wrap ? PVR_UVCLAMP_UV : PVR_UVCLAMP_NONE;
	} else {
		pvr_poly_cxt_col(&cxt, list);
	}

	/* Blending: the OP list never blends (hardware ignores it); PT/TR use ours. */
	if (list != PVR_LIST_OP_POLY) {
		cxt.blend.src = PVR_MapBlend(st_blendsrc);
		cxt.blend.dst = PVR_MapBlend(st_blenddst);
	}

	/* Depth is 1/w (nearer == larger), so compare GEQUAL -- unless the
	 * pass disabled the test (flares/lens: ALWAYS, like GL with the
	 * depth test off). Write depth in the opaque list; translucent
	 * overlays test but don't write. NOTE: depth.write is INVERTED in
	 * KOS -- PVR_DEPTHWRITE_ENABLE == 0. */
	cxt.depth.comparison = st_depthtest ? PVR_DEPTHCMP_GEQUAL : PVR_DEPTHCMP_ALWAYS;
	if (st_depthwrite < 0)
		cxt.depth.write = (list == PVR_LIST_TR_POLY) ? PVR_DEPTHWRITE_DISABLE
							     : PVR_DEPTHWRITE_ENABLE;
	else
		cxt.depth.write = st_depthwrite ? PVR_DEPTHWRITE_ENABLE
						: PVR_DEPTHWRITE_DISABLE;

	/* Backface culling is per-pass state: the alias MD2 pass sets its
	 * sense before flushing (everything else stays double-sided). */
	cxt.gen.culling = st_cull;
	cxt.gen.fog_type = PVR_FOG_DISABLE;
	/* Long world strips: the TA splits each strip into pieces of at most
	 * strip_len triangles, repeating the header + 2 verts per piece in
	 * the vertex buffer with one object-list entry per tile. 6 (max)
	 * minimizes that pressure (KOS's bruces_balls: +7.6% PPS on HW);
	 * KOS default is PVR_STRIP_LEN_2. Validated on Flycast Dec-2026
	 * (J_len6: demo renders clean, no tiling artifacts); if any artifact
	 * ever appears on other scenes, revert to STRIP_LEN_2 (tiny 1-2 tri
	 * headers in pvr_backend/pvr_draw/roq keep the default:
	 * unaffected either way). */
	cxt.gen.strip_len = PVR_STRIP_LEN_6;

	pvr_poly_compile(&st_hdr, &cxt);
	pvr_prim(&st_hdr, sizeof(st_hdr));

	st_lasttex = tex;
	st_lastvram = curvram;
	st_lastfmt = wantfmt;
	st_lastw = wantw;
	st_lastgh = wanth;
	st_lastlist = list;
	st_active_kind = PVR_HDRK_POLY;
	st_dirty = false;
}

/* Compile and submit a sprite header for the current state/texture. Mirrors
 * PVR_FlushState, but emits the 32-byte PVR_CMD_SPRITE global packet used
 * for the 64-byte pvr_sprite_txr_t 2D packets (glyphs). The cache is
 * independent from the polygon cache and st_active_kind handles the
 * poly<->sprite switch so the TA never parses packets under a stale kind. */
void PVR_FlushSpriteState(void)
{
	pvr_sprite_cxt_t cxt;
	image_t *tex = pvr_bound_texture;
	int list = pvr_frame_list;
	void *curvram = (tex && tex->pvr_vram) ? tex->pvr_vram : NULL;
	uint32_t wantfmt;
	int wantw, wanth;

	if (list == PVR_LIST_NONE)
		return;

	if (tex && curvram && !PVR_HeaderDimsOK(tex)) {
		tex = NULL;
		curvram = NULL;
	}
	wantfmt = tex ? tex->pvr_fmt : 0;
	wantw = tex ? tex->upload_width : 0;
	wanth = tex ? tex->upload_height : 0;

	if (st_active_kind == PVR_HDRK_SPRITE && !st_dirty &&
	    tex == st_sptex && curvram == st_spvram &&
	    wantfmt == st_spfmt && wantw == st_spw && wanth == st_sph &&
	    list == st_splist)
		return;

	if (tex && tex->pvr_vram) {
		pvr_filter_mode_t filt = st_filter ? PVR_FILTER_BILINEAR
						   : PVR_FILTER_NONE;
		pvr_sprite_cxt_txr(&cxt, (pvr_list_t)list, (int)tex->pvr_fmt,
				   (int)tex->upload_width, (int)tex->upload_height,
				   (pvr_ptr_t)tex->pvr_vram, filt);
		if (st_texenv == PVR_GL_REPLACE)
			cxt.txr.env = PVR_TXRENV_REPLACE;
		else if (st_texenv == PVR_TEXENV_MODULATEALPHA)
			cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
		else
			cxt.txr.env = PVR_TXRENV_MODULATE;
		cxt.txr.alpha = (list == PVR_LIST_OP_POLY);
		cxt.txr.uv_clamp = st_wrap ? PVR_UVCLAMP_UV : PVR_UVCLAMP_NONE;
	} else {
		pvr_sprite_cxt_col(&cxt, (pvr_list_t)list);
	}

	if (list != PVR_LIST_OP_POLY) {
		cxt.blend.src = PVR_MapBlend(st_blendsrc);
		cxt.blend.dst = PVR_MapBlend(st_blenddst);
	}

	cxt.depth.comparison = st_depthtest ? PVR_DEPTHCMP_GEQUAL
					   : PVR_DEPTHCMP_ALWAYS;
	if (st_depthwrite < 0)
		cxt.depth.write = (list == PVR_LIST_TR_POLY) ?
			PVR_DEPTHWRITE_DISABLE : PVR_DEPTHWRITE_ENABLE;
	else
		cxt.depth.write = st_depthwrite ? PVR_DEPTHWRITE_ENABLE
						: PVR_DEPTHWRITE_DISABLE;

	cxt.gen.culling = st_cull;
	cxt.gen.fog_type = PVR_FOG_DISABLE;

	pvr_sprite_compile(&st_hdr, &cxt);
	pvr_prim(&st_hdr, sizeof(st_hdr));

	st_sptex = tex;
	st_spvram = curvram;
	st_spfmt = wantfmt;
	st_spw = wantw;
	st_sph = wanth;
	st_splist = list;
	st_active_kind = PVR_HDRK_SPRITE;
	st_dirty = false;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */