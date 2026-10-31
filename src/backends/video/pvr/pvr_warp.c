/*
 * Makroncast - pvr_warp.c
 *
 * Warped liquid (SURF_DRAWTURB) surfaces for the native PVR renderer.
 *
 * The shared loader subdivides warped faces at load (refresh/r_warp.c
 * R_SubdivideSurface) into a chain of small polys off msurface_t::polys --
 * same geometry as the GL build. This module emits that chain with the
 * classic Quake turb sine warp of the texture coordinates (geometry static,
 * only u/v scroll per frame), mirroring gl_warp.c R_EmitWaterPolys. Water
 * is fullbright (no lightmap). Opaque liquid (lava/slime without TRANS)
 * goes to the OP list; translucent (SURF_TRANS33/66) to the TR list with
 * per-surface alpha -- the shared r_world.c walk already routes them to
 * image->texturechain (opaque) and r_alpha_surfaces (translucent).
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#include <math.h>

#define PVR_TURBSCALE (256.0f / (2.0f * (float)M_PI))

/* Brightness-slider span the water vertex gray is normalized against.
 * Mirrors the video menu (vid_gamma 0.1-2.0). */
#define PVR_WATER_GAMMA_MIN 0.1f
#define PVR_WATER_GAMMA_MAX 2.0f

/*
 * PVR_EmitWaterPoly -- transform + emit ONE subdivided warp poly.
 *
 * Subdivided warp polys are NOT boundary rings: R_SubdivideSurface lays them
 * out as a triangle fan around verts[0] (center point, ring in verts[1..k],
 * verts[k+1] duplicating verts[1] to close the fan -- the layout GL draws
 * with GL_TRIANGLE_FAN). PVR_EmitPoly's fast-path zig-zag strip assumes a
 * convex boundary ring, so on this layout it emits degenerate + fan-spanning
 * triangles (corrupt water UVs on fully-visible surfaces, while near-clipped
 * ones take the correct fan-triangle slow path -- a view-dependent bug).
 * Submit each fan triangle through the shared clipper instead: drop /
 * fast-path / clip per triangle, every submission EOL-terminated so the TA
 * stream never desyncs.
 */
static void PVR_EmitWaterPoly(glpoly_t *p, const float *uu, const float *vv,
			      const uint32_t *col)
{
	shz_vec4_t clip[PVR_MAX_POLY_VERTS];
	float *base = p->verts[0];
	int n = p->numverts, i;

	if (n < PVR_MIN_POLY_VERTS)
		return;
	if (n > PVR_MAX_POLY_VERTS)
		n = PVR_MAX_POLY_VERTS;

	for (i = 0; i < n; i++) {
		float *v = base + i * VERTEXSIZE;
		clip[i] = shz_xmtrx_transform_vec4(shz_vec4_init(v[0], v[1], v[2], 1.0f));
	}

	for (i = 1; i + 1 < n; i++)
		PVR_ClipAndSubmitTriangle(clip[0], clip[i], clip[i + 1],
					  uu[0], vv[0], uu[i], vv[i],
					  uu[i + 1], vv[i + 1],
					  col[0], col[i], col[i + 1]);
}

/*
 * PVR_SubmitWaterSurface -- emit the warped poly chain of one surface into
 * the currently-open list. Opaque pass uses fullbright white; translucent
 * pass fades by per-surface alpha (0.33 / 0.66, like the GL build). Mirrors gl_warp.c
 * R_EmitWaterPolys: geometry static, only u/v scroll per frame via
 * r_turbsin[] (shared table, WARP_CYCLE=256).
 */
static void PVR_SubmitWaterSurface(msurface_t *s, float alpha)
{
	glpoly_t *p;
	uint32_t argb;
	uint32_t a8 = PVR_Alpha8(alpha);
	image_t *img;
	float w, h;

	if (!s->polys)
		return;

	/* The shared walk may leave texinfo->image NULL/empty on a broken
	 * anim chain (see R_TextureAnimation): fall back to a 64 divisor
	 * (GL's historic constant) instead of dividing by zero, which
	 * yields inf UVs and drops the surface. */
	img = s->texinfo ? s->texinfo->image : NULL;
	w = (img && img->width > 0) ? (float)img->width : 64.0f;
	h = (img && img->height > 0) ? (float)img->height : 64.0f;

	if (!img || !img->pvr_vram)
	{
		Com_DPrintf("%s: no texture, using %gx%g divisor\n",
				__func__, w, h);
	}

	/* Water brightness follows the brightness slider across its whole
	 * travel: the menu offers vid_gamma 0.1-2.0, so normalize that span
	 * to 1-255 instead of 255*gamma (which saturates at 1.0 and leaves
	 * the upper half of the slider dead). 1.0 lands mid-gray rather
	 * than full white, so unlit water no longer outshines half-lit
	 * world geometry at defaults. r_intensity is deliberately excluded
	 * (PVR texels carry no baked boost; dividing darkens water as
	 * intensity rises) and r_overbrightbits is ignored, like GL. */
	{
		float g = (vid_gamma) ? vid_gamma->value : 1.0f;
		unsigned v;

		if (g < PVR_WATER_GAMMA_MIN)
			g = PVR_WATER_GAMMA_MIN;
		if (g > PVR_WATER_GAMMA_MAX)
			g = PVR_WATER_GAMMA_MAX;
		v = (unsigned)(PVR_CHANNEL_MAXF * (g - PVR_WATER_GAMMA_MIN) /
			(PVR_WATER_GAMMA_MAX - PVR_WATER_GAMMA_MIN));
		if (v < 1)
			v = 1;
		if (v > PVR_CHANNEL_MAX)
			v = PVR_CHANNEL_MAX;
		argb = (a8 << PVR_ALPHA_SHIFT) | (v << PVR_RED_SHIFT) |
			(v << PVR_GREEN_SHIFT) | v;
	}

	for (p = s->polys; p; p = p->next)
	{
		float uu[PVR_MAX_POLY_VERTS], vv[PVR_MAX_POLY_VERTS];
		uint32_t col[PVR_MAX_POLY_VERTS];
		float rdt = r_newrefdef.time;
		float scroll = 0.0f;
		float *base = p->verts[0];
		float iw, ih;
		int n = p->numverts, i;

		if (s->texinfo->flags & SURF_FLOWING)
		{
			scroll = PVR_FLOW_DIST * ((rdt * PVR_FLOW_RATE) - (float)(int)(rdt * PVR_FLOW_RATE));
		}

		if (n > PVR_MAX_POLY_VERTS)
			n = PVR_MAX_POLY_VERTS;

		/* Hoisted: w/h are per-surface constants, so 2 FDIVs per
		 * surface instead of 2 per vertex. */
		iw = 1.0f / w;
		ih = 1.0f / h;

		for (i = 0; i < n; i++)
		{
			float *v = base + i * VERTEXSIZE;
			float os = v[3];
			float ot = v[4];
			float s2 = os + r_turbsin[(int)((ot * PVR_WARP_SPATIAL_FREQ + rdt) * PVR_TURBSCALE) & PVR_WARP_TABLE_MASK]
				  + scroll;
			float t2 = ot + r_turbsin[(int)((os * PVR_WARP_SPATIAL_FREQ + rdt) * PVR_TURBSCALE) & PVR_WARP_TABLE_MASK];
			/* Divide by the texture's real dimension, not a hardcoded 64:
			 * the subdivider stores raw texels, so the UV must span the
			 * texture once per `width`/`height` world units. A hardcoded 64
			 * over-tiles (miniature pattern) on any texture that is not
			 * exactly 64x64, and the warp sine is lost in the noise. */
			uu[i] = s2 * iw;
			vv[i] = t2 * ih;
			col[i] = argb;
		}

		PVR_EmitWaterPoly(p, uu, vv, col);
	}
}

/*
 * Opaque water: emit a SURF_DRAWTURB surface from image->texturechain (no
 * TRANS flag) into the OP list, fullbright. Called from R_DrawPVRChains in
 * place of the lit path for warped faces.
 */
void PVR_DrawWaterSurface(msurface_t *s)
{
	PVR_SubmitWaterSurface(s, PVR_ALPHA_OPAQUE);
}

/*
 * Translucent water: emit a SURF_DRAWTURB surface from the r_alpha_surfaces
 * chain (SURF_TRANS33/66) into the TR list with per-surface alpha.
 */
void PVR_DrawWaterSurfaceAlpha(msurface_t *s, float alpha)
{
	PVR_SubmitWaterSurface(s, alpha);
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */