/*
 * Makroncast - pvr_sky.c
 *
 * Sky rendering for the native PVR renderer.
 *
 * A camera-centered cube (the sky is at infinity, so the box follows the
 * viewer) textured with the 6 env faces loaded by R_SetSky (sky_images in
 * r_sky.c). Drawn first in the OP list with depth write OFF: with 1/w
 * depth the sky plane would otherwise fail GEQUAL for everything farther
 * than SKY_DIST (effective far plane ~= sky distance). Face order matches
 * sky_images: rt/bk/lf/ft/up/dn.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define SKY_DIST PVR_SKY_DIST

/* 6 cube faces (rt, bk, lf, ft, up, dn). Each row = 4 corners around the face
 * (world space, D = SKY_DIST); faces are ordered as sky_images[].
 * Plane assignment mirrors the GL sky projection (gl_warp.c: skytexorder +
 * vec_to_st): bk faces +Y and ft faces -Y. Every quad winds outwards. */
static const float s_sky_faces[6][12] = {
	/* rt (+X) */
	{  1,-1,-1,  1, 1,-1,  1, 1, 1,  1,-1, 1 },
	/* bk (+Y) */
	{ -1, 1,-1, -1, 1, 1,  1, 1, 1,  1, 1,-1 },
	/* lf (-X) */
	{ -1, 1,-1, -1,-1,-1, -1,-1, 1, -1, 1, 1 },
	/* ft (-Y) */
	{  1,-1,-1,  1,-1, 1, -1,-1, 1, -1,-1,-1 },
	/* up (+Z) */
	{ -1,-1, 1,  1,-1, 1,  1, 1, 1, -1, 1, 1 },
	/* dn (-Z) */
	{ -1, 1,-1,  1, 1,-1,  1,-1,-1, -1,-1,-1 },
};

/* Per-face UVs matching the GL sky projection (R_MakeSkyVec: u = (s+1)/2,
 * v = 1-(t+1)/2 with each axis' vec_to_st mapping). A single shared quad
 * mirrored 5 of the 6 faces (180-degree rotation / V flip). */
static const float s_sky_uv[6][4][2] = {
	/* rt */ { {1, 1}, {0, 1}, {0, 0}, {1, 0} },
	/* bk */ { {0, 1}, {0, 0}, {1, 0}, {1, 1} },
	/* lf */ { {1, 1}, {0, 1}, {0, 0}, {1, 0} },
	/* ft */ { {0, 1}, {0, 0}, {1, 0}, {1, 1} },
	/* up */ { {1, 0}, {1, 1}, {0, 1}, {0, 0} },
	/* dn */ { {0, 1}, {0, 0}, {1, 0}, {1, 1} },
};

void PVR_DrawSky(void)
{
	int i;
	uint32_t argb;

	if (!sky_solid && !sky_images[0])
		return;

	Metrics_Begin("R_DrawSky");

	PVR_ListBegin(PVR_LIST_OP_POLY);
	PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);      /* opaque */
	PVR_SetTexEnv(PVR_GL_REPLACE);             /* unlit sky */
	PVR_SetWrap(PVR_WRAP_CLAMP);                    /* sky face UVs are 0..1 */
	PVR_SetDepthWrite(PVR_DEPTH_OFF);          /* never occlude the world */
	PVR_RestoreWorldMatrix();

	if (sky_solid) {
		unsigned sr, sg, sb;

		PVR_BindTexture(NULL);             /* untextured solid color */
		sr = (unsigned)(sky_solid_color[0] * PVR_CHANNEL_MAXF + 0.5f);
		sg = (unsigned)(sky_solid_color[1] * PVR_CHANNEL_MAXF + 0.5f);
		sb = (unsigned)(sky_solid_color[2] * PVR_CHANNEL_MAXF + 0.5f);
		if (sr > PVR_CHANNEL_MAX) sr = PVR_CHANNEL_MAX;
		if (sg > PVR_CHANNEL_MAX) sg = PVR_CHANNEL_MAX;
		if (sb > PVR_CHANNEL_MAX) sb = PVR_CHANNEL_MAX;
		argb = PVR_PackARGB(PVR_CHANNEL_MAX, sr, sg, sb);
	} else {
		argb = PVR_WHITE_ARGB;
	}

	for (i = 0; i < PVR_SKY_FACES; i++) {
		image_t *img = sky_images[i];
		vec3_t quad[4];
		shz_vec4_t clip[4];
		/* face as one 4-vertex strip when fully in front of the near
		 * plane (PVR_ClipAndSubmitQuad), with the clipped fallback for
		 * straddlers. Pass corners (1,2,3,0) so the helper's shared
		 * diagonal (p1,p3) matches the original (0,1,2)+(0,2,3)
		 * triangles and winding in both paths. */
		int k;

		if (!sky_solid && (!img || !img->pvr_vram))
			continue;

		for (k = 0; k < PVR_SKY_CORNERS; k++) {
			shz_vec4_t in;
			quad[k][0] = r_origin[0] + s_sky_faces[i][k * 3 + 0] * SKY_DIST;
			quad[k][1] = r_origin[1] + s_sky_faces[i][k * 3 + 1] * SKY_DIST;
			quad[k][2] = r_origin[2] + s_sky_faces[i][k * 3 + 2] * SKY_DIST;
			in = shz_vec4_init(quad[k][0], quad[k][1], quad[k][2], 1.0f);
			clip[k] = shz_xmtrx_transform_vec4(in);
		}

		/* TA strip discipline: a face fully behind the near plane drops
		 * both tris in the clipper, leaving a header with zero verts
		 * (permanent wedge, no IRQ). All four corners behind is exactly
		 * the full-drop case, so skip before bind/flush. */
		for (k = 0; k < PVR_SKY_CORNERS; k++)
			if (clip[k].w >= clip[k].z + PVR_NEAR_CLIP_EPSILON)
				break;
		if (k == PVR_SKY_CORNERS)
			continue;

		if (!sky_solid)
			PVR_BindTexture(img);

		PVR_ClipAndSubmitQuad(clip[1], clip[2], clip[3], clip[0],
				      s_sky_uv[i][1][0], s_sky_uv[i][1][1],
				      s_sky_uv[i][2][0], s_sky_uv[i][2][1],
				      s_sky_uv[i][3][0], s_sky_uv[i][3][1],
				      s_sky_uv[i][0][0], s_sky_uv[i][0][1],
				      argb, argb, argb, argb);
	}

	PVR_SetDepthWrite(-1);                   /* back to OP-writes default */

	Metrics_End();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */