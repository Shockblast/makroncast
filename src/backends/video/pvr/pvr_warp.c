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

	if (n < 3)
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
	uint32_t a8 = (uint32_t)(alpha * 255.0f) & 0xff;

	if (!s->polys)
		return;

	argb = (a8 << 24) | 0x00ffffffu;

	/* Diagnostic override: force one alpha on all water (see pvr_cvar.c).
	 * Isolates blend/alpha faults from UV faults. */
	if (pvr_water_alpha && pvr_water_alpha->value >= 0.0f)
	{
		float a = pvr_water_alpha->value;
		if (a < 0.0f) a = 0.0f;
		if (a > 1.0f) a = 1.0f;
		argb = (((uint32_t)(a * 255.0f)) << 24) | 0x00ffffffu;
	}

	for (p = s->polys; p; p = p->next)
	{
		float uu[PVR_MAX_POLY_VERTS], vv[PVR_MAX_POLY_VERTS];
		uint32_t col[PVR_MAX_POLY_VERTS];
		float rdt = r_newrefdef.time;
		float scroll = 0.0f;
		float *base = p->verts[0];
		int n = p->numverts, i;
		int nowarp = (pvr_water_nowarp && pvr_water_nowarp->value);

		if (s->texinfo->flags & SURF_FLOWING)
		{
			scroll = -64.0f * ((rdt * 0.5f) - (float)(int)(rdt * 0.5f));
		}

		if (n > PVR_MAX_POLY_VERTS)
			n = PVR_MAX_POLY_VERTS;

		for (i = 0; i < n; i++)
		{
			float *v = base + i * VERTEXSIZE;
			float os = v[3];
			float ot = v[4];
			float s2, t2;
			if (nowarp)
			{
				/* Diagnostic: static UVs, no turb sine. */
				s2 = os + scroll;
				t2 = ot;
			}
			else
			{
				s2 = os + r_turbsin[(int)((ot * 0.125f + rdt) * PVR_TURBSCALE) & 255]
					  + scroll;
				t2 = ot + r_turbsin[(int)((os * 0.125f + rdt) * PVR_TURBSCALE) & 255];
			}
			/* Divide by the texture's real dimension, not a hardcoded 64:
			 * the subdivider stores raw texels, so the UV must span the
			 * texture once per `width`/`height` world units. A hardcoded 64
			 * over-tiles (miniature pattern) on any texture that is not
			 * exactly 64x64, and the warp sine is lost in the noise. */
			uu[i] = s2 * (1.0f / (float)s->texinfo->image->width);
			vv[i] = t2 * (1.0f / (float)s->texinfo->image->height);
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
	PVR_SubmitWaterSurface(s, 1.0f);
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