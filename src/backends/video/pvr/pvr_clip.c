/*
 * Makroncast - pvr_clip.c
 *
 * Near-plane clipping for PVR direct rendering (adapted from QuakeSpasm-DC's
 * Quake/pvr_clip.c, GPL-2.0). The PVR has no near-plane
 * clipper; vertices behind the eye (w <= 0) blow up under the 1/w perspective
 * divide and hang the TA (hard reboot). With shz_xmtrx_perspective the
 * projection gives clip.w = -z_eye and clip.z = near, so a vertex is in front
 * of the near plane when w >= z. We test each vertex, fast-path fully-visible
 * polygons, drop fully-behind ones, and clip straddling ones in clip space
 * (interpolating position, uv and color) before the divide.
 */

#include "pvr_local.h"
#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#include <math.h>

typedef struct {
	shz_vec4_t pos;   /* clip-space (x,y,z,w) */
	float u, v;
	uint32_t argb;
} clipvert_t;

/* bit i set = vertex i in front of the near plane */
static inline unsigned VisMaskTri(const clipvert_t *v)
{
	unsigned mask = 0;
	if (v[0].pos.w >= v[0].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V0;
	if (v[1].pos.w >= v[1].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V1;
	if (v[2].pos.w >= v[2].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V2;
	return mask;
}

/* Per-channel lerp with SIGNED math: the old uint32 version wrapped on
 * underflow whenever c2 < c1 on a channel (e.g. clipped dlight/shaded
 * verts), producing solid/garbage colors exactly on near-plane crossings. */
static inline uint32_t LerpARGB(uint32_t c1, uint32_t c2, int ti)
{
	int a1 = (int)(c1 >> PVR_ALPHA_SHIFT) & PVR_CHANNEL_MAX;
	int r1 = (int)(c1 >> PVR_RED_SHIFT) & PVR_CHANNEL_MAX;
	int g1 = (int)(c1 >> PVR_GREEN_SHIFT) & PVR_CHANNEL_MAX;
	int b1 = (int)c1 & PVR_CHANNEL_MAX;
	int a = a1 + ((((int)(c2 >> PVR_ALPHA_SHIFT) & PVR_CHANNEL_MAX) - a1) * ti >> 8);
	int r = r1 + ((((int)(c2 >> PVR_RED_SHIFT) & PVR_CHANNEL_MAX) - r1) * ti >> 8);
	int g = g1 + ((((int)(c2 >> PVR_GREEN_SHIFT) & PVR_CHANNEL_MAX) - g1) * ti >> 8);
	int b = b1 + (((int)(c2 & PVR_CHANNEL_MAX) - b1) * ti >> 8);
	if (a < 0) a = 0; else if (a > PVR_CHANNEL_MAX) a = PVR_CHANNEL_MAX;
	if (r < 0) r = 0; else if (r > PVR_CHANNEL_MAX) r = PVR_CHANNEL_MAX;
	if (g < 0) g = 0; else if (g > PVR_CHANNEL_MAX) g = PVR_CHANNEL_MAX;
	if (b < 0) b = 0; else if (b > PVR_CHANNEL_MAX) b = PVR_CHANNEL_MAX;
	return ((uint32_t)a << PVR_ALPHA_SHIFT) | ((uint32_t)r << PVR_RED_SHIFT) |
	       ((uint32_t)g << PVR_GREEN_SHIFT) | (uint32_t)b;
}

static inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

/* clip edge v1->v2 against the plane (w - z - eps = 0); result stays in front */
static inline void ClipEdge(const clipvert_t *v1, const clipvert_t *v2, clipvert_t *out)
{
	const float d0 = v1->pos.w - v1->pos.z - PVR_NEAR_CLIP_EPSILON;
	const float d1 = v2->pos.w - v2->pos.z - PVR_NEAR_CLIP_EPSILON;
	const float denom = d0 - d1;
	float t;
	int ti;

	/* precise division: near-plane clipping hits negative denominators where
	 * the FSRRA reciprocal is too rough and warps geometry. */
	t = (fabsf(denom) < PVR_CLIP_PARALLEL_EPS) ? 0.0f : (d0 / denom);
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;

	out->pos.x = lerpf(v1->pos.x, v2->pos.x, t);
	out->pos.y = lerpf(v1->pos.y, v2->pos.y, t);
	out->pos.z = lerpf(v1->pos.z, v2->pos.z, t);
	out->pos.w = lerpf(v1->pos.w, v2->pos.w, t);
	out->u = lerpf(v1->u, v2->u, t);
	out->v = lerpf(v1->v, v2->v, t);

	ti = (int)(t * PVR_CHANNEL_MAXF);
	if (ti < 0) ti = 0;
	if (ti > PVR_CHANNEL_MAX) ti = PVR_CHANNEL_MAX;
	out->argb = LerpARGB(v1->argb, v2->argb, ti);
}

static inline void SubmitVertDR(const clipvert_t *cv, uint32_t flags,
				uint32_t *dr)
{
	/* FSRRA + 1 Newton step (see PVR_EmitAliasPrim): w > 0, near-clipped.
	 * dr is a local copy of pvr_dr_addr kept across the loop; the caller
	 * syncs it back around flush/slow paths (same pattern as alias emit). */
	float invw;
	pvr_vertex_t *vert;

	PVR_EMITV_INVW(cv->pos.w, invw);
	*dr ^= 32;
	vert = (pvr_vertex_t *)(uintptr_t)*dr;

	vert->flags = flags;
	vert->x = cv->pos.x * invw;
	vert->y = cv->pos.y * invw;
	vert->z = invw + pvr_depth_bias;   /* view weapon lifts itself */
	vert->u = cv->u;
	vert->v = cv->v;
	vert->argb = cv->argb;
	vert->oargb = 0;
	pvr_dr_commit(vert);
}

void PVR_ClipAndSubmitTriangle(shz_vec4_t p0, shz_vec4_t p1, shz_vec4_t p2,
			       float u0, float v0, float u1, float v1,
			       float u2, float v2,
			       uint32_t c0, uint32_t c1, uint32_t c2)
{
	clipvert_t verts[4];
	unsigned n_verts = 3;
	unsigned vismask;
	uint32_t dr;

	verts[0].pos = p0; verts[0].u = u0; verts[0].v = v0; verts[0].argb = c0;
	verts[1].pos = p1; verts[1].u = u1; verts[1].v = v1; verts[1].argb = c1;
	verts[2].pos = p2; verts[2].u = u2; verts[2].v = v2; verts[2].argb = c2;

	vismask = VisMaskTri(verts);

	if (vismask == PVR_VIS_NONE)
		return;                    /* entirely behind the near plane */

	/* Lazy header flush: submit the pending poly header only once this
	 * triangle is known to emit, so a dropped triangle can never leave
	 * a header followed by zero vertices (TA strip discipline). Callers
	 * that flushed early (guarded sites) hit the cache here instead. */
	PVR_FlushState();

	dr = pvr_dr_addr;

	if (vismask == PVR_VIS_ALL)              /* fully visible: fast path */
	{
		SubmitVertDR(&verts[0], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[1], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[2], PVR_CMD_VERTEX_EOL, &dr);
		pvr_dr_addr = dr;
		return;
	}

	/* straddling: clip the outside edges, forming 1 tri (3) or a quad (4) */
	switch (vismask)
	{
	case PVR_VIS_V0:  /* v0 only */
		ClipEdge(&verts[0], &verts[1], &verts[1]);
		ClipEdge(&verts[0], &verts[2], &verts[2]);
		break;
	case PVR_VIS_V1:  /* v1 only */
		ClipEdge(&verts[1], &verts[0], &verts[0]);
		ClipEdge(&verts[1], &verts[2], &verts[2]);
		break;
	case PVR_VIS_V0 | PVR_VIS_V1:  /* v0 + v1 */
		n_verts = 4;
		ClipEdge(&verts[1], &verts[2], &verts[3]);
		ClipEdge(&verts[0], &verts[2], &verts[2]);
		break;
	case PVR_VIS_V2:  /* v2 only */
		ClipEdge(&verts[2], &verts[0], &verts[0]);
		ClipEdge(&verts[2], &verts[1], &verts[1]);
		break;
	case PVR_VIS_V0 | PVR_VIS_V2:  /* v0 + v2 */
		n_verts = 4;
		ClipEdge(&verts[1], &verts[2], &verts[3]);
		ClipEdge(&verts[0], &verts[1], &verts[1]);
		break;
	case PVR_VIS_V1 | PVR_VIS_V2:  /* v1 + v2 */
		n_verts = 4;
		verts[3] = verts[2];
		ClipEdge(&verts[0], &verts[2], &verts[2]);
		ClipEdge(&verts[0], &verts[1], &verts[0]);
		break;
	}

	if (n_verts == 3)
	{
		SubmitVertDR(&verts[0], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[1], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[2], PVR_CMD_VERTEX_EOL, &dr);
	}
	else
	{
		SubmitVertDR(&verts[0], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[1], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[2], PVR_CMD_VERTEX, &dr);
		SubmitVertDR(&verts[3], PVR_CMD_VERTEX_EOL, &dr);
	}
	pvr_dr_addr = dr;
}

/*
 * Camera-facing quad as one strip. PVR has no quad primitive: the
 * hardware work unit is a triangle strip, so two triangles belong in
 * ONE 4-vertex strip (1 poly header / 1 sort object) instead of two
 * independently terminated triangles (6 submitted vertices, 2
 * objects). Strip triangles are (v0,v1,v2) and (v2,v1,v3), so a quad
 * given in ring order A,B,C,D must be emitted as A,B,D,C to keep both
 * triangles' winding identical to the classic (A,B,C)+(A,C,D) split.
 * Only taken when all four corners are in front of the near plane;
 * straddling quads (rare, camera-facing sprites near the eye) keep
 * the triangle clipper.
 */
void PVR_ClipAndSubmitQuad(shz_vec4_t p0, shz_vec4_t p1,
			   shz_vec4_t p2, shz_vec4_t p3,
			   float u0, float v0, float u1, float v1,
			   float u2, float v2, float u3, float v3,
			   uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3)
{
	clipvert_t v[4];
	unsigned mask = 0;
	uint32_t dr;

	v[0].pos = p0; v[0].u = u0; v[0].v = v0; v[0].argb = c0;
	v[1].pos = p1; v[1].u = u1; v[1].v = v1; v[1].argb = c1;
	v[2].pos = p2; v[2].u = u2; v[2].v = v2; v[2].argb = c2;
	v[3].pos = p3; v[3].u = u3; v[3].v = v3; v[3].argb = c3;

	if (v[0].pos.w >= v[0].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V0;
	if (v[1].pos.w >= v[1].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V1;
	if (v[2].pos.w >= v[2].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V2;
	if (v[3].pos.w >= v[3].pos.z + PVR_NEAR_CLIP_EPSILON) mask |= PVR_VIS_V3;

	if (mask != (PVR_VIS_V0 | PVR_VIS_V1 | PVR_VIS_V2 | PVR_VIS_V3))
	{
		/* Slow path: the triangle clipper owns every partial case, using
		 * the SAME interior diagonal as the fast strip above (A-B-D /
		 * B-C-D). Gouraud colors interpolate per triangle, so the old
		 * A-C split made vertex-lit quads change shading when a corner
		 * crossed the near plane as the camera moved. */
		PVR_ClipAndSubmitTriangle(p0, p1, p3, u0, v0, u1, v1, u3, v3,
					  c0, c1, c3);
		PVR_ClipAndSubmitTriangle(p1, p2, p3, u1, v1, u2, v2, u3, v3,
					  c1, c2, c3);
		return;
	}

	PVR_FlushState();

	dr = pvr_dr_addr;
	SubmitVertDR(&v[0], PVR_CMD_VERTEX, &dr);
	SubmitVertDR(&v[1], PVR_CMD_VERTEX, &dr);
	SubmitVertDR(&v[3], PVR_CMD_VERTEX, &dr);      /* ring order A,B,D,C */
	SubmitVertDR(&v[2], PVR_CMD_VERTEX_EOL, &dr);
	pvr_dr_addr = dr;
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */