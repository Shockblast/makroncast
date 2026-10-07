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
	pvr_vertex_t *vp;
	int tri, k;

	if (!tex || !tex->pvr_vram || size <= 0.0f)
		return;

	VectorScale(vright, size, right);
	VectorScale(vup, size, up);

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(0x0302, 0x0001);      /* GL_SRC_ALPHA, GL_ONE: additive */
	PVR_SetTexEnv(0x1E01);             /* GL_REPLACE: texel * vertex argb */
	PVR_BindTexture(tex);
	PVR_FlushState();

	for (tri = 0; tri < 2; tri++)
	{
		for (k = 0; k < 3; k++)
		{
			int vi;
			vec3_t p;
			shz_vec4_t in, clip;
			float invw;

			vi = (tri == 0)
				? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
				: ((k == 0) ? 0 : (k == 1) ? 2 : 3);

			/* BL, BR, TR, TL */
			if (vi == 0) VectorSubtract(origin, right, p), VectorSubtract(p, up, p);
			else if (vi == 1) VectorAdd(origin, right, p), VectorSubtract(p, up, p);
			else if (vi == 2) VectorAdd(origin, right, p), VectorAdd(p, up, p);
			else VectorSubtract(origin, right, p), VectorAdd(p, up, p);

			in = shz_vec4_init(p[0], p[1], p[2], 1.0f);
			clip = shz_xmtrx_transform_vec4(in);
			if (clip.w < clip.z + PVR_NEAR_CLIP_EPSILON)
				return;

			invw = 1.0f / clip.w;
			vp = pvr_dr_target(NULL);
			vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
			vp->x = clip.x * invw;
			vp->y = clip.y * invw;
			vp->z = invw;
			vp->u = (vi == 0 || vi == 3) ? tex->sl : tex->sh;
			vp->v = (vi == 0 || vi == 1) ? tex->tl : tex->th;
			vp->argb = argb;
			vp->oargb = 0;
			pvr_dr_commit(vp);
		}
	}
}

/* One lens ghost at flare_ndc*factor, unprojected to the flare depth plane. */
static void PVR_DrawLensGhost(const vec3_t origin, float dist, float size,
		float fade, const byte *color, image_t *tex, int k)
{
	vec3_t view, gp, right, up;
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

		PVR_FlareQuad(origin, size, r_flaretex, argb);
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
			PVR_DrawLensGhost(origin, dist, size, fade, fl->color, r_lenstex, k);
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */