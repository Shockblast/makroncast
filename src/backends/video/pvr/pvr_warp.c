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
 * PVR_SubmitWaterSurface -- emit the warped poly chain of one surface into
 * the currently-open list. Opaque pass uses fullbright white; translucent
 * pass fades by per-surface alpha (0.66 / 0.33). Mirrors gl_warp.c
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

	for (p = s->polys; p; p = p->next)
	{
		float uu[PVR_MAX_POLY_VERTS], vv[PVR_MAX_POLY_VERTS];
		uint32_t col[PVR_MAX_POLY_VERTS];
		float rdt = r_newrefdef.time;
		float scroll = 0.0f;
		float *base = p->verts[0];
		int n = p->numverts, i;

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
			float s2 = os + r_turbsin[(int)((ot * 0.125f + rdt) * PVR_TURBSCALE) & 255]
				  + scroll;
			float t2 = ot + r_turbsin[(int)((os * 0.125f + rdt) * PVR_TURBSCALE) & 255];
			uu[i] = s2 * (1.0f / 64.0f);
			vv[i] = t2 * (1.0f / 64.0f);
			col[i] = argb;
		}

		PVR_EmitPoly(p, uu, vv, col);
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