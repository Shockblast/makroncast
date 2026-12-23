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
 * The common all-visible case precomputes screen coordinates/1/w once per
 * unique vertex and emits the same fan as one degenerate-stitched triangle
 * strip (the greedy fan->strip pattern from models/fanstrip.c), preserving
 * the exact fan triangle order/winding with a single EOL. Straddling polys
 * (some vertex behind the near plane) stay on the shared per-triangle
 * clipper path, which drops/clips and always EOL-terminates.
 */

/* Fan -> strip vertex-index sequence for one subdivided water poly
 * (R_SubdivideSurface layout: center 0, ring 1..n-2, closing duplicate n-1).
 * Closed form of the greedy fanstrip stitch: expanding the strip (even
 * triangles as (v0,v1,v2), odd as (v0,v2,v1)) yields the exact fan triangle
 * sequence/winding; repeated vertices are zero-area degenerate stitches.
 * The closing duplicate n-1 always comes last. Stores indices (n <=
 * PVR_MAX_POLY_VERTS, max length 2*n-4) and returns the count. */
static int PVR_WaterFanStrip(int n, uint8_t *seq)
{
	int nseq = 3;
	int a;

	/* [r1, r2, center] renders F_1 = (center, r1, r2) by cyclic order. */
	seq[0] = 1;
	seq[1] = 2;
	seq[2] = 0;
	if (n >= 4)
		seq[nseq++] = 3;
	if (n >= 5) {
		seq[nseq++] = 4;
		for (a = 4; a < n - 1; a += 2) {
			seq[nseq++] = (uint8_t)a;
			seq[nseq++] = 0;
			seq[nseq++] = (uint8_t)(a + 1);
			if (a + 2 <= n - 1)
				seq[nseq++] = (uint8_t)(a + 2);
		}
	}
	return nseq;
}

static void PVR_EmitWaterPoly(glpoly_t *p, const float *uu, const float *vv,
			      uint32_t argb)
{
	shz_vec4_t clip[PVR_MAX_POLY_VERTS];
	uint8_t seq[2 * PVR_MAX_POLY_VERTS];
	float *base = p->verts[0];
	uint64_t vismask = 0, allvis;
	uint32_t dr;
	pvr_vertex_t *vp;
	float invw;
	shz_vec4_t c;
	int n = p->numverts, nseq, vi, i;

	if (n < PVR_MIN_POLY_VERTS)
		return;
	if (n > PVR_MAX_POLY_VERTS)
		n = PVR_MAX_POLY_VERTS;

	/* R_SubdivideSurface duplicates verts[1] at verts[n-1]; transform only
	 * the unique vertices and copy the last clip vertex/visibility bit. */
	for (i = 0; i < n - 1; i++) {
		float *v = base + i * VERTEXSIZE;
		clip[i] = shz_xmtrx_transform_vec4(shz_vec4_init(v[0], v[1], v[2], 1.0f));
		if (clip[i].w >= clip[i].z + PVR_NEAR_CLIP_EPSILON)
			vismask |= (1ull << i);
	}
	clip[n - 1] = clip[1];
	if (vismask & (1ull << 1))
		vismask |= (1ull << (n - 1));

	if (vismask == 0)
		return;

	allvis = (n == 64) ? ~0ull : ((1ull << n) - 1);
	if (vismask == allvis) {
		/* All vertices in front of the near plane: precompute screen
		 * x/y and 1/w once per unique vertex, then emit the fan as a
		 * single degenerate-stitched strip (exact same triangles and
		 * winding, fewer emitted verts/EOLs than one strip per tri).
		 * FSRRA alone (no Newton) is sub-pixel accurate for fully
		 * visible polys (quakespasm-dc PVR precedent); the straddle
		 * path keeps the precise clipped divide.
		 * Lazy header flush: only now that this poly is known to emit. */
		PVR_FlushState();
		for (i = 0; i < n - 1; i++) {
			c = clip[i];
			invw = shz_invf_fsrra(c.w);
			clip[i].x = c.x * invw;
			clip[i].y = c.y * invw;
			clip[i].z = invw + pvr_depth_bias;
		}
		clip[n - 1] = clip[1];

		nseq = PVR_WaterFanStrip(n, seq);
		dr = pvr_dr_addr;
#define EMIT_WATER_VERT(idx, fl) do {                                         \
			dr ^= 32;                                                     \
			vp = (pvr_vertex_t *)(uintptr_t)dr;                           \
			vp->flags = (fl);                                             \
			vp->x = clip[idx].x;                                          \
			vp->y = clip[idx].y;                                          \
			vp->z = clip[idx].z;                                          \
			vp->u = uu[idx];                                              \
			vp->v = vv[idx];                                              \
			vp->argb = argb;                                              \
			vp->oargb = 0;                                                \
			pvr_dr_commit(vp);                                            \
		} while (0)
		for (i = 0; i < nseq; i++) {
			vi = seq[i];
			EMIT_WATER_VERT(vi, (i + 1 == nseq) ? PVR_CMD_VERTEX_EOL
							   : PVR_CMD_VERTEX);
		}
#undef EMIT_WATER_VERT
		pvr_dr_addr = dr;
		return;
	}

	/* Near-plane straddle: keep the per-triangle clipper path unchanged. */
	for (i = 1; i + 1 < n; i++)
		PVR_ClipAndSubmitTriangle(clip[0], clip[i], clip[i + 1],
					  uu[0], vv[0], uu[i], vv[i],
					  uu[i + 1], vv[i + 1],
					  argb, argb, argb);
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
	float w, h, iw, ih, rdt, scroll;
	int wd, hd;

	if (!s->polys)
		return;

	/* The shared walk may leave texinfo->image NULL/empty on a broken
	 * anim chain (see R_TextureAnimation): fall back to a 64 divisor
	 * (GL's historic constant) instead of dividing by zero, which
	 * yields inf UVs and drops the surface. */
	img = s->texinfo ? s->texinfo->image : NULL;
	wd = (img && img->width > 0) ? img->width : 64;
	hd = (img && img->height > 0) ? img->height : 64;
	w = (float)wd;
	h = (float)hd;

	if (!img || !img->pvr_vram)
	{
		Com_DPrintf("%s: no texture, using %dx%d divisor\n",
				__func__, wd, hd);
	}

	/* Unlit liquid gray shared with the GL renderer
	 * (R_WaterBrightness): the menu offers vid_gamma 0.1-2.0, so
	 * normalize that span to 1-255 instead of 255*gamma (which
	 * saturates at 1.0 and leaves the upper half of the slider
	 * dead). 1.0 lands mid-gray rather than full white, so unlit
	 * water no longer outshines half-lit world geometry at
	 * defaults. r_intensity is deliberately excluded (PVR texels
	 * carry no baked boost; dividing darkens water as intensity
	 * rises) and r_overbrightbits is ignored, like GL. */
	{
		unsigned v = (unsigned)(PVR_CHANNEL_MAXF * R_WaterBrightness());
		if (v < 1)
			v = 1;
		if (v > PVR_CHANNEL_MAX)
			v = PVR_CHANNEL_MAX;
		argb = (a8 << PVR_ALPHA_SHIFT) | (v << PVR_RED_SHIFT) |
			(v << PVR_GREEN_SHIFT) | v;
	}

	/* Per-surface constants: hoisted out of the poly loop (2 FDIVs and the
	 * flow scroll were previously recomputed per subdivided poly). */
	rdt = r_newrefdef.time;
	scroll = 0.0f;
	if (s->texinfo && (s->texinfo->flags & SURF_FLOWING))
	{
		scroll = PVR_FLOW_DIST * ((rdt * PVR_FLOW_RATE) - (float)(int)(rdt * PVR_FLOW_RATE));
	}
	iw = 1.0f / w;
	ih = 1.0f / h;

	for (p = s->polys; p; p = p->next)
	{
		float uu[PVR_MAX_POLY_VERTS], vv[PVR_MAX_POLY_VERTS];
		float *base = p->verts[0];
		int n = p->numverts, i;

		if (n > PVR_MAX_POLY_VERTS)
			n = PVR_MAX_POLY_VERTS;
		if (n < PVR_MIN_POLY_VERTS)
			continue;

		/* R_SubdivideSurface writes a closing duplicate of verts[1] at
		 * verts[n-1]; warp only the unique vertices and copy its UVs. */
		for (i = 0; i < n - 1; i++)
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
		}
		uu[n - 1] = uu[1];
		vv[n - 1] = vv[1];

		PVR_EmitWaterPoly(p, uu, vv, argb);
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