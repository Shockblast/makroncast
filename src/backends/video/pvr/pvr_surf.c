/*
 * Makroncast - pvr_surf.c
 *
 * World/brush surface submission for the native PVR renderer.
 *
 * Uses the shared world walk (r_world.c) to build per-image texture chains
 * and the translucent chain, then submits visible surfaces through the PVR
 * store queues. The glpoly_t are built by the shared loaders
 * (r_bsp/r_mcbsp/LM_BuildPolygonFromSurface).
 *
 * Lighting is per-vertex (PVR_LightVertex): the BSP lightmap (surf->samples) is
 * sampled at each vertex, lightstyles accumulate via r_newrefdef.lightstyles,
 * and the result becomes the vertex color under a single MODULATE pass.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#include <math.h>

/* PVS/PVS-bumping globals (defined in pvr_main.c on this build). */
extern int r_visframecount;
extern int r_viewcluster, r_viewcluster2, r_oldviewcluster, r_oldviewcluster2;

#define SURF_SKIP_MASK (SURF_DRAWSKY)
#define BACKFACE_EPSILON 0.15f

/* Strip-path counters (fast zig-zag vs fan/clip path, per poly per frame).
 * Resolved lazily via PVR_LMMetricCount (defined below); debug-only, the
 * Metrics_* calls are stubs in release. */
static int mid_stripfast = -1;
static int mid_stripfan = -1;
static void PVR_LMMetricCount(int *id, const char *name, uint64_t n);
static int PVR_WorldCullMode(void);

#if ENABLE_METRICS
/* Low-overhead per-frame split of world glow (gather / transform /
 * emit). Accumulated with raw timer reads inside the glow path and
 * published once per frame (avoids a FindMetric scan per poly). Off
 * unless cl_metrics_profiling is enabled; release compiles it out. */
static uint64_t s_glow_gather_us;
static uint64_t s_glow_xform_us;
static uint64_t s_glow_emit_us;
static qboolean s_glow_timing;
#endif

/*--------------------------------------------------------------------------
 * PVR_AddDynamicLightsVertex -- accumulate dynamic lights at a world-space
 * vertex. Mirrors R_AddDynamicLights (gl_light.c) but sampled once per vertex
 * (Euclidean in-plane distance to the light's impact point) and folded into
 * the same 0..255 accumulation units as PVR_LightVertex (a muzzle flash
 * roughly doubles local brightness, matching the old >>7 response).
 * surf->dlightbits marks surfaces lit by each light (R_PushDlights).
 *------------------------------------------------------------------------*/
static void PVR_AddDynamicLightsVertex(msurface_t *surf, const float *v,
				       int *pr, int *pg, int *pb)
{
	cplane_t *plane = surf->plane;
	int lnum, i;
	float frad, fdist, fminlight, dist, bright, dist2, fmin2;
	vec3_t impact, delta;
	vec3_t dlorigin, tmp;
	vec3_t forward, right, up;
	const struct entity_s *ent;
	qboolean rotated;
	int limit = R_DlightWorldLimit();

	/* Brush-model entities live in model space: fold the light into
	 * it (Q2DOS). World surfaces (ent == NULL) keep the direct path.
	 * v is model-local for entities, world-space for the world. */
	ent = surf->entity;
	rotated = false;
	if (ent && (ent->angles[0] || ent->angles[1] || ent->angles[2]))
	{
		rotated = true;
		AngleVectors(ent->angles, forward, right, up);
	}

	for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++) {
		dlight_t *dl;

		if (lnum >= limit)
			continue;
		if (!(surf->dlightbits & (1u << lnum)))
			continue;              /* not lit by this light */

		dl = &r_newrefdef.dlights[lnum];
		frad = dl->intensity;

		if (ent)
		{
			VectorSubtract(dl->origin, ent->origin, dlorigin);
			if (rotated)
			{
				VectorCopy(dlorigin, tmp);
				dlorigin[0] = DotProduct(tmp, forward);
				dlorigin[1] = -DotProduct(tmp, right);
				dlorigin[2] = DotProduct(tmp, up);
			}
		}
		else
		{
			VectorCopy(dl->origin, dlorigin);
		}

		fdist = DotProduct(dlorigin, plane->normal) - plane->dist;
		frad -= fabsf(fdist);         /* max intensity on the plane */

		fminlight = R_DlightCutoff();
		if (frad < fminlight)
			continue;
		fminlight = frad - fminlight;

		/* closest point on the plane to the light */
		for (i = 0; i < 3; i++)
			impact[i] = dlorigin[i] - plane->normal[i] * fdist;

		/* v lies on the plane: in-plane offset from the impact point */
		VectorSubtract(v, impact, delta);
		dist2 = DotProduct(delta, delta);
		fmin2 = fminlight * fminlight;
		if (dist2 >= fmin2)
			continue;
		dist = sqrtf(dist2);
		if (dist >= fminlight)
			continue;

		bright = frad - dist;
		*pr += (int)(bright * dl->color[0] * PVR_DLIGHT_GAIN);
		*pg += (int)(bright * dl->color[1] * PVR_DLIGHT_GAIN);
		*pb += (int)(bright * dl->color[2] * PVR_DLIGHT_GAIN);
	}
}

/*--------------------------------------------------------------------------
 * PVR_LightVertex -- per-vertex Gouraud light from the static lightmap.
 * Mirrors the BSP lightmap sampling: bilinear (or nearest, cvar-off) luxel
 * sample, lightstyle animation via r_newrefdef.lightstyles[].rgb (like
 * R_BuildLightMap), proportional rescale on overflow. Dynamic lights are
 * added on top at the vertex (world surfaces only, marked by R_PushDlights).
 * Returns ARGB for MODULATE.
 *
 * Surface-uniform inputs (cvar reads, style scales, boost/overbright/
 * saturation, dynamic flag) are hoisted into pvr_lightctx_t once per
 * surface by PVR_LightCtxInit; the per-vertex function only samples the
 * luxel and folds it through the precomputed scales.
 *------------------------------------------------------------------------*/
typedef struct {
	float scale[MAXLIGHTMAPS][3];
	int nmaps;
	float boost;
	float obb;
	float sat;
	qboolean dyn;
	qboolean unlit;
	qboolean bilinear;
	qboolean packed;
} pvr_lightctx_t;

static void PVR_LightCtxInit(msurface_t *surf, pvr_lightctx_t *ctx)
{
	int maps;
	float modulate;
	float boost;
	float obb;
	float sat;

	ctx->nmaps = 0;
	ctx->boost = PVR_INTENSITY_FLOOR;
	ctx->obb = PVR_INTENSITY_FLOOR;
	ctx->sat = 1.0f;
	ctx->dyn = false;
	ctx->unlit = true;
	ctx->bilinear = false;
	ctx->packed = false;

	if (!surf || !surf->samples || !r_worldmodel->lightdata)
		return;          /* unlit -> fullbright */
	if (r_fullbright && r_fullbright->value)
		return;          /* debug isolation: no lighting */
	ctx->unlit = false;
	ctx->bilinear = (pvr_vertexlight_bilineal && pvr_vertexlight_bilineal->value) ? true : false;
	ctx->packed = r_lightdata565;

	modulate = r_modulate->value;
	for (maps = 0; maps < MAXLIGHTMAPS && surf->styles[maps] != PVR_STYLE_NONE; maps++) {
		ctx->scale[maps][0] = modulate *
			r_newrefdef.lightstyles[surf->styles[maps]].rgb[0];
		ctx->scale[maps][1] = modulate *
			r_newrefdef.lightstyles[surf->styles[maps]].rgb[1];
		ctx->scale[maps][2] = modulate *
			r_newrefdef.lightstyles[surf->styles[maps]].rgb[2];
	}
	ctx->nmaps = maps;

	boost = (r_intensity) ? r_intensity->value : PVR_INTENSITY_FLOOR;
	if (boost < PVR_INTENSITY_FLOOR)
		boost = PVR_INTENSITY_FLOOR;
	ctx->boost = boost;
	if (r_overbrightbits && r_overbrightbits->value > 1)
	{
		obb = r_overbrightbits->value;
		if (obb > 4.0f)
			obb = 4.0f;
		ctx->obb = obb;
	}
	sat = 1.0f;
	if (r_lightmap_saturation)
	{
		sat = r_lightmap_saturation->value;
		if (sat < 0.0f)
			sat = 0.0f;
		if (sat > 1.0f)
			sat = 1.0f;
	}
	ctx->sat = sat;

	if (r_dynamic && r_dynamic->value && surf->dlightframe == r_dlightframecount)
		ctx->dyn = true;
}

static inline void PVR_Luxel565(const byte *p, int *r, int *g, int *b)
{
	unsigned int v = (unsigned int)p[0] | ((unsigned int)p[1] << 8);
	unsigned int r5 = (v >> 11) & 31u;
	unsigned int g6 = (v >> 5) & 63u;
	unsigned int b5 = v & 31u;

	*r = (int)((r5 << 3) | (r5 >> 2));
	*g = (int)((g6 << 2) | (g6 >> 4));
	*b = (int)((b5 << 3) | (b5 >> 2));
}

static uint32_t PVR_LightVertex(msurface_t *surf, const float *v, const pvr_lightctx_t *ctx)
{
	mtexinfo_t *tex;
	int smax, tmax, size, ls, lt, maps;
	int lb;
	float s, t;
	float sat, fgrey;
	float obb;
	int racc, gacc, bacc;
	int ls0, ls1, lt0, lt1, ix, iy, rx, ry;
	int o00, o10, o01, o11, w00, w10, w01, w11;
	int nr, ng, nb;
	int r00, g00, b00, r10, g10, b10;
	int r01, g01, b01, r11, g11, b11;
	int sr, sg, sb;

	if (ctx->unlit)
		return PVR_WHITE_ARGB;          /* unlit -> fullbright */

	tex  = surf->texinfo;
	smax = (surf->extents[0] >> PVR_LUXEL_SHIFT) + 1;
	tmax = (surf->extents[1] >> PVR_LUXEL_SHIFT) + 1;
	size = smax * tmax;

	s = DotProduct(v, tex->vecs[0]) + tex->vecs[0][3] - surf->texturemins[0];
	t = DotProduct(v, tex->vecs[1]) + tex->vecs[1][3] - surf->texturemins[1];

	/* Lightdata stores per-luxel styles: RGB888 (3 B) for raw BSPs/old
	 * MCBSP, or packed RGB565 LE (2 B) with MCB_FLAG_LIGHT565. */
	racc = gacc = bacc = 0;
	lb = ctx->packed ? 2 : 3;
	if (ctx->bilinear) {
		/* Luxel centers sit at s = 16*i (the shared polygon builder's
		 * +8 is the half-texel GL center offset), so the continuous
		 * texel coordinate is s/16 directly. Integer 8-bit weights
		 * (sum 256) keep this cheap on SH-4: 4 byte loads per channel
		 * + 4 imuls per channel per style, no libm floorf. */
		float fu = s * PVR_LUXEL_INV;
		float fv = t * PVR_LUXEL_INV;

		ls0 = (int)fu;
		if ((float)ls0 > fu) ls0--;
		lt0 = (int)fv;
		if ((float)lt0 > fv) lt0--;

		ix = (int)((fu - (float)ls0) * 256.0f + 0.5f);
		iy = (int)((fv - (float)lt0) * 256.0f + 0.5f);
		if (ix < 0) ix = 0; else if (ix > 256) ix = 256;
		if (iy < 0) iy = 0; else if (iy > 256) iy = 256;
		rx = 256 - ix;
		ry = 256 - iy;

		ls1 = ls0 + 1;
		if (ls0 < 0) ls0 = 0; else if (ls0 >= smax) ls0 = smax - 1;
		if (ls1 < 0) ls1 = 0; else if (ls1 >= smax) ls1 = smax - 1;
		lt1 = lt0 + 1;
		if (lt0 < 0) lt0 = 0; else if (lt0 >= tmax) lt0 = tmax - 1;
		if (lt1 < 0) lt1 = 0; else if (lt1 >= tmax) lt1 = tmax - 1;

		o00 = (lt0 * smax + ls0) * lb;
		o10 = (lt0 * smax + ls1) * lb;
		o01 = (lt1 * smax + ls0) * lb;
		o11 = (lt1 * smax + ls1) * lb;
		w00 = rx * ry;
		w10 = ix * ry;
		w01 = rx * iy;
		w11 = ix * iy;

		for (maps = 0; maps < ctx->nmaps; maps++) {
			const byte *lm = surf->samples + (size_t)maps * size * lb;
			if (ctx->packed) {
				PVR_Luxel565(lm + o00, &r00, &g00, &b00);
				PVR_Luxel565(lm + o10, &r10, &g10, &b10);
				PVR_Luxel565(lm + o01, &r01, &g01, &b01);
				PVR_Luxel565(lm + o11, &r11, &g11, &b11);
			} else {
				r00 = lm[o00]; g00 = lm[o00 + 1]; b00 = lm[o00 + 2];
				r10 = lm[o10]; g10 = lm[o10 + 1]; b10 = lm[o10 + 2];
				r01 = lm[o01]; g01 = lm[o01 + 1]; b01 = lm[o01 + 2];
				r11 = lm[o11]; g11 = lm[o11 + 1]; b11 = lm[o11 + 2];
			}
			nr = (r00 * w00 + r10 * w10 + r01 * w01 + r11 * w11 + 32768) >> 16;
			ng = (g00 * w00 + g10 * w10 + g01 * w01 + g11 * w11 + 32768) >> 16;
			nb = (b00 * w00 + b10 * w10 + b01 * w01 + b11 * w11 + 32768) >> 16;
			racc += (int)(nr * ctx->scale[maps][0]);
			gacc += (int)(ng * ctx->scale[maps][1]);
			bacc += (int)(nb * ctx->scale[maps][2]);
		}
	} else {
		ls = (int)(s * PVR_LUXEL_INV); if (ls < 0) ls = 0; if (ls >= smax) ls = smax - 1;
		lt = (int)(t * PVR_LUXEL_INV); if (lt < 0) lt = 0; if (lt >= tmax) lt = tmax - 1;

		for (maps = 0; maps < ctx->nmaps; maps++) {
			const byte *lm = surf->samples +
				(size_t)(maps * size + lt * smax + ls) * lb;
			if (ctx->packed) {
				PVR_Luxel565(lm, &sr, &sg, &sb);
			} else {
				sr = lm[0]; sg = lm[1]; sb = lm[2];
			}
			racc += (int)(sr * ctx->scale[maps][0]);
			gacc += (int)(sg * ctx->scale[maps][1]);
			bacc += (int)(sb * ctx->scale[maps][2]);
		}
	}

	/* dynamic lights (rockets/explosions/muzzle flash), world surfaces only */
	if (ctx->dyn)
		PVR_AddDynamicLightsVertex(surf, v, &racc, &gacc, &bacc);

	{
		/* Intensity boost (r_intensity, vertex-light path only on PVR):
		 * GL bakes it into texels at upload; the PVR world is mostly
		 * VQ (no cheap per-texel rewrite), so it is folded into the
		 * vertex color instead -- MODULATE is linear, making this
		 * exactly equivalent. Clamped to >= 1 like R_BuildIntensityTable.
		 * Lightmap atlases and texture uploads ignore it. */
		float boost = ctx->boost;
		int m;
		int r, g, b;
		racc = (int)(racc * boost);
		gacc = (int)(gacc * boost);
		bacc = (int)(bacc * boost);
		/* Overbright (r_overbrightbits): GL scales world lighting at draw
		 * via RGB_SCALE; the PVR has no such stage, so fold it into the
		 * vertex accumulators like the intensity boost above. <1 behaves
		 * as 1 (off). Lightmap mode never reaches here (white base +
		 * atlas multiply), so nothing double-counts. */
		obb = ctx->obb;
		racc = (int)(racc * obb);
		gacc = (int)(gacc * obb);
		bacc = (int)(bacc * obb);
		/* jitlight saturation (Q2P): desaturate the accumulators
		 * before the proportional rescale, same order as
		 * R_BuildLightMap; default 1.0 is an exact no-op. */
		sat = ctx->sat;
		if (sat < 1.0f)
		{
			fgrey = racc * 0.33f + gacc * 0.34f + bacc * 0.33f;
			racc = (int)(racc * sat + fgrey * (1.0f - sat));
			gacc = (int)(gacc * sat + fgrey * (1.0f - sat));
			bacc = (int)(bacc * sat + fgrey * (1.0f - sat));
		}
		/* Rescale like R_BuildLightMap: keep 0..255, and if any
		 * channel overflows, scale all three proportionally so hue
		 * survives (a hard clamp blows highlights to white). */
		m = racc;
		if (gacc > m) m = gacc;
		if (bacc > m) m = bacc;
		if (m > PVR_CHANNEL_MAX)
		{
			/* Hoisted float rescale: 1 FDIV + 3 mults instead of 3
			 * unsigned-int divisions (SH-4 has no integer divide;
			 * each was a library call). ±1 LSB vs the integer path
			 * is invisible in a packed color. */
			float rscale = PVR_CHANNEL_MAXF / (float)m;
			r = (int)(racc * rscale);
			g = (int)(gacc * rscale);
			b = (int)(bacc * rscale);
		}
		else
		{
			r = (int)racc; g = (int)gacc; b = (int)bacc;
		}
		/* Minlight floor + gamma, same order as R_BuildLightMap. */
		return PVR_PackLightGamma(r, g, b, PVR_CHANNEL_MAX);
	}
}

/*--------------------------------------------------------------------------
 * PVR_EmitPoly -- transform + near-plane clip + emit a boundary-ring polygon.
 *
 * `p` is an LM_BuildPolygonFromSurface layout ring (no center vertex, no
 * duplicated closing vertex). The fast-path zig-zag strip (n verts instead
 * of 3*(n-2)) is only a valid triangulation for CONVEX rings, so concave
 * but fan-valid rings (fused L-shapes: valid GL_TRIANGLE_FAN from verts[0])
 * take the per-fan-triangle path instead. Subdivided warp polys (center
 * fan from R_SubdivideSurface) must go through PVR_EmitWaterPoly in
 * pvr_warp.c instead.
 *
 * Transforms each vertex to clip space against the XMTRX MVP, flags which are
 * in front of the near plane (w >= z), then: drop if none visible; fast-path
 * the all-visible case as a triangle strip over the fan (n verts, not
 * 3*(n-2)); near-clipped CONVEX rings clip those same zig-zag triangles
 * (keeping the interior diagonal stable as vertices cross the plane, so
 * Gouraud colors do not pop); concave rings (and strip_fast 0) clip the
 * per-fan-triangle path in clip space.
 * uu/vv = per-vertex texcoords, col = per-vertex ARGB colors (arrays >= numverts).
 *------------------------------------------------------------------------*/
static int
PVR_RingIsConvex(const glpoly_t *p, int n)
{
	float nx, ny, nz, ax, ay, az, bx, by, bz, ex1, ey1, ex2, ey2;
	float l1sq, l2sq, cr, sgn;
	float qx0, qy0, qx1, qy1, qx2, qy2;
	int i, drop;
	nx = 0.0f;
	ny = 0.0f;
	nz = 0.0f;
	for (i = 0; i < n; i++) {
		ax = GLPolyGetCoord(p, i, 0);
		ay = GLPolyGetCoord(p, i, 1);
		az = GLPolyGetCoord(p, i, 2);
		bx = GLPolyGetCoord(p, (i + 1) % n, 0);
		by = GLPolyGetCoord(p, (i + 1) % n, 1);
		bz = GLPolyGetCoord(p, (i + 1) % n, 2);
		nx += (ay - by) * (az + bz);
		ny += (az - bz) * (ax + bx);
		nz += (ax - bx) * (ay + by);
	}
	ax = (nx < 0.0f) ? -nx : nx;
	ay = (ny < 0.0f) ? -ny : ny;
	az = (nz < 0.0f) ? -nz : nz;
	drop = (ax >= ay && ax >= az) ? 0 : ((ay >= az) ? 1 : 2);
	sgn = 0.0f;
	for (i = 0; i < n; i++) {
		qx0 = GLPolyGetCoord(p, i, (drop + 1) % 3);
		qy0 = GLPolyGetCoord(p, i, (drop + 2) % 3);
		qx1 = GLPolyGetCoord(p, (i + 1) % n, (drop + 1) % 3);
		qy1 = GLPolyGetCoord(p, (i + 1) % n, (drop + 2) % 3);
		qx2 = GLPolyGetCoord(p, (i + 2) % n, (drop + 1) % 3);
		qy2 = GLPolyGetCoord(p, (i + 2) % n, (drop + 2) % 3);
		ex1 = qx1 - qx0;
		ey1 = qy1 - qy0;
		ex2 = qx2 - qx1;
		ey2 = qy2 - qy1;
		/* Degenerate corner (duplicated verts): squared-length test, no
		 * sqrtf needed on this once-per-poly cached path. 1e-24f is
		 * (1e-12f)^2, the old linear threshold squared. */
		l1sq = ex1 * ex1 + ey1 * ey1;
		l2sq = ex2 * ex2 + ey2 * ey2;
		if (l1sq < 1e-24f || l2sq < 1e-24f)
			continue;
		/* Raw cross product (same sign as the old normalized sin, since
		 * l1*l2 > 0 here). Exact == 0.0f skips only truly colinear
		 * corners (T-junction splits fused edges sit exactly on the
		 * edge: integer map coords are float-exact below 2^24). The old
		 * |sin| < 1e-9 deadband also swallowed shallow-but-real reflex
		 * notches and misclassified them convex, so the zig-zag strip
		 * emitted slivers outside the polygon. Anything even slightly
		 * reflex now takes the (correct) fan path instead. */
		cr = ex1 * ey2 - ey1 * ex2;
		if (cr == 0.0f)
			continue;
		if (sgn == 0.0f)
			sgn = (cr > 0.0f) ? 1.0f : -1.0f;
		else if ((cr > 0.0f && sgn < 0.0f) || (cr < 0.0f && sgn > 0.0f))
			return 0;
	}
	return 1;
}

/* Direct-source emit: callers with a glpoly_t can pass uu/vv NULL and let
 * the hot loops read the chosen UV pair (+du/dv) straight from the poly
 * vertex (uv_ofs = 3 world, 5 lightmap); col NULL means white. This skips
 * the per-poly gather copies for the white/lightmap/glow passes. */
static inline float PVR_PolyU(const glpoly_t *p, const float *uu,
			      int uv_ofs, float du, int i)
{
	return uu ? uu[i] : GLPolyGetCoord(p, i, uv_ofs) + du;
}

static inline float PVR_PolyV(const glpoly_t *p, const float *vv,
			      int uv_ofs, float dv, int i)
{
	return vv ? vv[i] : GLPolyGetCoord(p, i, uv_ofs + 1) + dv;
}

static inline uint32_t PVR_PolyC(const uint32_t *col, int i)
{
	return col ? col[i] : PVR_WHITE_ARGB;
}

void PVR_EmitPoly(glpoly_t *p, const float *uu, const float *vv,
		  const uint32_t *col, int uv_ofs, float du, float dv)
{
	shz_vec4_t clip[PVR_MAX_POLY_VERTS];
	int n = p->numverts;
	/* 64-bit mask: PVR_MAX_POLY_VERTS is 64, so 1u << i is UB for i >= 32 */
	uint64_t vismask = 0, allvis;
	int i, convex, use_strip;
	int lo, hi, emitted, m, a, b, c, tmp;
	int seq[PVR_MAX_POLY_VERTS];
	pvr_vertex_t *vp;
	uint32_t dr;
#if ENABLE_METRICS
	qboolean timing = false;
	uint64_t t0 = 0;
#endif

	if (n < PVR_MIN_POLY_VERTS)
		return;
	if (n > PVR_MAX_POLY_VERTS)
		n = PVR_MAX_POLY_VERTS;

#if ENABLE_METRICS
	timing = s_glow_timing && Metrics_Enabled();
	if (timing)
		t0 = (uint64_t)Sys_Microseconds();
#endif
	for (i = 0; i < n; i++) {
		clip[i] = shz_xmtrx_transform_vec4(shz_vec4_init(
			GLPolyGetCoord(p, i, 0), GLPolyGetCoord(p, i, 1),
			GLPolyGetCoord(p, i, 2), 1.0f));
		if (clip[i].w >= clip[i].z + PVR_NEAR_CLIP_EPSILON)
			vismask |= (1ull << i);
	}
#if ENABLE_METRICS
	if (timing)
		s_glow_xform_us += (uint64_t)Sys_Microseconds() - t0;
#endif

	if (vismask == 0)
		return;                        /* whole poly behind the near plane */

#if ENABLE_METRICS
	if (timing)
		t0 = (uint64_t)Sys_Microseconds();
#endif

	/* Lazy header flush (see PVR_ClipAndSubmitTriangle): the pending
	 * header goes out only now that this poly is known to emit, so
	 * callers must not flush before EmitPoly/Submit* (a dropped poly
	 * would leave header + zero verts and desync the TA stream). */
	PVR_FlushState();

	allvis = (n == 64) ? ~0ull : ((1ull << n) - 1);
	/* Convexity is static geometry: compute once, reuse every frame.
	 * The fast-path zig-zag strip is only valid for convex rings; the
	 * baker emits only fan-valid rings, so concave takes the clip path. */
	if (!(p->flags & POLY_CVX_VALID))
	{
		if (PVR_RingIsConvex(p, n))
			p->flags |= (POLY_CVX_VALID | POLY_CVX_CONVEX);
		else
			p->flags |= POLY_CVX_VALID;
	}
	convex = (p->flags & POLY_CVX_CONVEX) != 0;
	/* pvr_strip_fast 0 forces the fan path (GL_TRIANGLE_FAN parity) for
	 * every poly: diagnostic gate + safety net for any fused ring the
	 * convexity test above still lets through. NULL-guarded like the
	 * other pvr_* cvars (registration order). */
	use_strip = convex && (!pvr_strip_fast || pvr_strip_fast->value);
	if (vismask == allvis && use_strip) {
		PVR_LMMetricCount(&mid_stripfast, "R_StripFast", 1);
		/* fast path: one triangle STRIP over the convex fan (zig-zag order:
		 * 0, 1, n-1, 2, n-2, 3, ...) -- n verts, not 3*(n-2). */
		lo = 2;
		hi = n - 1;
		emitted = 0;
		dr = pvr_dr_addr;

#define EMITV(idx) do {                                                   \
			float invw;                                               \
			PVR_EMITV_INVW(clip[idx].w, invw);                         \
			dr ^= 32;                                                  \
			vp = (pvr_vertex_t *)(uintptr_t)dr;                        \
			vp->flags = (++emitted == n) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX; \
			vp->x = clip[idx].x * invw;                             \
			vp->y = clip[idx].y * invw;                             \
			vp->z = invw + pvr_depth_bias;                          \
			vp->u = PVR_PolyU(p, uu, uv_ofs, du, idx);            \
			vp->v = PVR_PolyV(p, vv, uv_ofs, dv, idx);            \
			vp->argb = PVR_PolyC(col, idx); vp->oargb = 0;           \
			pvr_dr_commit(vp);                                      \
		} while (0)

		EMITV(0);
		EMITV(1);
		while (lo <= hi) {
			EMITV(hi); hi--;
			if (lo <= hi) { EMITV(lo); lo++; }
		}
#undef EMITV
		pvr_dr_addr = dr;
	} else if (use_strip) {
		/* Near-clipped convex ring: clip the SAME zig-zag triangles the
		 * all-visible strip path draws above. Gouraud color is interpolated
		 * per triangle, so switching to the fan diagonal at the near plane
		 * made lighting pop/creep as the camera moved; clipping the strip's
		 * own triangles keeps the diagonal identical on both sides of the
		 * plane. Only convex rings reach here (concave rings stay on the
		 * fan-valid path below -- no ghost/overlap triangles). Strip
		 * triangle winding alternates: swap two verts on odd triangles so
		 * each standalone clip submit keeps the ring's winding. */
		PVR_LMMetricCount(&mid_stripfan, "R_StripFan", 1);
		m = 0;
		seq[m++] = 0;
		seq[m++] = 1;
		lo = 2;
		hi = n - 1;
		while (lo <= hi) {
			seq[m++] = hi; hi--;
			if (lo <= hi) { seq[m++] = lo; lo++; }
		}
		for (i = 0; i < n - 2; i++) {
			a = seq[i];
			b = seq[i + 1];
			c = seq[i + 2];
			if (i & 1) {
				tmp = b; b = c; c = tmp;
			}
			PVR_ClipAndSubmitTriangle(clip[a], clip[b], clip[c],
						  PVR_PolyU(p, uu, uv_ofs, du, a),
						  PVR_PolyV(p, vv, uv_ofs, dv, a),
						  PVR_PolyU(p, uu, uv_ofs, du, b),
						  PVR_PolyV(p, vv, uv_ofs, dv, b),
						  PVR_PolyU(p, uu, uv_ofs, du, c),
						  PVR_PolyV(p, vv, uv_ofs, dv, c),
						  PVR_PolyC(col, a),
						  PVR_PolyC(col, b),
						  PVR_PolyC(col, c));
		}
	} else {
		/* fan-triangle path: concave rings (including near-clipped), plus
		 * strip disabled via pvr_strip_fast. The baker only emits rings
		 * that are fan-valid from verts[0], so (0, i, i+1) tiles the
		 * polygon exactly. */
		PVR_LMMetricCount(&mid_stripfan, "R_StripFan", 1);
		for (i = 1; i < n - 1; i++)
			PVR_ClipAndSubmitTriangle(clip[0], clip[i], clip[i + 1],
						   PVR_PolyU(p, uu, uv_ofs, du, 0),
						   PVR_PolyV(p, vv, uv_ofs, dv, 0),
						   PVR_PolyU(p, uu, uv_ofs, du, i),
						   PVR_PolyV(p, vv, uv_ofs, dv, i),
						   PVR_PolyU(p, uu, uv_ofs, du, i + 1),
						   PVR_PolyV(p, vv, uv_ofs, dv, i + 1),
						   PVR_PolyC(col, 0),
						   PVR_PolyC(col, i),
						   PVR_PolyC(col, i + 1));
	}
#if ENABLE_METRICS
	if (timing)
		s_glow_emit_us += (uint64_t)Sys_Microseconds() - t0;
#endif
}

/* Fill a surface's per-vertex texcoords + lit colors, then emit each poly
 * (ear-clipped surfaces chain several triangles; single-fan surfaces
 * keep exactly one, unchanged path). */
static void PVR_SubmitLitPoly(msurface_t *surf)
{
	glpoly_t *p;
	pvr_lightctx_t lctx;

	/* Surface-uniform (styles/scales): init once, not per ear poly. */
	PVR_LightCtxInit(surf, &lctx);

	for (p = surf->polys; p; p = p->next)
	{
		uint32_t col[PVR_MAX_POLY_VERTS];
		int n = p->numverts, i;

		if (n > PVR_MAX_POLY_VERTS)
			n = PVR_MAX_POLY_VERTS;
		for (i = 0; i < n; i++) {
			float v[3];
			GLPolyDecodePos(p, i, v);
			col[i] = PVR_LightVertex(surf, v, &lctx);
		}
		PVR_EmitPoly(p, NULL, NULL, col, 3, 0.0f, 0.0f);
	}
}

/* Like PVR_SubmitLitPoly but with a surface alpha (translucent TR pass). */
static void PVR_SubmitLitPolyA(msurface_t *surf, float alpha)
{
	glpoly_t *p;
	pvr_lightctx_t lctx;
	uint32_t a = PVR_Alpha8(alpha);

	PVR_LightCtxInit(surf, &lctx);
	for (p = surf->polys; p; p = p->next)
	{
		uint32_t col[PVR_MAX_POLY_VERTS];
		int n = p->numverts, i;

		if (n > PVR_MAX_POLY_VERTS)
			n = PVR_MAX_POLY_VERTS;
		for (i = 0; i < n; i++) {
			float v[3];
			GLPolyDecodePos(p, i, v);
			col[i] = (PVR_LightVertex(surf, v, &lctx) & PVR_RGB_MASK) | (a << PVR_ALPHA_SHIFT);
		}
		PVR_EmitPoly(p, NULL, NULL, col, 3, 0.0f, 0.0f);
	}
}

/* Fill a surface's texcoords + WHITE vertex colors, then emit each poly.
 * lm_uv selects the set: 0 = world UVs (verts[3],[4], opaque base in
 * lightmap mode: framebuffer gets the raw texel) vs 1 = lightmap UVs
 * (verts[5],[6], baked by the shared LM_BuildPolygonFromSurface, for
 * the multiply pass). du/dv shift the lightmap UVs (dynamic-atlas
 * remap, 0 for static). UVs are read directly by PVR_EmitPoly; no
 * per-poly gather arrays. */
static void PVR_SubmitWhitePoly(msurface_t *surf, int lm_uv, float du, float dv)
{
	glpoly_t *p;

	for (p = surf->polys; p; p = p->next)
		PVR_EmitPoly(p, NULL, NULL, NULL, lm_uv ? 5 : 3, du, dv);
}

/* 1 when the frame renders world lighting via the lightmap pass (white
 * opaque polys + multiply pass); 0 for classic per-vertex colors. Set per
 * frame in R_DrawWorld_PVR from the cvar + atlas residency (OOM-safe). */
static int s_lightmap_pass;

/* The dynamic atlas (dlights + animated styles) is part of the multiply
 * pass: in vertex mode the base already carries both per-vertex, so
 * allocating/emitting it there would double the light. */
qboolean
PVR_StaticMultiplyActive(void)
{
	return (s_lightmap_pass != 0);
}

/* Dynamic-lit surfaces deferred to the second lightmap walk (bound to the
 * per-frame dynamic atlas). Bounded: extras fall back to static emit. */
static msurface_t *s_lm_dyn[PVR_LM_DYN_MAX];
static int s_lm_dyn_n;

/* Deferred per-entity lightmap/glow submit (PVR has no multitexture).
 * Brush entities (doors/platforms/buttons) are drawn directly in
 * PVR_DrawBrushModel, never entering image->texturechain, so the world
 * multiply/glow passes skip them (vertex-lit look, no glow). Recorded
 * here during the entity OP pass, submitted in the TR passes below with
 * each entity's MVP. Bounded: overflow falls back to vertex colors /
 * no glow for the extras (safe). Reset once per frame in
 * PVR_DrawEntitiesOnList (pvr_alias.c). */
#define PVR_LM_ENT_MAX 192
static entity_t *s_lm_ent_e[PVR_LM_ENT_MAX];
static msurface_t *s_lm_ent_s[PVR_LM_ENT_MAX];
/* Deferred submit mode per entry: 0 = glow-only candidacy (lit-verts
 * base), 1 = deferred static multiply (white base), 2 = deferred
 * dynamic multiply (white base, dynamic-atlas block allocated). */
static int s_lm_ent_mode[PVR_LM_ENT_MAX];
static int s_lm_ent_n;
/* Entity-multiply accounting (r_speeds 1, printed per frame below). */
#if ENABLE_METRICS
static int lm_c_edynhole, lm_c_eatlasmiss;
#endif

void
PVR_EntityLightmapsReset(void)
{
	s_lm_ent_n = 0;
}

/* Record one entity surface for the deferred TR passes. Mode 1/2 need a
 * white base (their multiply covers the lighting); mode 0 keeps lit
 * verts. Returns false when the bounded array is full: the caller must
 * fall back to lit verts (a white base with no deferred multiply would
 * stay fullbright). */
static qboolean
PVR_RecordEntitySurf(entity_t *e, msurface_t *s, int mode)
{
	if (s_lm_ent_n >= PVR_LM_ENT_MAX)
		return false;
	s_lm_ent_e[s_lm_ent_n] = e;
	s_lm_ent_s[s_lm_ent_n] = s;
	s_lm_ent_mode[s_lm_ent_n] = mode;
	s_lm_ent_n++;
	return true;
}

/* Multiply mode for one entity surface, mirroring the world base
 * decision (white verts + deferred multiply vs immediate lit verts).
 * Dynamic-lit surfaces go through the per-frame dynamic atlas
 * (per-luxel, like the GL build and the world pass) instead of
 * per-vertex colors: vertex dynamics on a low-vert door light the
 * whole surface instead of a pool of light. Translucent entities stay
 * single-textured like the GL build. */
static int
PVR_EntityLightMode(entity_t *e, msurface_t *s)
{
	if (!s_lightmap_pass)
		return 0;
	/* Record capacity first: a mode 1/2 without a deferred record would
	 * leave a white base unlit, and AllocDynamic below would bake a
	 * block nobody samples. Mode 0 (lit verts) is the fallback. */
	if (s_lm_ent_n >= PVR_LM_ENT_MAX)
		return 0;
	if (e->flags & RF_TRANSLUCENT)
		return 0;
	if (s->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66))
		return 0;
	if (!PVR_LightmapImage(s->lightmaptexturenum))
		return 0;
	/* Dynamic atlas: animated styles in modes 1+2 (flicker must keep
	 * animating), live dlights Q2-bake only (== 1); in Q3 mode (2) the
	 * blob + vertex paths own dlights. Mode 0 freezes both. */
	if (r_dynamic && r_dynamic->value &&
	    !(r_fullbright && r_fullbright->value) &&
	    ((s->dlightframe == r_dlightframecount && r_dynamic->value == 1) ||
	     LM_StyleMoved(s)))
	{
		return PVR_LM_AllocDynamic(s) ? 2 : 0;
	}
	return 1;
}

/* Lightmap multiply pass (pvr_lightmaps == 1 with resident atlases):
 * re-emits the opaque lit polys against their atlas in the TR list -- the GL
 * non-multitexture R_BlendLightmaps path (GL_ZERO, GL_SRC_COLOR) commuted to
 * KOS-supported factors: (DST_COLOR, ZERO) yields the identical
 * src*dst product. Depth-tested GEQUAL against the opaque depth, no write
 * (TR default); the TR autosort only orders translucents among themselves,
 * the framebuffer already holds the opaque world. Warp/sky/translucent
 * surfaces never reach here (the loader only baked lit surfaces; skipped
 * defensively anyway). Brush-model entities are multiplied in
 * PVR_DrawEntityLightmaps (deferred entries recorded during the entity
 * OP pass, static and dynamic alike).
 *
 * ORDERING (TA OP->TR->PT is strict, reopening a finished list is dropped):
 * R_DrawWorld_PVR emits the opaque base only and calls
 * PVR_WorldLightmapsBegin (resets the dynamic allocator, no list opened).
 * PVR_DrawWorldLightmaps runs later, after every OP submit (world base,
 * viewmodel, entities opaque), so opening TR here is safe. Splitting begin
 * (pre-entities, for dynamic block allocation during the entity OP pass)
 * from submit (post-entities) is what keeps the ordering legal. */
void PVR_WorldLightmapsBegin(void)
{
	s_lm_dyn_n = 0;
	PVR_LM_BeginDynamic();
}

/* Hot counters for the lightmap multiply (per-surface callsites):
 * resolved once, counted by id (same FindMetric-scan issue as alias). */
static int mid_worldverts = -1;
static int mid_glowverts = -1;
#if ENABLE_METRICS
static int mid_glowimgs = -1;
#endif

static void
PVR_LMMetricCount(int *id, const char *name, uint64_t n)
{
	if (*id < 0)
		*id = Metrics_CounterId(name);
	Metrics_CountById(*id, n);
}

/* Intended verts over a whole surface poly chain (ear-clipped surfaces
 * chain several triangles; counting only the head poly undercounts every
 * LM/world denominator). Per-poly cap matches PVR_EmitPoly emission. */
static int
PVR_SurfaceVertCount(glpoly_t *p)
{
	int total = 0;

	for (; p; p = p->next)
	{
		int nv = p->numverts;
		if (nv > PVR_MAX_POLY_VERTS)
			nv = PVR_MAX_POLY_VERTS;
		if (nv > 0)
			total += nv;
	}
	return total;
}

/* Intended verts submitted by the opaque world base (warp subdivisions
 * excluded: PVR_DrawWaterSurface re-emits its own mesh). */
static void
PVR_WorldVertCount(glpoly_t *p)
{
	int nv = PVR_SurfaceVertCount(p);
	if (nv > 0)
		PVR_LMMetricCount(&mid_worldverts, "R_WorldVerts", nv);
}

void PVR_DrawWorldLightmaps(void)
{
	int i;
	int tr_open = 0;
	image_t *img;
	msurface_t *s;
	/* Per-frame multiply accounting (r_speeds 1): every skip branch is
	 * counted, so a session log shows exactly why surfaces stay white
	 * (no atlas? no VRAM? no pass? dynamic hole?) instead of guessing. */
#if ENABLE_METRICS
	static int lm_c_static, lm_c_dyndef, lm_c_lmnull, lm_c_novram,
		lm_c_nopass, lm_c_dynemit, lm_c_dynhole;

	lm_c_static = lm_c_dyndef = lm_c_lmnull = lm_c_novram =
		lm_c_nopass = lm_c_dynemit = lm_c_dynhole = 0;
#endif

	/* NOTE: s_lm_dyn_n / dynamic allocator were reset in
	 * PVR_WorldLightmapsBegin (pre-entities); entity dynamic blocks
	 * allocated during the entity OP pass are already in the atlas.
	 * Do NOT reset here or they would be lost. World dynamic
	 * surfaces were deferred by the world walk? No: the world walk
	 * ran before Begin, so allocate world dynamics here. Entity
	 * dynamics were allocated during the entity pass (PVR_EntityLightMode
	 * -> PVR_LM_AllocDynamic) after Begin, and are uploaded in
	 * PVR_DrawEntityLightmaps. Both share the same per-frame atlas. */

	/* GL parity (gl_lightmap.c uploads LINEAR regardless of r_texturemode):
	 * force bilinear for the multiply pass, restore the user pref below. */
	PVR_SetFilter(PVR_FILTER_BILINEAR);

	/* World-space pass: never depend on caller matrix state (a leaked
	 * entity MVP would displace the whole multiply, like the glow bug
	 * in dccd1088 -- the base was emitted under the world MVP but this
	 * pass runs after the entity OP pass). */
	PVR_RestoreWorldMatrix();

	/* Same HW culling as the opaque base (R_DrawPVRChains): the multiply
	 * re-emits the base polys, so it must cover exactly the base pixels.
	 * Under NONE it would also draw tris the base culled (concave-fan
	 * ghosts), painting lightmap where no base texel exists. Restored
	 * to NONE below (glow/alpha/translucent passes stay double-sided). */
	PVR_SetCulling(PVR_WorldCullMode());

	for (i = 0, img = r_images; i < numr_images; i++, img++) {
		if (!img->registration_sequence || !img->texturechain)
			continue;
		for (s = img->texturechain; s; s = s->texturechain) {
			s->entity = NULL;	/* world owner: identity transform */
			image_t *lm;
			if (s->flags & SURF_SKIP_MASK)
				continue;
			if (s->flags & SURF_DRAWTURB)
				continue;
			if (s->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66))
				continue;
			if (!s->polys)
				continue;
			/* Dynamic atlas: animated styles in modes 1+2 (flicker must
			 * keep animating), live dlights Q2-bake only (== 1); in
			 * Q3 mode (2) the blob + vertex paths own dlights. Mode 0
			 * freezes both. Full atlas / dead dynamic state falls back
			 * to static. Off in fullbright (GL parity: R_BlendLightmaps
			 * returns early, flat world stays flat). */
			if (r_dynamic && r_dynamic->value &&
			    !(r_fullbright && r_fullbright->value) &&
			    ((s->dlightframe == r_dlightframecount && r_dynamic->value == 1) ||
			     LM_StyleMoved(s)) &&
			    s_lm_dyn_n < PVR_LM_DYN_MAX &&
			    PVR_LM_AllocDynamic(s))
			{
				s_lm_dyn[s_lm_dyn_n++] = s;
#if ENABLE_METRICS
				lm_c_dyndef++;
#endif
				continue;
			}
			lm = PVR_LightmapImage(s->lightmaptexturenum);
			if (!lm)
			{
#if ENABLE_METRICS
				lm_c_lmnull++;
#endif
				continue;          /* unbaked (OOM fallback path) */
			}
			if (!lm->pvr_vram)
			{
#if ENABLE_METRICS
				lm_c_novram++;
#endif
				continue;          /* atlas lost VRAM mid-game */
			}
			if (!s_lightmap_pass)
			{
#if ENABLE_METRICS
				lm_c_nopass++;
#endif
				continue;      /* no static multiply (fullbright/
						  fulldark/unresident): the base is
						  already covered by vertex colors,
						  dynamics still go below */
			}
			/* Post-OP pass (called after every OP submit): opening TR
			 * here is safe. Kept lazy so a map with no static
			 * multiply leaves the list state untouched. */
			if (!tr_open) {
				PVR_ListBegin(PVR_LIST_TR_POLY);
				PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ZERO);      /* dst *= lm */
				PVR_SetTexEnv(PVR_GL_MODULATE);             /* white * lightmap */
				PVR_SetWrap(PVR_WRAP_CLAMP);                    /* 0..1 atlas UVs */
				tr_open = 1;
			}
			PVR_BindTexture(lm);
#if ENABLE_METRICS
			lm_c_static++;
#endif
			PVR_SubmitWhitePoly(s, 1, 0.0f, 0.0f);
		}
	}

	/* Dynamic-lit polys: same white verts, UVs remapped from the static
	 * block to this frame's dynamic block (pure 128-space offset). */
	PVR_LM_UploadDynamic();
	if (s_lm_dyn_n > 0)
	{
		image_t *dyn = PVR_LM_DynamicImage();
		if (!dyn)
		{
			int k;

#if ENABLE_METRICS
			lm_c_dynhole += s_lm_dyn_n; /* deferred but no dyn atlas */
#endif
			/* Static fallback instead of white bases: multiply by
			 * the baked static block (dynamics lost this frame,
			 * lighting/brightness preserved). */
			for (k = 0; k < s_lm_dyn_n; k++)
			{
				image_t *lm;

				s = s_lm_dyn[k];
				if (!s->polys)
					continue;
				lm = PVR_LightmapImage(s->lightmaptexturenum);
				if (!lm || !lm->pvr_vram)
					continue;
				if (!tr_open) {
					PVR_ListBegin(PVR_LIST_TR_POLY);
					PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ZERO);
					PVR_SetTexEnv(PVR_GL_MODULATE);
					PVR_SetWrap(PVR_WRAP_CLAMP);
					tr_open = 1;
				}
				PVR_BindTexture(lm);
#if ENABLE_METRICS
				lm_c_static++;
#endif
				PVR_SubmitWhitePoly(s, 1, 0.0f, 0.0f);
			}
		}
		else
		{
			int k;
			if (!tr_open) {
				PVR_ListBegin(PVR_LIST_TR_POLY);
				PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ZERO);
				PVR_SetTexEnv(PVR_GL_MODULATE);
				PVR_SetWrap(PVR_WRAP_CLAMP);
				tr_open = 1;
			}
			PVR_BindTexture(dyn);
			for (k = 0; k < s_lm_dyn_n; k++)
			{
				s = s_lm_dyn[k];
				float du = (float)(s->dlight_s - s->light_s) *
					PVR_LM_BLOCK_UV_INV;
				float dv = (float)(s->dlight_t - s->light_t) *
					PVR_LM_BLOCK_UV_INV;
				if (s->polys)
				{
#if ENABLE_METRICS
					lm_c_dynemit++;
#endif
					PVR_SubmitWhitePoly(s, 1, du, dv);
				}
			}
		}
	}

	PVR_SetCulling(PVR_CULLING_NONE);      /* restore double-sided default */
	PVR_ApplyTextureMode();            /* restore user pref */

#if ENABLE_METRICS
	if (r_speeds && r_speeds->value)
		Com_Printf("lmap: pass %d atl %d static %d dyndef %d dynemit %d dynhole %d lmnull %d novram %d nopass %d ent %d vram %u/%u\n",
			s_lightmap_pass, PVR_LightmapAtlasCount(), lm_c_static,
			lm_c_dyndef, lm_c_dynemit, lm_c_dynhole, lm_c_lmnull,
			lm_c_novram, lm_c_nopass, s_lm_ent_n,
			(unsigned)pvr_mem_available(),
			(unsigned)PVR_VramTrackedBytes());
#endif
}

/* Q3 projected dlight blob for r_dynamic == 2 (PVR): per-pixel pools
 * over the static multiply, same projection as the GL R_RenderDlightsQ3
 * (planar basis from the plane normal, inverse-square ***dlight*** blob).
 * Blend follows r_dlight_q3_blend like the GL pass: 0 = DST_COLOR,ONE,
 * 1 = SRC_ALPHA,ONE global (vertex alpha = modulate x r_dlight_gain),
 * 2 = per-light Q3 (additive: ONE,ONE, gain premultiplied in RGB).
 * Whole-fan emit via PVR_EmitPoly (TA strip discipline + near-clip stay
 * in the proven path); CLAMP makes out-of-blob verts sample the dark
 * border instead of tiling. Vertex dlights stay on underneath (the PVR
 * base is vertex-lit), so the blob gain is halved to avoid double-hot
 * centers. */
#define PVR_DLIGHTQ3_GAIN 0.5f

/* Blend selector mirror of the GL Q3 pass (r_dlight_q3_blend):
 * 0 = DST_COLOR,ONE; 1 = SRC_ALPHA,ONE global; 2 = per-light Q3
 * (additive: ONE,ONE). r_dlight_gain scales mode 1 (vertex alpha)
 * and mode-2 additive pools (premultiplied RGB), like the GL fill. */
static int
PVR_DlightQ3Blend(int q3blend, const dlight_t *dl)
{
	if (q3blend == 1)
	{
		return 1;
	}
	if (q3blend == 2 && dl->additive)
	{
		return 2;
	}
	return 0;
}

static void
PVR_DlightQ3ApplyBlend(int mode, int *cur)
{
	if (mode == *cur)
	{
		return;
	}
	if (mode == 1)
	{
		PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE);
	}
	else if (mode == 2)
	{
		PVR_SetBlend(PVR_GL_ONE, PVR_GL_ONE);
	}
	else
	{
		PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ONE);
	}
	*cur = mode;
	/* No flush here: the caller has already bound the dlight texture
	 * when opening the pass, and PVR_EmitPoly flushes lazily on the
	 * first emitted poly (never a header carrying the previous texture
	 * with zero vertices). */
}

void
PVR_DrawDlightsQ3(void)
{
	int i, lnum, limit, j, n, bi;
	image_t *img;
	image_t *bimg;
	msurface_t *s;
	msurface_t *bs;
	entity_t *e;
	entity_t *last_e = NULL;
	entity_t *be;
	const model_t *bm;
	cplane_t *pplane;
	dlight_t *dl;
	glpoly_t *p;
	vec3_t planeU, planeV, ref, dist, dlorigin;
	vec3_t forward, right, up, tmp;
	vec3_t bmins, bmaxs, borg, bforward, bright, bup, btmp;
	float bdot;
	float radius, scale, side, perp, modulate, len, inv;
	const float *fcol;
	float fr, fg, fb;
	float uu[PVR_MAX_POLY_VERTS], vv[PVR_MAX_POLY_VERTS];
	uint32_t col[PVR_MAX_POLY_VERTS];
	byte vclip[PVR_MAX_POLY_VERTS];
	uint64_t andbits;
	vec3_t pvert;
	float gain, alpha = 1.0f;
	int tr_open = 0;
	int blend_cur = -1;
	int bmode = 0;
	unsigned r, g, b, a;
	qboolean backface;
	qboolean rotated = false;
	int clip;
	int q3blend;
	float dl_radius[MAX_DLIGHTS];
	float dl_scale[MAX_DLIGHTS];
	float dl_fcol[MAX_DLIGHTS][3];
	int dl_bmode[MAX_DLIGHTS];
	byte dl_valid[MAX_DLIGHTS];

	if (!r_dynamic || r_dynamic->value != 2)
		return;
	if (!r_worldmodel || !r_worldmodel->lightdata)
		return;
	if (r_fullbright && r_fullbright->value)
		return;
	if (!r_dlighttexture || !r_dlighttexture->pvr_vram)
		return;
	if (r_newrefdef.num_dlights <= 0)
		return;
	if (r_dlight_marked <= 0)
		return;

	limit = R_DlightWorldLimit();
	gain = (r_dlight_gain) ? r_dlight_gain->value : 1.0f;

	/* Per-light invariants hoisted out of the surface/vertex loops: the
	 * reciprocal, color scale and blend mode were recomputed for every
	 * marked surface/light pair. */
	q3blend = r_dlight_q3_blend ? (int)r_dlight_q3_blend->value : 0;
	for (i = 0; i < limit && i < r_newrefdef.num_dlights; i++)
	{
		dl = &r_newrefdef.dlights[i];
		if (dl->intensity < 1.0f)
		{
			dl_valid[i] = 0;
			continue;
		}
		dl_valid[i] = 1;
		radius = dl->intensity;
		dl_radius[i] = radius;
		/* FSRRA + 1 Newton step: radius >= 1.0 above, never zero. */
		scale = shz_invf_fsrra(radius);
		scale = scale * (2.0f - radius * scale);
		dl_scale[i] = scale;
		dl_fcol[i][0] = dl->color[0] * 255.0f * PVR_DLIGHTQ3_GAIN;
		dl_fcol[i][1] = dl->color[1] * 255.0f * PVR_DLIGHTQ3_GAIN;
		dl_fcol[i][2] = dl->color[2] * 255.0f * PVR_DLIGHTQ3_GAIN;
		dl_bmode[i] = PVR_DlightQ3Blend(q3blend, dl);
	}

	/* World-space pass: never depend on caller matrix state. */
	PVR_RestoreWorldMatrix();
	PVR_SetFilter(PVR_FILTER_BILINEAR);

	for (i = 0, img = r_images; i < numr_images; i++, img++)
	{
		if (!img->registration_sequence || !img->texturechain)
			continue;
		for (s = img->texturechain; s; s = s->texturechain)
		{
			s->entity = NULL;	/* world owner: identity transform */
			if (s->flags & SURF_SKIP_MASK)
				continue;
			if (s->flags & SURF_DRAWTURB)
				continue;
			if (s->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66))
				continue;
			if (!s->polys)
				continue;
			if (s->dlightframe != r_dlightframecount)
				continue;

			VectorSet(ref, 0.0f, 0.0f, 1.0f);
			if (s->plane->normal[2] > 0.9f ||
			    s->plane->normal[2] < -0.9f)
			{
				ref[0] = 1.0f;
				ref[2] = 0.0f;
			}
			CrossProduct(s->plane->normal, ref, planeU);
			len = DotProduct(planeU, planeU);
			if (len < 1e-12f)
				continue;
			/* FSRRA + 1 Newton step (cf. VectorNormalize in shared.c):
			 * len holds the squared length (> 1e-12 above). */
			inv = shz_inv_sqrtf(len);
			len = inv * (3.0f - len * inv * inv) * 0.5f;
			VectorScale(planeU, len, planeU);
			CrossProduct(s->plane->normal, planeU, planeV);

			for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++)
			{
				if (lnum >= limit)
					break;
				if (!(s->dlightbits & (1u << lnum)))
					continue;
				if (!dl_valid[lnum])
					continue;

				dl = &r_newrefdef.dlights[lnum];
				radius = dl_radius[lnum];
				scale = dl_scale[lnum];
				bmode = dl_bmode[lnum];
				fcol = dl_fcol[lnum];

				VectorCopy(dl->origin, dlorigin);

				for (p = s->polys; p; p = p->chain)
				{
					n = p->numverts;
					if (n > PVR_MAX_POLY_VERTS)
						n = PVR_MAX_POLY_VERTS;
					if (n < PVR_MIN_POLY_VERTS)
						continue;

					andbits = ~0ull;
					for (j = 0; j < n; j++)
					{
						GLPolyDecodePos(p, j, pvert);
						VectorSubtract(dlorigin, pvert, dist);
						uu[j] = 0.5f + DotProduct(dist, planeU) * scale;
						vv[j] = 0.5f + DotProduct(dist, planeV) * scale;

						side = DotProduct(dist, s->plane->normal);
						backface = (s->flags & SURF_PLANEBACK) ?
							(side > 0.0f) : (side < 0.0f);

						clip = 0;
						modulate = 0.0f;
						if (backface)
						{
							clip = 63;
						}
						else
						{
							if (uu[j] < 0.0f)
								clip |= 1;
							else if (uu[j] > 1.0f)
								clip |= 2;
							if (vv[j] < 0.0f)
								clip |= 4;
							else if (vv[j] > 1.0f)
								clip |= 8;

							perp = (side < 0.0f) ? -side : side;
							if (perp > radius)
							{
								clip |= 16;
							}
							else if (perp < radius * 0.5f)
							{
								modulate = 1.0f;
							}
							else
							{
								modulate = 2.0f * (radius - perp) * scale;
							}
						}

						if (bmode == 1)
						{
							alpha = modulate * gain;

							if (alpha > 1.0f)
							{
								alpha = 1.0f;
							}
							fr = fcol[0];
							fg = fcol[1];
							fb = fcol[2];
						}
						else if (bmode == 2)
						{
							fr = fcol[0] * modulate * gain;
							fg = fcol[1] * modulate * gain;
							fb = fcol[2] * modulate * gain;
						}
						else
						{
							fr = fcol[0] * modulate;
							fg = fcol[1] * modulate;
							fb = fcol[2] * modulate;
						}
						if (fr < 0.0f)
							fr = 0.0f;
						else if (fr > 255.0f)
							fr = 255.0f;
						if (fg < 0.0f)
							fg = 0.0f;
						else if (fg > 255.0f)
							fg = 255.0f;
						if (fb < 0.0f)
							fb = 0.0f;
						else if (fb > 255.0f)
							fb = 255.0f;
						r = (unsigned)fr;
						g = (unsigned)fg;
						b = (unsigned)fb;
						if (bmode == 1)
						{
							a = (unsigned)(alpha * 255.0f);
						}
						else
						{
							a = 255u;
						}
						col[j] = PVR_PackARGB(a, r, g, b);
						vclip[j] = (byte)clip;
						andbits &= (uint64_t)vclip[j];
					}

					if (andbits)
						continue;	/* whole fan outside the blob */
					if (!tr_open)
					{
						PVR_ListBegin(PVR_LIST_TR_POLY);
						PVR_SetTexEnv(PVR_GL_MODULATE);
						PVR_SetWrap(PVR_WRAP_CLAMP);
						PVR_BindTexture(r_dlighttexture);
						tr_open = 1;
					}
					PVR_DlightQ3ApplyBlend(bmode, &blend_cur);
					PVR_EmitPoly(p, uu, vv, col, 0, 0.0f, 0.0f);
				}
			}
		}
	}

	/* Brush entities (doors/platforms/buttons): walk the visible brush
	 * models directly instead of the deferred lightmap array, whose
	 * 192-entry cap would drop the Q3 blob for later/smaller brush
	 * entities (e.g. an elevator after many doors/buttons are visible).
	 * Same blob under the entity MVP (light folded to model space like
	 * PVR_AddDynamicLightsVertex). Skip translucent and warp surfaces
	 * (GL parity: single-textured base). */
	if (r_drawentities && r_drawentities->value)
	{
		for (i = 0; i < r_newrefdef.num_entities; i++)
		{
			be = &r_newrefdef.entities[i];
			if (be->flags & (RF_BEAM | RF_TRANSLUCENT |
				RF_VIEWERMODEL | RF_WEAPONMODEL))
				continue;
			bm = be->model;
			if (!bm || bm->type != mod_brush || bm->nummodelsurfaces == 0)
				continue;

			if (be->angles[0] || be->angles[1] || be->angles[2])
			{
				for (bi = 0; bi < 3; bi++)
				{
					bmins[bi] = be->origin[bi] - bm->radius;
					bmaxs[bi] = be->origin[bi] + bm->radius;
				}
			}
			else
			{
				VectorAdd(be->origin, bm->mins, bmins);
				VectorAdd(be->origin, bm->maxs, bmaxs);
			}
			if (r_cull->value && R_CullBox(bmins, bmaxs, frustum))
				continue;

			VectorSubtract(r_origin, be->origin, borg);
			if (be->angles[0] || be->angles[1] || be->angles[2])
			{
				AngleVectors(be->angles, bforward, bright, bup);
				VectorCopy(borg, btmp);
				borg[0] = DotProduct(btmp, bforward);
				borg[1] = -DotProduct(btmp, bright);
				borg[2] = DotProduct(btmp, bup);
			}

			bs = &bm->surfaces[bm->firstmodelsurface];
			for (bi = 0; bi < bm->nummodelsurfaces; bi++, bs++)
			{
				if (!bs->polys)
					continue;
				if (bs->dlightframe != r_dlightframecount)
					continue;
				if (bs->flags & SURF_DRAWTURB)
					continue;
				if (bs->texinfo->flags &
					(SURF_SKY | SURF_TRANS33 | SURF_TRANS66 | SURF_WARP))
					continue;

				pplane = bs->plane;
				bdot = DotProduct(borg, pplane->normal) - pplane->dist;
				if (!(((bs->flags & SURF_PLANEBACK) && (bdot < -BACKFACE_EPSILON)) ||
				      (!(bs->flags & SURF_PLANEBACK) && (bdot > BACKFACE_EPSILON))))
					continue;

				/* Same texture gate as PVR_DrawBrushModel: never draw a
				 * blob over a base surface that was skipped (OOM). */
				bimg = R_TextureAnimation(be, bs->texinfo);
				if (!bimg || !bimg->pvr_vram)
					continue;

				e = be;
				s = bs;

				if (e != last_e)
				{
					rotated = false;
					if (e->angles[0] || e->angles[1] || e->angles[2])
					{
						rotated = true;
						AngleVectors(e->angles, forward, right, up);
					}

					/* Entity MVP once per entity: EmitPoly/clipper
					 * never change XMTRX. */
					PVR_SetupBrushMatrices(e);
					last_e = e;
				}

				VectorSet(ref, 0.0f, 0.0f, 1.0f);
				if (s->plane->normal[2] > 0.9f ||
				    s->plane->normal[2] < -0.9f)
				{
					ref[0] = 1.0f;
					ref[2] = 0.0f;
				}
				CrossProduct(s->plane->normal, ref, planeU);
				len = DotProduct(planeU, planeU);
				if (len < 1e-12f)
					continue;
				/* FSRRA + 1 Newton step (cf. VectorNormalize in shared.c):
				 * len holds the squared length (> 1e-12 above). */
				inv = shz_inv_sqrtf(len);
				len = inv * (3.0f - len * inv * inv) * 0.5f;
				VectorScale(planeU, len, planeU);
				CrossProduct(s->plane->normal, planeU, planeV);

				for (lnum = 0; lnum < r_newrefdef.num_dlights; lnum++)
				{
					if (lnum >= limit)
						break;
					if (!(s->dlightbits & (1u << lnum)))
						continue;
					if (!dl_valid[lnum])
						continue;

					dl = &r_newrefdef.dlights[lnum];
					radius = dl_radius[lnum];
					scale = dl_scale[lnum];
					bmode = dl_bmode[lnum];
					fcol = dl_fcol[lnum];

					VectorSubtract(dl->origin, e->origin, dlorigin);
					if (rotated)
					{
						VectorCopy(dlorigin, tmp);
						dlorigin[0] = DotProduct(tmp, forward);
						dlorigin[1] = -DotProduct(tmp, right);
						dlorigin[2] = DotProduct(tmp, up);
					}

					for (p = s->polys; p; p = p->chain)
					{
						n = p->numverts;
						if (n > PVR_MAX_POLY_VERTS)
							n = PVR_MAX_POLY_VERTS;
						if (n < PVR_MIN_POLY_VERTS)
							continue;

						andbits = ~0ull;
						for (j = 0; j < n; j++)
						{
							GLPolyDecodePos(p, j, pvert);
							VectorSubtract(dlorigin, pvert, dist);
							uu[j] = 0.5f + DotProduct(dist, planeU) * scale;
							vv[j] = 0.5f + DotProduct(dist, planeV) * scale;

							side = DotProduct(dist, s->plane->normal);
							backface = (s->flags & SURF_PLANEBACK) ?
								(side > 0.0f) : (side < 0.0f);

							clip = 0;
							modulate = 0.0f;
							if (backface)
							{
								clip = 63;
							}
							else
							{
								if (uu[j] < 0.0f)
									clip |= 1;
								else if (uu[j] > 1.0f)
									clip |= 2;
								if (vv[j] < 0.0f)
									clip |= 4;
								else if (vv[j] > 1.0f)
									clip |= 8;

								perp = (side < 0.0f) ? -side : side;
								if (perp > radius)
								{
									clip |= 16;
								}
								else if (perp < radius * 0.5f)
								{
									modulate = 1.0f;
								}
								else
								{
									modulate = 2.0f * (radius - perp) * scale;
								}
							}

							if (bmode == 1)
							{
								alpha = modulate * gain;

								if (alpha > 1.0f)
								{
									alpha = 1.0f;
								}
								fr = fcol[0];
								fg = fcol[1];
								fb = fcol[2];
							}
							else if (bmode == 2)
							{
								fr = fcol[0] * modulate * gain;
								fg = fcol[1] * modulate * gain;
								fb = fcol[2] * modulate * gain;
							}
							else
							{
								fr = fcol[0] * modulate;
								fg = fcol[1] * modulate;
								fb = fcol[2] * modulate;
							}
							if (fr < 0.0f)
								fr = 0.0f;
							else if (fr > 255.0f)
								fr = 255.0f;
							if (fg < 0.0f)
								fg = 0.0f;
							else if (fg > 255.0f)
								fg = 255.0f;
							if (fb < 0.0f)
								fb = 0.0f;
							else if (fb > 255.0f)
								fb = 255.0f;
							r = (unsigned)fr;
							g = (unsigned)fg;
							b = (unsigned)fb;
							if (bmode == 1)
							{
								a = (unsigned)(alpha * 255.0f);
							}
							else
							{
								a = 255u;
							}
							col[j] = PVR_PackARGB(a, r, g, b);
							vclip[j] = (byte)clip;
							andbits &= (uint64_t)vclip[j];
						}

						if (andbits)
							continue;	/* whole fan outside the blob */
						if (!tr_open)
						{
							PVR_ListBegin(PVR_LIST_TR_POLY);
							PVR_SetTexEnv(PVR_GL_MODULATE);
							PVR_SetWrap(PVR_WRAP_CLAMP);
							PVR_BindTexture(r_dlighttexture);
							tr_open = 1;
						}
						PVR_DlightQ3ApplyBlend(bmode, &blend_cur);
						PVR_EmitPoly(p, uu, vv, col, 0, 0.0f, 0.0f);
					}
				}
			}
		}
	}

	if (last_e)
		PVR_RestoreWorldMatrix();

	PVR_ApplyTextureMode();            /* restore user pref */
}

/* Fill a surface's texcoords + full-bright WHITE colors, then emit each
 * poly. Used by the additive glow pass (mirrors the gl_surf.c glow pass):
 * no lightmap term, so the glow is independent of the scene lighting. */
static void PVR_SubmitGlowPoly(msurface_t *surf)
{
	glpoly_t *p;
	int n;
#if ENABLE_METRICS
	qboolean timing = false;
#endif

#if ENABLE_METRICS
	timing = Metrics_Enabled();
#endif
	for (p = surf->polys; p; p = p->next)
	{
		n = p->numverts;
		if (n > PVR_MAX_POLY_VERTS)
			n = PVR_MAX_POLY_VERTS;
		PVR_LMMetricCount(&mid_glowverts, "R_GlowVertsW", n);
#if ENABLE_METRICS
		s_glow_timing = timing;
#endif
		PVR_EmitPoly(p, NULL, NULL, NULL, 3, 0.0f, 0.0f);
#if ENABLE_METRICS
		s_glow_timing = false;
#endif
	}
}

/*
 * Deferred entity lightmap multiply (doors/platforms/buttons): same
 * DST_COLOR/ZERO product as the world pass, one entity MVP per entry.
 * Called from the frame driver after the entity OP pass (TR-safe); the
 * world multiply already ran, order between the two products is
 * irrelevant (commutative, depth-tested, no write).
 */
void
PVR_DrawEntityLightmaps(void)
{
	int k, tr_open = 0;
	int need_dyn = 0;
	entity_t *last_e = NULL;	/* entity MVP hoist: entries from one
					 * brush entity are contiguous, so the
					 * translate + 3 rotates run once per
					 * entity, not once per surface.
					 * XMTRX is untouched between entries
					 * (emit only reads it), so caching
					 * by pointer is exact. */

	/* Same GL parity as the world multiply above: lightmaps stay bilinear. */
	PVR_SetFilter(PVR_FILTER_BILINEAR);

	/* Same HW culling as the entity opaque base (PVR_DrawBrushModel runs
	 * under PVR_WorldCullMode): the deferred multiply must cover exactly
	 * the base pixels, never the tris the base culled. Restored below. */
	PVR_SetCulling(PVR_WorldCullMode());

	/* Dynamic entries need their blocks in this frame's dynamic atlas
	   before anything is emitted. The world pass already uploaded once
	   (before entities were recorded); re-uploading now covers the extra
	   entity blocks (same texture, pure offset appends). */
	for (k = 0; k < s_lm_ent_n; k++)
	{
		if (s_lm_ent_mode[k] == 2 && s_lm_ent_s[k]->polys)
		{
			need_dyn = 1;
			break;
		}
	}

	if (need_dyn)
	{
		PVR_LM_UploadDynamic();
	}

	for (k = 0; k < s_lm_ent_n; k++)
	{
		entity_t *e = s_lm_ent_e[k];
		msurface_t *s = s_lm_ent_s[k];
		image_t *lm;

		if (s_lm_ent_mode[k] == 0 || !s->polys)
			continue;

		if (s_lm_ent_mode[k] == 2)
		{
			image_t *dyn = PVR_LM_DynamicImage();
			float du, dv;

			if (dyn && dyn->pvr_vram)
			{
				if (!tr_open)
				{
					PVR_ListBegin(PVR_LIST_TR_POLY);
					PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ZERO);
					PVR_SetTexEnv(PVR_GL_MODULATE);
					PVR_SetWrap(PVR_WRAP_CLAMP);
					tr_open = 1;
				}
				du = (float)(s->dlight_s - s->light_s) *
					PVR_LM_BLOCK_UV_INV;
				dv = (float)(s->dlight_t - s->light_t) *
					PVR_LM_BLOCK_UV_INV;
				if (e != last_e)
				{
					PVR_SetupBrushMatrices(e);
					last_e = e;
				}
				PVR_BindTexture(dyn);
				PVR_SubmitWhitePoly(s, 1, du, dv);
				continue;
			}
			/* Dynamic upload failed: count the hole, then fall
			 * through to the static multiply below instead of
			 * leaving the white base unmultiplied. */
#if ENABLE_METRICS
			lm_c_edynhole++;
#endif
		}

		lm = PVR_LightmapImage(s->lightmaptexturenum);
		if (!lm || !lm->pvr_vram)
		{
#if ENABLE_METRICS
			lm_c_eatlasmiss++;
#endif
			continue;  /* atlas dropped since record: skip */
		}
		if (!tr_open)
		{
			PVR_ListBegin(PVR_LIST_TR_POLY);
			PVR_SetBlend(PVR_GL_DST_COLOR, PVR_GL_ZERO);
			PVR_SetTexEnv(PVR_GL_MODULATE);
			PVR_SetWrap(PVR_WRAP_CLAMP);
			tr_open = 1;
		}
		if (e != last_e)
		{
			PVR_SetupBrushMatrices(e);
			last_e = e;
		}
		PVR_BindTexture(lm);
		PVR_SubmitWhitePoly(s, 1, 0.0f, 0.0f);
	}

	if (s_lm_ent_n > 0)
		PVR_RestoreWorldMatrix();

	PVR_SetCulling(PVR_CULLING_NONE);      /* restore double-sided default */
	PVR_ApplyTextureMode();            /* restore user pref */

#if ENABLE_METRICS
	if (r_speeds && r_speeds->value && (lm_c_edynhole || lm_c_eatlasmiss))
		Com_Printf("lmap-ent: dynhole %d atlasmiss %d (static fallback when resident)\n",
			lm_c_edynhole, lm_c_eatlasmiss);
	lm_c_edynhole = lm_c_eatlasmiss = 0;
#endif
}

#if ENABLE_METRICS
/* Distinct-glow-image diagnostic: counts how many different glow
 * textures the world pass binds per frame. Few distinct (5-10) => sorting
 * by glow_image wins; ~80 distinct => per-poly emit dominates, skip it.
 * Linear scan is fine (bounded, tiny N). Debug-only: the release build
 * must not pay a per-surface scan for a diagnostic. */
#define PVR_GLOWSEEN_MAX 128
static image_t *s_glowseen[PVR_GLOWSEEN_MAX];
static int s_glowseen_n;

static void
PVR_GlowSeenNote(image_t *glow)
{
	int i;

	for (i = 0; i < s_glowseen_n; i++)
	{
		if (s_glowseen[i] == glow)
			return;
	}
	if (s_glowseen_n < PVR_GLOWSEEN_MAX)
	{
		s_glowseen[s_glowseen_n++] = glow;
		PVR_LMMetricCount(&mid_glowimgs, "R_GlowImgs", 1);
	}
	/* Past the cap the counter saturates at PVR_GLOWSEEN_MAX distinct
	 * images instead of recounting on every repeat. */
}
#endif

/*
 * Additive world glow pass (mirrors the gl_surf.c glow pass): redraws brush
 * surfaces carrying a *_glow overlay with that texture only. Runs in the TR
 * list (depth-tested GEQUAL against the opaque depth, no write), so the
 * coplanar redraw passes. Animated textures step to the current world frame
 * like the base pass. Consumes image->texturechain (rebuilt every frame by
 * the shared walk). The TR list opens lazily: with no glow surfaces (or
 * r_glow 0) the opaque phase is left untouched.
 */
void PVR_DrawWorldGlow(void)
{
	int i, k, animframe = 0;
	int tr_open = 0;
	msurface_t *s;
	image_t *img;
	entity_t *last_e = NULL;
	int do_glow = (r_glow && r_glow->value);

#if ENABLE_METRICS
	s_glowseen_n = 0;   /* per-frame distinct-image set */
	s_glow_gather_us = 0;
	s_glow_xform_us = 0;
	s_glow_emit_us = 0;
	s_glow_timing = false;
#endif

	if (do_glow && PVR_TAHot())
		do_glow = 0;   /* TA nearly full: skip additive overlays.
				  * No entity-count gate here: map glow cost
				  * follows visible glowing surfaces, not
				  * entities (that gate lives in
				  * PVR_GlowAllowed, entity glow only). */

	/* World-space pass: never depend on caller matrix state (a leaked
	 * entity MVP would orbit world glow around the entity). */
	PVR_RestoreWorldMatrix();

	if (do_glow)
		animframe = (int)(r_newrefdef.time * PVR_TEX_ANIM_RATE);

	for (i = 0, img = r_images; i < numr_images; i++, img++) {
		if (!img->registration_sequence || !img->texturechain)
			continue;
		for (s = img->texturechain; s; s = s->texturechain) {
			s->entity = NULL;	/* world owner: identity transform */
			mtexinfo_t *tex;
			image_t *glow;

			if (!do_glow)
				continue;
			if (s->flags & SURF_SKIP_MASK)
				continue;
			if (s->flags & SURF_DRAWTURB)
				continue;          /* warped liquid: no glow (like GL) */
			if (!s->polys)
				continue;
			tex = R_TextureAnimationFrame(s->texinfo, animframe);
			glow = tex ? tex->glow_image : NULL;
			if (!glow || !glow->pvr_vram)
				continue;
			if (!tr_open) {
				PVR_ListBegin(PVR_LIST_TR_POLY);
				PVR_SetBlend(PVR_GL_ONE, PVR_GL_ONE);  /* additive */
				PVR_SetTexEnv(PVR_GL_MODULATE);
				PVR_SetWrap(PVR_WRAP_REPEAT);
				tr_open = 1;
			}
#if ENABLE_METRICS
			PVR_GlowSeenNote(glow);
#endif
			PVR_BindTexture(glow);
			PVR_SubmitGlowPoly(s);
		}
		img->texturechain = NULL;      /* chains are rebuilt every frame */
	}

	/* Entities (doors/platforms): same additive overlay with the entity
	 * MVP (a leaked world matrix would orbit entity glow around the
	 * world). Animation steps to the entity frame like the GL bmodel
	 * glow pass. Translucent entities and warp surfaces are skipped
	 * (GL parity: glow is opaque-entity only). */
	for (k = 0; k < s_lm_ent_n; k++)
	{
		entity_t *e = s_lm_ent_e[k];
		msurface_t *s = s_lm_ent_s[k];
		mtexinfo_t *tex;
		image_t *glow;

		if (!do_glow)
			break;
		if (!s->polys)
			continue;
		if (s->flags & SURF_DRAWTURB)
			continue;
		tex = R_TextureAnimationFrame(s->texinfo, e->frame);
		glow = tex ? tex->glow_image : NULL;
		if (!glow || !glow->pvr_vram)
			continue;
		if (!tr_open) {
			PVR_ListBegin(PVR_LIST_TR_POLY);
			PVR_SetBlend(PVR_GL_ONE, PVR_GL_ONE);  /* additive */
			PVR_SetTexEnv(PVR_GL_MODULATE);
			PVR_SetWrap(PVR_WRAP_REPEAT);
			tr_open = 1;
		}
		if (e != last_e)
		{
			PVR_SetupBrushMatrices(e);
			last_e = e;
		}
#if ENABLE_METRICS
		PVR_GlowSeenNote(glow);
#endif
		PVR_BindTexture(glow);
		PVR_SubmitGlowPoly(s);
	}

	if (s_lm_ent_n > 0)
		PVR_RestoreWorldMatrix();

#if ENABLE_METRICS
	Metrics_AccumulateTime("R_WorldGlowGather", s_glow_gather_us);
	Metrics_AccumulateTime("R_WorldGlowXform", s_glow_xform_us);
	Metrics_AccumulateTime("R_WorldGlowEmit", s_glow_emit_us);
#endif
}

/*
 * Translucent world pass (water/windows/etc): the shared walk routes
 * SURF_TRANS33/66 surfaces into r_alpha_surfaces. Emit them into the TR list
 * with SRCALPHA blending; vertex alpha (0.33/0.66, like the GL build) drives
 * the transparency, so the texenv must be MODULATEALPHA -- plain MODULATE
 * takes alpha from the texture only and drops the vertex fade (water renders
 * opaque), the same bug the flare pass already fixed.
 */
void PVR_DrawAlphaSurfaces(void)
{
	msurface_t *s, *next;

	if (!r_alpha_surfaces)
		return;

	/* World-space pass: see PVR_DrawWorldGlow (stale entity matrix). */
	PVR_RestoreWorldMatrix();

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
	PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA); /* texel * vertex, ALPHA TOO */
	PVR_SetWrap(PVR_WRAP_REPEAT);                    /* water/glass UVs tile */

	for (s = r_alpha_surfaces; s; s = next) {
		image_t *img;
		float alpha;

		next = s->texturechain;

		if (s->texinfo->flags & SURF_TRANS33)
			alpha = PVR_ALPHA_TRANS33;
		else if (s->texinfo->flags & SURF_TRANS66)
			alpha = PVR_ALPHA_TRANS66;
		else
			alpha = PVR_ALPHA_OPAQUE;

		img = s->texinfo->image;
		if (!img || !img->pvr_vram)
			continue;

		PVR_BindTexture(img);

		if (s->flags & SURF_DRAWTURB)
			PVR_DrawWaterSurfaceAlpha(s, alpha);   /* warped liquid */
		else if (s->polys)
			PVR_SubmitLitPolyA(s, alpha);
	}

	r_alpha_surfaces = NULL;
}


/*
 * HW backface sense for world/brush polys. Same GL_FRONT parity as the
 * alias path (front faces are CW on screen -> cull CCW), but no lefthand
 * flip: neither the world MVP nor brush entities ever mirror. The walk
 * already keeps front-facing surfaces only, so with correct winding this
 * discards nothing -- it is a guard, not an optimization.
 */
static int PVR_WorldCullMode(void)
{
	int v = pvr_cullworld ? (int)pvr_cullworld->value : 1;

	if (v == 2)
		return PVR_CULLING_CW;
	if (v == 0)
		return PVR_CULLING_NONE;
	return PVR_CULLING_CCW;
}

/*
 * Draw the opaque world chains built by the shared R_RecursiveWorldNode
 * (r_world.c). The shared walk routes sky -> R_AddSkySurface and translucent ->
 * r_alpha_surfaces; only the opaque surfaces land in image->texturechain, which
 * is exactly what we emit here (per-vertex lit). Translucent water/sky/PT
 * lists consume the other chains. Chains stay alive for PVR_DrawWorldGlow
 * (additive glow overlays), which clears them.
 */
static void R_DrawPVRChains(void)
{
	int i;
	msurface_t *s;
	image_t *img;

	PVR_ListBegin(PVR_LIST_OP_POLY);
	PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);      /* opaque */
	PVR_SetTexEnv(PVR_GL_MODULATE);             /* texture * light */
	PVR_SetWrap(PVR_WRAP_REPEAT);                    /* world UVs tile */

	for (i = 0, img = r_images; i < numr_images; i++, img++) {
		if (!img->registration_sequence || !img->texturechain)
			continue;
		if (!img->pvr_vram)
			continue;                  /* not uploaded (OOM fallback) */

		PVR_BindTexture(img);
		/* No flush here: the per-surface skips below (sky, showlightmap,
		 * null polys) and EmitPoly's own drop must not strand a header.
		 * PVR_EmitPoly/PVR_ClipAndSubmitTriangle flush lazily. */

		for (s = img->texturechain; s; s = s->texturechain) {
			s->entity = NULL;	/* world owner: identity transform */
			/* Single prefetch of this surface's polys while the header
			 * checks run (hint only, no behavior change; the walk is
			 * the per-frame world bottleneck). One in flight only:
			 * the SH-4 has no prefetch queue, a second back-to-back
			 * pref stalls the pipeline until the first completes. */
			if (s->polys)
				CPU_Prefetch(s->polys);
			if (s->flags & SURF_SKIP_MASK)
				continue;              /* sky: skybox pass */
			if (pvr_showlightmap && pvr_showlightmap->value)
				continue;      /* multiply-only debug view: keep
						  the chains (glow/multiply walk
						  them), skip the opaque base */
			if (s->flags & SURF_DRAWTURB) {
				/* warped liquid (opaque): sine-warped texcoords */
				PVR_DrawWaterSurface(s);
				continue;
			}
			if (s->polys) {
				if (s_lightmap_pass)
					PVR_SubmitWhitePoly(s, 0, 0.0f, 0.0f);
				else
					PVR_SubmitLitPoly(s);
				PVR_WorldVertCount(s->polys);
			}
			/* Prefetch the NEXT surface struct during this
			 * iteration's tail work: texture chains scatter
			 * surfaces across the hunk, so the link deref at
			 * loop increment is a D-cache miss. Spaced by the
			 * submit above, honoring one-pref-in-flight. */
			if (s->texturechain)
				CPU_Prefetch(s->texturechain);
		}

		/* NOTE: texturechain is NOT cleared here anymore: the additive
		 * world glow pass (PVR_DrawWorldGlow, TR list) walks the same
		 * chains afterwards and clears them. */
	}
}

void R_DrawWorld_PVR(void)
{
	entity_t ent;

	if (!r_worldmodel)
		return;

	Metrics_Begin("R_DrawWorld");

	VectorCopy(r_origin, modelorg);   /* plane-side tests need the viewpoint */

	/* auto cycle the world frame for texture animation (same as gl R_DrawWorld) */
	Mem_Zero(&ent, sizeof(ent));
	ent.frame = (int)(r_newrefdef.time * PVR_TEX_ANIM_RATE);

	/* shared mark/draw walk builds the per-image chains (r_world.c) */
	R_RecursiveWorldNode(&ent, r_worldmodel->nodes);

	/* HW backface guard for the world + lightmap passes below (glow and
	 * alpha surfaces run later under NONE -- their chains are already
	 * front-facing only, so output is identical either way). */
	PVR_SetCulling(PVR_WorldCullMode());

	/* Lightmap mode needs cvar + resident atlases (OOM-safe: otherwise the
	 * classic per-vertex colors below, no multiply pass). Forced off by
	 * r_fullbright (flat textured world via white verts) and r_fulldark
	 * (black world via zeroed lightstyles), mirroring the GL build.
	 * The dynamic atlas (dlights + animated styles) belongs to the
	 * multiply pass too: in vertex mode the base already carries both
	 * per-vertex, so AllocDynamic refuses (no double light). */
	s_lightmap_pass = (pvr_lightmaps && pvr_lightmaps->value &&
			PVR_LightmapsResident() &&
			!(r_fullbright && r_fullbright->value) &&
			!(r_fulldark && r_fulldark->value)) ? 1 : 0;

	R_DrawPVRChains();

	/* OP phase only: the static/dynamic multiply (TR) runs later via
	 * PVR_DrawWorldLightmaps, after every OP submit (viewmodel +
	 * entities opaque). Opening TR here would close OP and drop all
	 * later OP re-opens into TR (no depth write: entities turn
	 * black/clear/sem transparent, shadows go opaque-black). Just
	 * reset the per-frame dynamic allocator so the entity OP pass can
	 * reserve its blocks. */
	PVR_WorldLightmapsBegin();

	if (r_speeds && r_speeds->value)
		Com_Printf("dlights: dynbuilds %d lm_dyn %d\n",
			r_dlight_dynbuilds, s_lm_dyn_n);

	PVR_SetCulling(PVR_CULLING_NONE);

	Metrics_End();
}

/*
 * PVR_DrawBrushModel -- inline brush-model entity (doors/platforms/buttons).
 *
 * Mirrors gl_surf.c R_DrawInlineBModel: the submodel's surfaces are drawn
 * directly (no BSP walk) with per-surface backface culling against modelorg
 * (viewpoint relative to the entity origin). The entity MVP (world *
 * translate/rotate/scale) is loaded into the XMTRX before emitting, so the
 * model-local verts map correctly. Transparent surfaces (SURF_TRANS33/66)
 * go to the TR list with alpha; the rest are opaque: white textured base
 * plus a deferred lightmap multiply (see PVR_DrawEntityLightmaps).
 */
void PVR_DrawBrushModel(entity_t *currententity, const model_t *currentmodel,
			  qboolean translucent)
{
	int i;
	cplane_t *pplane;
	float dot;
	msurface_t *psurf;
	vec3_t org;

	if (!currentmodel || currentmodel->nummodelsurfaces == 0)
		return;

	Metrics_Begin("R_BrushSetup");

	/* frustum cull using the entity's world-space bounds */
	{
		vec3_t mins, maxs;
		if (currententity->angles[0] || currententity->angles[1] ||
			currententity->angles[2])
		{
			for (i = 0; i < 3; i++) {
				mins[i] = currententity->origin[i] - currentmodel->radius;
				maxs[i] = currententity->origin[i] + currentmodel->radius;
			}
		} else {
			VectorAdd(currententity->origin, currentmodel->mins, mins);
			VectorAdd(currententity->origin, currentmodel->maxs, maxs);
		}
		if (r_cull->value && R_CullBox(mins, maxs, frustum))
		{
			Metrics_End();   /* R_BrushSetup (culled) */
			return;
		}
	}

	/* viewpoint relative to the entity (model space), like R_DrawBrushModel.
	   When the entity is rotated, modelorg must be rotated into the
	   entity frame (inverse rotation, same as GL's R_DrawBrushModel and
	   CM_TransformedBoxTrace): the per-surface backface test below uses
	   model-space planes, so an unrotated view vector culls the wrong
	   faces on rotating bmodels (missing faces / flicker). */
	VectorSubtract(r_origin, currententity->origin, org);

	if (currententity->angles[0] || currententity->angles[1] ||
		currententity->angles[2])
	{
		vec3_t forward, right, up;

		AngleVectors(currententity->angles, forward, right, up);
		modelorg[0] = DotProduct(org, forward);
		modelorg[1] = -DotProduct(org, right);
		modelorg[2] = DotProduct(org, up);
	}
	else
	{
		VectorCopy(org, modelorg);
	}

	/* Dynamic lights for brush entities (doors/breakables/debris): the
	 * per-frame R_PushDlights only marks the world, so without this these
	 * surfaces keep a stale dlightframe and PVR_LightVertex never adds
	 * dlights on them -- in either lighting mode. Mirrors GL's
	 * R_GetBrushesLighting (same model-space approximation for moved
	 * entities). Skipped when r_dynamic is off (adds are gated on it). */
	if (r_dynamic && r_dynamic->value && currentmodel->nodes)
	{
		dlight_t *lt = r_newrefdef.dlights;
		int k;
		int limit = R_DlightWorldLimit();
		for (k = 0; k < r_newrefdef.num_dlights; k++, lt++)
		{
			if (k >= limit)
				continue;
			R_MarkLightsEntity(currententity, lt, 1u << k,
				currentmodel->nodes + currentmodel->firstnode,
				r_dlightframecount, R_MarkSurfaceLights);
		}
	}

	/* entity MVP: world * translate * rotate * scale (brush
	 * convention: +pitch/+roll, GL R_DrawBrushModel parity, so the
	 * visual matches CM_TransformedBoxTrace) */
	PVR_SetupBrushMatrices(currententity);

	/* HW backface guard (same sense as the world: the per-surface SW
	 * test below already kept front faces only). Restored at the end
	 * so the sprite/beam/particle passes stay double-sided. */
	PVR_SetCulling(PVR_WorldCullMode());

	Metrics_End();   /* R_BrushSetup (cull + dlights + matrices) */
	Metrics_Begin("R_BrushEmit");

	/* No list opened here: each surface below opens its own list
	 * (OP for the opaque pass, TR for the translucent pass). Opening
	 * OP unconditionally would reopen a finished list when this runs
	 * in the translucent pass (dropped by PVR_ListBegin). The
	 * per-surface begins set blend/texenv/wrap before each flush. */

	psurf = &currentmodel->surfaces[currentmodel->firstmodelsurface];

	for (i = 0; i < currentmodel->nummodelsurfaces; i++, psurf++)
	{
		image_t *img;
		msurface_t *s = psurf;

		s->entity = currententity;	/* owner for the dlight-space transform */

		pplane = s->plane;
		dot = DotProduct(modelorg, pplane->normal) - pplane->dist;

		if (!(((s->flags & SURF_PLANEBACK) && (dot < -BACKFACE_EPSILON)) ||
			  (!(s->flags & SURF_PLANEBACK) && (dot > BACKFACE_EPSILON))))
			continue;                  /* backface */

		if (s->texinfo->flags & SURF_SKY)
			continue;

		/* Two-pass split (see PVR_DrawEntitiesOnList): opaque pass
		 * takes non-TRANS surfaces, translucent pass the TRANS ones.
		 * Mixing them per-entity reopens finished TA lists, which KOS
		 * drops -- opaque geometry would land in TR with no depth
		 * write under combat load. */
		if (((s->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66)) != 0)
		    != translucent)
			continue;

		if (s->flags & SURF_DRAWTURB)
		{
			/* warped liquid in a brush entity: translucent (TRANS) goes
			 * to the TR list with per-surface alpha, opaque stays OP */
			float alpha = PVR_ALPHA_OPAQUE;
			if (s->texinfo->flags & SURF_TRANS33)
				alpha = PVR_ALPHA_TRANS33;
			else if (s->texinfo->flags & SURF_TRANS66)
				alpha = PVR_ALPHA_TRANS66;
			img = R_TextureAnimation(currententity, s->texinfo);
			if (!img || !img->pvr_vram)
				continue;
			if (alpha < PVR_ALPHA_OPAQUE) {
				PVR_ListBegin(PVR_LIST_TR_POLY);
				PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
				PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA);
				PVR_SetWrap(PVR_WRAP_REPEAT);
			} else {
				PVR_ListBegin(PVR_LIST_OP_POLY);
				PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);
				PVR_SetTexEnv(PVR_GL_MODULATE);
				PVR_SetWrap(PVR_WRAP_REPEAT);
			}
			PVR_BindTexture(img);
			if (alpha < PVR_ALPHA_OPAQUE)
				PVR_DrawWaterSurfaceAlpha(s, alpha);
			else
				PVR_DrawWaterSurface(s);
			continue;
		}

		img = R_TextureAnimation(currententity, s->texinfo);
		if (!img || !img->pvr_vram)
			continue;

		if (s->texinfo->flags & (SURF_TRANS33 | SURF_TRANS66))
		{
			float alpha = (s->texinfo->flags & SURF_TRANS33) ? PVR_ALPHA_TRANS33 : PVR_ALPHA_TRANS66;
			PVR_ListBegin(PVR_LIST_TR_POLY);
			PVR_SetBlend(PVR_GL_SRC_ALPHA, PVR_GL_ONE_MINUS_SRC_ALPHA);
			PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA);
			PVR_SetWrap(PVR_WRAP_REPEAT);
			PVR_BindTexture(img);
			if (s->polys)
			{
				/* glow-only candidacy (translucent: single-textured
				   base like GL, glow handled in the TR pass) */
				if (!(currententity->flags & RF_TRANSLUCENT))
					PVR_RecordEntitySurf(currententity, s, 0);
				PVR_SubmitLitPolyA(s, alpha);
			}
		}
		else
		{
			PVR_ListBegin(PVR_LIST_OP_POLY);
			PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);
			PVR_SetTexEnv(PVR_GL_MODULATE);
			PVR_SetWrap(PVR_WRAP_REPEAT);        /* (see above) */
			PVR_BindTexture(img);
			if (s->polys)
			{
				/* white base + deferred multiply when the atlas is
				   resident (mirrors the world base decision); the
				   dynamic case allocates its block now and also
				   goes white. Lit verts otherwise (translucent
				   entity, vertex mode fallback, atlas/dynamic
				   full). Overflow records nothing: the lit base
				   below stays correct. */
				int mode = PVR_EntityLightMode(currententity, s);

				if (mode != 0 && PVR_RecordEntitySurf(currententity, s, mode))
				{
					PVR_SubmitWhitePoly(s, 0, 0.0f, 0.0f);
				}
				else
				{
					if (!(currententity->flags & RF_TRANSLUCENT))
						PVR_RecordEntitySurf(currententity, s, 0);
					PVR_SubmitLitPoly(s);
				}
			}
		}
	}

	PVR_SetCulling(PVR_CULLING_NONE);

	Metrics_End();   /* R_BrushEmit */
	PVR_RestoreWorldMatrix();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */