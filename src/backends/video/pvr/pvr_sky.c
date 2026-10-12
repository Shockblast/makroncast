/*
 * Makroncast - pvr_sky.c
 *
 * Sky rendering for the native PVR renderer (Fase 1).
 *
 * A camera-centered cube (the sky is at infinity, so the box follows the
 * viewer) textured with the 6 env faces loaded by R_SetSky (sky_images in
 * r_sky.c). Drawn first in the OP list with depth write ON, so the world
 * occludes it normally. Face order matches sky_images: rt/bk/lf/ft/up/dn.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define SKY_DIST 1000.0f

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

	PVR_ListBegin(PVR_LIST_OP_POLY);
	PVR_SetBlend(0x0001, 0x0000);      /* GL_ONE, GL_ZERO: opaque */
	PVR_SetTexEnv(0x1E01);             /* GL_REPLACE: unlit sky */
	PVR_SetWrap(1);                    /* CLAMP: sky face UVs are 0..1 */
	PVR_RestoreWorldMatrix();

	for (i = 0; i < 6; i++) {
		image_t *img = sky_images[i];
		vec3_t quad[4];
		shz_vec4_t clip[4];
		/* face as 2 triangles; routed through the shared near-plane
		 * clipper so a face crossing the near plane is clipped, never
		 * abandoned mid-strip (an unterminated strip desyncs the TA
		 * stream and corrupts every primitive submitted after it). */
		static const int tris[2][3] = { {0, 1, 2}, {0, 2, 3} };
		static const uint32_t white = 0xffffffffu;
		int k, tri;

		if (!img || !img->pvr_vram)
			continue;

		for (k = 0; k < 4; k++) {
			shz_vec4_t in;
			quad[k][0] = r_origin[0] + s_sky_faces[i][k * 3 + 0] * SKY_DIST;
			quad[k][1] = r_origin[1] + s_sky_faces[i][k * 3 + 1] * SKY_DIST;
			quad[k][2] = r_origin[2] + s_sky_faces[i][k * 3 + 2] * SKY_DIST;
			in = shz_vec4_init(quad[k][0], quad[k][1], quad[k][2], 1.0f);
			clip[k] = shz_xmtrx_transform_vec4(in);
		}

		PVR_BindTexture(img);
		PVR_FlushState();

		for (tri = 0; tri < 2; tri++) {
			int a = tris[tri][0], b = tris[tri][1], c = tris[tri][2];
			PVR_ClipAndSubmitTriangle(clip[a], clip[b], clip[c],
						  s_sky_uv[i][a][0], s_sky_uv[i][a][1],
						  s_sky_uv[i][b][0], s_sky_uv[i][b][1],
						  s_sky_uv[i][c][0], s_sky_uv[i][c][1],
						  white, white, white);
		}
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */