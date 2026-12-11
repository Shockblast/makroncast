/*
 * Makroncast - pvr_sky.c
 *
 * Sky rendering for the native PVR renderer (Fase 1).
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

	if (!sky_images[0])
		return;

	Metrics_Begin("R_DrawSky");

	PVR_ListBegin(PVR_LIST_OP_POLY);
	PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);      /* opaque */
	PVR_SetTexEnv(PVR_GL_REPLACE);             /* unlit sky */
	PVR_SetWrap(PVR_WRAP_CLAMP);                    /* sky face UVs are 0..1 */
	PVR_SetDepthWrite(PVR_DEPTH_OFF);          /* never occlude the world */
	PVR_RestoreWorldMatrix();

	for (i = 0; i < PVR_SKY_FACES; i++) {
		image_t *img = sky_images[i];
		vec3_t quad[4];
		shz_vec4_t clip[4];
		/* face as 2 triangles; routed through the shared near-plane
		 * clipper so a face crossing the near plane is clipped, never
		 * abandoned mid-strip (an unterminated strip desyncs the TA
		 * stream and corrupts every primitive submitted after it). */
		static const int tris[PVR_SKY_TRIS][3] = { {0, 1, 2}, {0, 2, 3} };
		static const uint32_t white = PVR_WHITE_ARGB;
		int k, tri;

		if (!img || !img->pvr_vram)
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

		PVR_BindTexture(img);
		PVR_FlushState();

		for (tri = 0; tri < PVR_SKY_TRIS; tri++) {
			int a = tris[tri][0], b = tris[tri][1], c = tris[tri][2];
			PVR_ClipAndSubmitTriangle(clip[a], clip[b], clip[c],
						  s_sky_uv[i][a][0], s_sky_uv[i][a][1],
						  s_sky_uv[i][b][0], s_sky_uv[i][b][1],
						  s_sky_uv[i][c][0], s_sky_uv[i][c][1],
						  white, white, white);
		}
	}

	PVR_SetDepthWrite(-1);                   /* back to OP-writes default */

	Metrics_End();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */