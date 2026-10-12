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

#include <math.h>

#define PVR_LENS_MAX_GHOSTS 6

/* Lens ghost table: (screen factor, scale relative to the glow, alpha).
 * Same as gl_flare.c. */
static const float pvr_lens_ghost[PVR_LENS_MAX_GHOSTS][3] = {
	{  1.35f, 0.30f, 0.32f },
	{  0.90f, 0.20f, 0.35f },
	{  0.65f, 0.15f, 0.30f },
	{  0.42f, 0.12f, 0.28f },
	{  0.20f, 0.09f, 0.28f },
	{ -0.25f, 0.50f, 0.42f },
};

/* Camera-facing textured quad (vright/vup) into the TR list, additive.
 * tex = image with sl/tl/sh/th; argb = per-vertex color (fade + tint). */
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

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(0x0302, 0x0001);      /* GL_SRC_ALPHA, GL_ONE: additive */
	PVR_SetTexEnv(0x1E01);             /* GL_REPLACE: texel * vertex argb */
	PVR_SetWrap(1);                    /* CLAMP: full-quad 0..1 must not tile */
	PVR_BindTexture(tex);
	PVR_FlushState();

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
	vec3_t view, gp;
	float z, halfx, halfy, nx, ny, intens, distfade, factor, gsize, alpha;
	int i;

	VectorSubtract(origin, r_origin, view);
	z = DotProduct(view, vpn);
	if (z <= 0.0f)
		return;

	halfx = tanf(r_newrefdef.fov_x * (float)M_PI / 360.0f);
	halfy = tanf(r_newrefdef.fov_y * (float)M_PI / 360.0f);
	nx = DotProduct(view, vright) / (z * halfx);
	ny = DotProduct(view, vup) / (z * halfy);

	intens = r_lens_intens ? r_lens_intens->value : 1.0f;
	{
		const float dmax = r_lens_dist ? r_lens_dist->value : 512.0f;
		distfade = (dmax > 0.0f)
			? Q_max(0.0f, Q_min(1.0f, (dmax - dist) / (dmax * 0.25f)))
			: 1.0f;
	}

	factor = pvr_lens_ghost[k][0];
	gsize = size * pvr_lens_ghost[k][1];
	if (gsize < 1.0f)
		gsize = 1.0f;
	alpha = fade * pvr_lens_ghost[k][2] * distfade;

	gp[0] = r_origin[0] + vpn[0] * z + vright[0] * (nx * factor * z * halfx)
			      + vup[0] * (ny * factor * z * halfy);
	gp[1] = r_origin[1] + vpn[1] * z + vright[1] * (nx * factor * z * halfx)
			      + vup[1] * (ny * factor * z * halfy);
	gp[2] = r_origin[2] + vpn[2] * z + vright[2] * (nx * factor * z * halfx)
			      + vup[2] * (ny * factor * z * halfy);

	{
		uint32_t a8 = (uint32_t)(alpha * 255.0f); if (a8 > 255) a8 = 255;
		uint32_t r = (uint32_t)((color[0] / 255.0f) * intens * 255.0f); if (r > 255) r = 255;
		uint32_t g = (uint32_t)((color[1] / 255.0f) * intens * 255.0f); if (g > 255) g = 255;
		uint32_t b = (uint32_t)((color[2] / 255.0f) * intens * 255.0f); if (b > 255) b = 255;
		uint32_t argb = (a8 << 24) | (r << 16) | (g << 8) | b;
		PVR_FlareQuad(gp, gsize, tex, argb);
	}
	(void)i;
}

/*
 * PVR_RenderFlares -- main additive glow billboards. Drawn after the weapon
 * (see pvr_main.c) so the gun covers any glow behind it. Depth test stays OFF
 * (TR list hardware autosort; the additive blend doesn't write depth).
 */
void PVR_RenderFlares(void)
{
	int i;

	if (!r_flare || !r_flare->value)
		return;
	if (r_numflares <= 0 || !r_flares)
		return;
	if (!r_worldmodel)
		return;

	R_LoadFlareTextures();

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		vec3_t origin, v;
		float dist, size, fade, intens;
		uint32_t r, g, b, a8, argb;

		if (!R_IsFlareVisible(r_origin, fl))
			continue;

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		fade = r_flarefade[i];
		fade += (R_FlareOcclusionTarget(fl, dist) - fade) * FLARE_FADE_RATE;
		r_flarefade[i] = fade;

		if (fade < 0.02f)
			continue;

		size = dist * (fl->size * 0.005f);
		intens = r_flare_intens ? r_flare_intens->value : 1.5f;

		a8 = (uint32_t)(fade * 255.0f);
		r = (uint32_t)((fl->color[0] / 255.0f) * intens * 255.0f); if (r > 255) r = 255;
		g = (uint32_t)((fl->color[1] / 255.0f) * intens * 255.0f); if (g > 255) g = 255;
		b = (uint32_t)((fl->color[2] / 255.0f) * intens * 255.0f); if (b > 255) b = 255;
		argb = (a8 << 24) | (r << 16) | (g << 8) | b;

		PVR_FlareQuad(origin, size, R_FlareTextureFor(fl), argb);
	}
}

/*
 * PVR_RenderLensFlares -- lens ghosts over the weapon (drawn after
 * PVR_DrawViewModel). Reuses the shared r_flarefade occlusion fade.
 */
void PVR_RenderLensFlares(void)
{
	int i;

	if (!r_lens || !r_lens->value)
		return;
	if (r_numflares <= 0 || !r_flares)
		return;

	R_LoadFlareTextures();

	for (i = 0; i < r_numflares; i++)
	{
		mk_flare_entry_t *fl = &r_flares[i];
		vec3_t origin, v;
		float dist, size, fade;
		float lensdist = r_lens_dist ? r_lens_dist->value : 512.0f;
		int k;

		VectorCopy(fl->origin, origin);
		VectorSubtract(origin, r_origin, v);
		dist = VectorLength(v);

		if (lensdist > 0.0f && dist > lensdist)
			continue;

		fade = r_flarefade[i];
		if (fade < 0.02f)
			continue;

		size = dist * (fl->size * 0.005f);
		for (k = 0; k < PVR_LENS_MAX_GHOSTS; k++)
			PVR_DrawLensGhost(origin, dist, size, fade, fl->color, R_LensTextureFor(fl), k);
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */