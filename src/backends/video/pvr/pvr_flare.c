/*
 * Makroncast - pvr_flare.c
 *
 * Light flares + lens ghosts for the native PVR renderer.
 *
 * The occlusion logic (PVS gate + LOS via SV_Trace), the per-frame fade
 * (r_flarefade, FLARE_FADE_RATE) and the glow/lens textures are shared in
 * refresh/r_flare.c. This module only emits the billboards: the main flare
 * glow as a camera-facing textured quad (vright/vup), additive blend
 * (SRC_ALPHA, ONE) in the TR list, depth test OFF; and the lens ghosts as
 * faint copies of the lens sprite spread along the flare->center axis.
 * Mirrors gl_flare.c R_RenderFlares / R_DrawLensGhosts / R_RenderLensFlares.
 */

#include "pvr_local.h"
#include "../refresh/r_flare.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

/* Lens ghosts: ghost count/positions live in the shared r_lens_ghosts
 * table (refresh/r_flare.h); this file only emits the PVR quads.
 * Same layout as the GL backend. */

/* Hot counter (per-quad callsite): resolved once, counted by id. */
static int mid_flarequads = -1;

static void
PVR_FlareMetricCount(int *id, const char *name, uint64_t n)
{
	if (*id < 0)
		*id = Metrics_CounterId(name);
	Metrics_CountById(*id, n);
}

/* Camera-facing textured quad (vright/vup) into the TR list, additive.
 * tex = image with sl/tl/sh/th; argb = per-vertex color (fade + tint).
 * List/blend/texenv/wrap are pass-level state (identical for every quad
 * in the pass, set once by the caller); only the texture bind varies
 * per quad and stays here. */
static void PVR_FlareQuad(const vec3_t origin, float size,
			  image_t *tex, uint32_t argb)
{
	vec3_t right, up;
	vec3_t p[4];
	shz_vec4_t clip[4];
	static const int tris[2][3] = { {0, 1, 2}, {0, 2, 3} };
	int tri;

	if (!tex || !tex->pvr_vram || size <= 0.0f)
		return;

	VectorScale(vright, size, right);
	VectorScale(vup, size, up);

	/* BL, BR, TR, TL */
	VectorSubtract(origin, right, p[0]), VectorSubtract(p[0], up, p[0]);
	VectorAdd(origin, right, p[1]), VectorSubtract(p[1], up, p[1]);
	VectorAdd(origin, right, p[2]), VectorAdd(p[2], up, p[2]);
	VectorSubtract(origin, right, p[3]), VectorAdd(p[3], up, p[3]);

	/* Quad as 2 triangles through the shared clipper: a flare crossing
	 * the near plane is clipped, never abandoned mid-strip (an
	 * unterminated strip desyncs the TA stream). */
	for (tri = 0; tri < 4; tri++) {
		shz_vec4_t in = shz_vec4_init(p[tri][0], p[tri][1], p[tri][2], 1.0f);
		clip[tri] = shz_xmtrx_transform_vec4(in);
	}

	/* TA strip discipline: a quad fully behind the near plane drops both
	 * tris in the clipper, leaving a header with zero verts (permanent
	 * wedge, no IRQ). All four corners behind is exactly the full-drop
	 * case, so skip before bind/flush. */
	for (tri = 0; tri < 4; tri++)
		if (clip[tri].w >= clip[tri].z + PVR_NEAR_CLIP_EPSILON)
			break;
	if (tri == 4)
		return;

	PVR_FlareMetricCount(&mid_flarequads, "R_FlareQuads", 1);

	PVR_BindTexture(tex);
	PVR_FlushState();

	for (tri = 0; tri < 2; tri++) {
		int a = tris[tri][0], b = tris[tri][1], c = tris[tri][2];
		float ua = (a == 0 || a == 3) ? tex->sl : tex->sh;
		float va = (a == 0 || a == 1) ? tex->tl : tex->th;
		float ub = (b == 0 || b == 3) ? tex->sl : tex->sh;
		float vb = (b == 0 || b == 1) ? tex->tl : tex->th;
		float uc = (c == 0 || c == 3) ? tex->sl : tex->sh;
		float vc = (c == 0 || c == 1) ? tex->tl : tex->th;
		PVR_ClipAndSubmitTriangle(clip[a], clip[b], clip[c],
					  ua, va, ub, vb, uc, vc,
					  argb, argb, argb);
	}
}

/* One lens ghost at flare_ndc*factor, unprojected to the flare depth plane. */
static void PVR_DrawLensGhost(const vec3_t origin, float dist, float size,
		float fade, const byte *color, image_t *tex, int k)
{
	vec3_t gp;
	float gsize, alpha;
	float factor;

	if (k < 0 || k >= R_LENS_MAX_GHOSTS)
		return;

	factor = r_lens_ghosts[k].factor;
	if (!R_ComputeLensGhostPos(origin, factor, gp))
		return;

	R_LensGhostParams(k, size, fade, dist, &gsize, &alpha);

	{
		float intens = R_LensIntensity();
		uint32_t a8 = (uint32_t)(alpha * PVR_CHANNEL_MAXF); if (a8 > PVR_CHANNEL_MAX) a8 = PVR_CHANNEL_MAX;
		uint32_t r = (uint32_t)((color[0] / PVR_CHANNEL_MAXF) * intens * PVR_CHANNEL_MAXF); if (r > PVR_CHANNEL_MAX) r = PVR_CHANNEL_MAX;
		uint32_t g = (uint32_t)((color[1] / PVR_CHANNEL_MAXF) * intens * PVR_CHANNEL_MAXF); if (g > PVR_CHANNEL_MAX) g = PVR_CHANNEL_MAX;
		uint32_t b = (uint32_t)((color[2] / PVR_CHANNEL_MAXF) * intens * PVR_CHANNEL_MAXF); if (b > PVR_CHANNEL_MAX) b = PVR_CHANNEL_MAX;
		uint32_t argb = PVR_PackARGB(a8, r, g, b);
		PVR_FlareQuad(gp, gsize, tex, argb);
	}
}

/* Flare depth bias: submitted z = 1/w + bias. 1/w tops out at 1/near
 * (0.25) and the gun lifts to ~0.35, so 1.0f wins every GEQUAL test:
 * the quad draws over walls, water, monsters and the gun itself,
 * exactly like the GL pass (drawn last, no depth test). The TA sorts
 * these polys last inside TR (nearest), so translucent water and
 * particles also blend under them. Reset after each loop: like all
 * PVR global state, it must never leak into the next pass. */

/*
 * PVR_RenderFlares -- main additive glow billboards. Whole quads float
 * over walls, water, monsters and the gun (bias + no depth test;
 * occlusion via the PVS+LOS fade, never clipping). Gun coverage is
 * deliberately NOT attempted: the PVR renders all OP before any TR,
 * so no draw order can put the opaque gun over a translucent glow,
 * and the depth test cannot tell the gun apart from a wall. Accepted
 * tradeoff (same as monsters-through). Writes stay off so later
 * passes see undisturbed depth.
 */
void PVR_RenderFlares(void)
{
	int i;

	if (!r_flare || !r_flare->value)
		return;
	if (PVR_TAHot())
		return;
	if (r_numflares <= 0 || !r_flares)
		return;
	if (!r_worldmodel)
		return;

	R_LoadFlareTextures();

	/* World-space billboards need the world MVP in XMTRX, regardless of
	 * what the previous pass left behind. Rebuild it instead of
	 * restoring the save: cheapest way to be independent of caller
	 * state (the gun base lives in its own slot since the weapon
	 * refactor, but a rebuild is still the most robust choice here).
	 * Also drop any weapon depth bias. */
	PVR_SetupGLMatrices(0);

	/* Winning depth bias (see PVR_FLARE_DEPTH_BIAS): submitted z lands
	 * above every legit surface, so the quad passes GEQUAL against
	 * walls, water, monsters and the gun -- the bias does the job
	 * even if the TA ever ignored the ALWAYS comparison. */
	pvr_depth_bias = PVR_FLARE_DEPTH_BIAS;

	/* GL parity: depth test off, so whole quads render over walls,
	 * water and monsters (occlusion comes from the fade, not from
	 * clipping). Both re-enabled after the loop: the state is a
	 * global cache and must never leak into the next pass. */
	PVR_SetDepthTest(PVR_DEPTH_OFF);

	/* Pass-level state, identical for every quad below (texturing only
	 * varies per flare variant, bound per quad in PVR_FlareQuad). */
	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE);      /* additive */
	PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA); /* texel * vertex, ALPHA TOO:
					    * plain MODULATE takes alpha from
					    * the texture only and drops the
					    * vertex fade (binary pop). */
	PVR_SetWrap(PVR_WRAP_CLAMP);                    /* full-quad 0..1 must not tile */

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		vec3_t origin, v;
		float dist, size, fade, intens, target;
		uint32_t r, g, b, a8, argb;

		if (!R_IsFlareVisible(r_origin, fl))
			continue;

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		target = R_FlareOcclusionTarget(fl, dist);
		fade = R_FlareUpdateFade(i, target);

		if (fade < PVR_ALPHA_FADE_EPS)
			continue;

		size = R_FlareBillboardSize(fl, dist);
		intens = r_flare_intens ? r_flare_intens->value : PVR_FLARE_INTENS_DEF;

		a8 = (uint32_t)(fade * PVR_CHANNEL_MAXF);
		r = (uint32_t)((fl->color[0] / PVR_CHANNEL_MAXF) * intens * PVR_CHANNEL_MAXF); if (r > PVR_CHANNEL_MAX) r = PVR_CHANNEL_MAX;
		g = (uint32_t)((fl->color[1] / PVR_CHANNEL_MAXF) * intens * PVR_CHANNEL_MAXF); if (g > PVR_CHANNEL_MAX) g = PVR_CHANNEL_MAX;
		b = (uint32_t)((fl->color[2] / PVR_CHANNEL_MAXF) * intens * PVR_CHANNEL_MAXF); if (b > PVR_CHANNEL_MAX) b = PVR_CHANNEL_MAX;
		argb = PVR_PackARGB(a8, r, g, b);

		PVR_FlareQuad(origin, size, R_FlareTextureFor(fl), argb);
	}

	PVR_SetDepthTest(PVR_DEPTH_ON);
	pvr_depth_bias = 0.0f;
}

/*
 * PVR_RenderLensFlares -- lens ghosts over the weapon and over monsters.
 * The weapon lives in the OP list, so every TR ghost blends over it by
 * list order (no depth trick needed). Reuses the shared r_flarefade
 * occlusion fade.
 */
void PVR_RenderLensFlares(void)
{
	int i;

	if (!r_lens || !r_lens->value)
		return;
	if (PVR_TAHot())
		return;
	if (r_numflares <= 0 || !r_flares)
		return;

	R_LoadFlareTextures();

	/* Lens ghosts run after the view weapon, which leaves its gun-FOV
	 * projection * entity transform in XMTRX. Rebuild the world MVP so
	 * the ghosts land on the flare->center axis and face the camera,
	 * and clear the weapon depth bias. See PVR_RenderFlares. */
	PVR_SetupGLMatrices(0);

	/* Same winning bias as the glow pass: ghosts sort last in TR and
	 * pass every test, so they float over walls, monsters and the
	 * gun (GL draws them after the weapon). */
	pvr_depth_bias = PVR_FLARE_DEPTH_BIAS;

	/* Ghosts render over the gun and over monsters (GL parity): depth
	 * test off, both restored after the loop so nothing leaks. */
	PVR_SetDepthTest(PVR_DEPTH_OFF);

	/* Same pass-level state as the main flare pass (one glow texture
	 * for all ghosts, bound per quad in PVR_FlareQuad). */
	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE);      /* additive */
	PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA);
	PVR_SetWrap(PVR_WRAP_CLAMP);                    /* full-quad 0..1 must not tile */

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		vec3_t origin, v;
		float dist, size, fade;
		float lensdist = r_lens_dist ? r_lens_dist->value : PVR_LENS_DIST_DEF;
		int k;

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		if (lensdist > 0.0f && dist > lensdist)
			continue;

		fade = r_flarefade[i];
		if (fade < PVR_ALPHA_FADE_EPS)
			continue;

		size = R_FlareBillboardSize(fl, dist);
		for (k = 0; k < R_LENS_MAX_GHOSTS; k++)
			PVR_DrawLensGhost(origin, dist, size, fade, fl->color, R_LensTextureFor(fl), k);
	}

	PVR_SetDepthTest(PVR_DEPTH_ON);
	pvr_depth_bias = 0.0f;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */