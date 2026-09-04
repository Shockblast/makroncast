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
 * (world space, D = SKY_DIST); faces are ordered as sky_images[]. */
static const float s_sky_faces[6][12] = {
	/* rt (+X) */
	{  1,-1,-1,  1, 1,-1,  1, 1, 1,  1,-1, 1 },
	/* bk (-Y) */
	{ -1,-1,-1,  1,-1,-1,  1,-1, 1, -1,-1, 1 },
	/* lf (-X) */
	{ -1, 1,-1, -1,-1,-1, -1,-1, 1, -1, 1, 1 },
	/* ft (+Y) */
	{ -1, 1,-1,  1, 1,-1,  1, 1, 1, -1, 1, 1 },
	/* up (+Z) */
	{ -1,-1, 1,  1,-1, 1,  1, 1, 1, -1, 1, 1 },
	/* dn (-Z) */
	{ -1, 1,-1,  1, 1,-1,  1,-1,-1, -1,-1,-1 },
};

static const float s_sky_uv[4][2] = {
	{0, 0}, {1, 0}, {1, 1}, {0, 1}
};

void PVR_DrawSky(void)
{
	int i;

	if (!sky_images[0])
		return;

	PVR_ListBegin(PVR_LIST_OP_POLY);
	PVR_SetBlend(0x0001, 0x0000);      /* GL_ONE, GL_ZERO: opaque */
	PVR_SetTexEnv(0x1E01);             /* GL_REPLACE: unlit sky */
	PVR_RestoreWorldMatrix();

	for (i = 0; i < 6; i++) {
		image_t *img = sky_images[i];
		vec3_t quad[4];
		int k, tri;

		if (!img || !img->pvr_vram)
			continue;

		for (k = 0; k < 4; k++) {
			quad[k][0] = r_origin[0] + s_sky_faces[i][k * 3 + 0] * SKY_DIST;
			quad[k][1] = r_origin[1] + s_sky_faces[i][k * 3 + 1] * SKY_DIST;
			quad[k][2] = r_origin[2] + s_sky_faces[i][k * 3 + 2] * SKY_DIST;
		}

		PVR_BindTexture(img);
		PVR_FlushState();

		for (tri = 0; tri < 2; tri++) {
			for (k = 0; k < 3; k++) {
				int vi;
				pvr_vertex_t *vp;
				shz_vec4_t in, clip;
				float invw;

				vi = (tri == 0)
					? ((k == 0) ? 0 : (k == 1) ? 1 : 2)
					: ((k == 0) ? 0 : (k == 1) ? 2 : 3);

				in = shz_vec4_init(quad[vi][0], quad[vi][1], quad[vi][2], 1.0f);
				clip = shz_xmtrx_transform_vec4(in);

				/* face behind the camera (or crossing near): skip the whole
				 * face -- the visible faces are the ones in front. */
				if (clip.w < clip.z + PVR_NEAR_CLIP_EPSILON) {
					tri = 2;              /* break outer loop */
					break;
				}

				invw = 1.0f / clip.w;
				vp = pvr_dr_target(NULL);
				vp->flags = (k == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
				vp->x = clip.x * invw;
				vp->y = clip.y * invw;
				vp->z = invw;
				vp->u = s_sky_uv[vi][0];
				vp->v = s_sky_uv[vi][1];
				vp->argb = 0xffffffff;
				vp->oargb = 0;
				pvr_dr_commit(vp);
			}
		}
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */