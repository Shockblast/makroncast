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

static int st_blendsrc = 0;      /* GL_ONE == 1, GL_ZERO == 0 (from GL headers) */
static int st_blenddst = 0;
static int st_texenv = 0;        /* GL_MODULASE == 0x2100 */
static int st_wrap = 0;         /* 0 = REPEAT (world tiling), 1 = CLAMP (full-quad) */
static int st_depthtest = 1;    /* 1 = GEQUAL (default), 0 = ALWAYS (no test) */
static image_t *st_lasttex;
static void *st_lastvram;     /* VRAM pointer baked into the compiled header */
static int st_lastlist = -1;
static qboolean st_dirty = true;

static pvr_poly_hdr_t st_hdr;

/* GL blend factor -> PVR blend mode (numeric GL constants used to stay free of
 * GLdc headers; values are the standard OpenGL ones). */
static pvr_blend_mode_t PVR_MapBlend(int glfactor)
{
	switch (glfactor) {
	case 0x0000: return PVR_BLEND_ZERO;                  /* GL_ZERO */
	case 0x0001: return PVR_BLEND_ONE;                   /* GL_ONE */
	case 0x0306: return PVR_BLEND_DESTCOLOR;             /* GL_DST_COLOR */
	case 0x0307: return PVR_BLEND_INVDESTCOLOR;          /* GL_ONE_MINUS_DST_COLOR */
	case 0x0302: return PVR_BLEND_SRCALPHA;              /* GL_SRC_ALPHA */
	case 0x0303: return PVR_BLEND_INVSRCALPHA;           /* GL_ONE_MINUS_SRC_ALPHA */
	case 0x0304: return PVR_BLEND_DESTALPHA;             /* GL_DST_ALPHA */
	case 0x0305: return PVR_BLEND_INVDESTALPHA;          /* GL_ONE_MINUS_DST_ALPHA */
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
		st_wrap = clamp_1_repeat_0;
		st_dirty = true;
	}
}

/* Per-poly depth test. The GL flare/lens passes run with the depth test
 * OFF (full quads over walls, occlusion handled by the LOS fade), so
 * they disable it here (PVR_DEPTHCMP_ALWAYS). Every other pass keeps
 * the default GEQUAL. Callers must re-enable when done: the state is
 * a global cache and would otherwise leak into the next pass. */
void PVR_SetDepthTest(int enable_1_disable_0)
{
	int v = enable_1_disable_0 ? 1 : 0;
	if (v != st_depthtest) {
		st_depthtest = v;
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
	st_lastlist = -1;
	st_dirty = true;
}

void PVR_FlushState(void)
{
	pvr_poly_cxt_t cxt;
	image_t *tex = pvr_bound_texture;
	int list = pvr_frame_list;
	void *curvram = (tex && tex->pvr_vram) ? tex->pvr_vram : NULL;

	if (list < 0)
		return;                    /* no list open; nothing to submit into */

	/* NOTE: the VRAM pointer is part of the cache key, not just the image
	 * slot pointer. image_t slots are recycled: if a slot is freed and
	 * reclaimed by another texture, the pointer compares equal but the
	 * compiled header still references the OLD VRAM (particles sampling
	 * the blaster bolt skin is the observed symptom). */
	if (!st_dirty && tex == st_lasttex && list == st_lastlist &&
	    curvram == st_lastvram)
		return;

	if (tex && tex->pvr_vram) {
		pvr_filter_mode_t filt = PVR_FILTER_BILINEAR;
		pvr_poly_cxt_txr(&cxt, list, (int)tex->pvr_fmt,
				 (int)tex->upload_width, (int)tex->upload_height,
				 (pvr_ptr_t)tex->pvr_vram, filt);
		if (st_texenv == 0x1E01)          /* GL_REPLACE */
			cxt.txr.env = PVR_TXRENV_REPLACE;
		else if (st_texenv == PVR_TEXENV_MODULATEALPHA)
			cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
		else                              /* GL_MODULATE */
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
	cxt.depth.write = (list == PVR_LIST_TR_POLY) ? PVR_DEPTHWRITE_DISABLE
						     : PVR_DEPTHWRITE_ENABLE;

	/* culling disabled: Quake and PVR winding orders aren't normalized. */
	cxt.gen.culling = PVR_CULLING_NONE;
	cxt.gen.fog_type = PVR_FOG_DISABLE;

	pvr_poly_compile(&st_hdr, &cxt);
	pvr_prim(&st_hdr, sizeof(st_hdr));

	st_lasttex = tex;
	st_lastvram = curvram;
	st_lastlist = list;
	st_dirty = false;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */