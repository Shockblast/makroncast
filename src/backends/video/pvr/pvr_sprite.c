/*
 * Makroncast - pvr_sprite.c
 *
 * Sprite (SP2) rendering for the native PVR renderer (Fase 1).
 *
 * A sprite is a camera-facing quad built from the frame's width/height/origin
 * and the camera axes (vup/vright), drawn with the world MVP (no entity
 * transform -- billboards are already in world space). Mirrors the GL
 * R_DrawSpriteModel (gl_main.c). Opaque sprites go to the OP list, translucent
 * (alpha) to the TR list with SRCALPHA blending.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define PVR_SPRITE_ALPHA_SRC 0x0302   /* GL_SRC_ALPHA */
#define PVR_SPRITE_ALPHA_DST 0x0303   /* GL_ONE_MINUS_SRC_ALPHA */

void PVR_DrawSpriteModel(entity_t *currententity, const model_t *currentmodel)
{
	dsprite_t *psprite;
	dsprframe_t *frame;
	image_t *skin;
	vec3_t point[4];
	float alpha = 1.0f;
	float *up, *right;
	uint32_t argb;
	int i;

	psprite = (dsprite_t *)currentmodel->extradata;
	if (!psprite || psprite->numframes <= 0)
		return;

	currententity->frame %= psprite->numframes;
	frame = &psprite->frames[currententity->frame];

	if (currententity->flags & RF_TRANSLUCENT)
		alpha = currententity->alpha;

	skin = currentmodel->skins[currententity->frame];
	if (!skin)
		skin = r_notexture;
	if (!skin->pvr_vram)
		return;

	/* camera-facing quad */
	up = vup;
	right = vright;

	VectorMA(currententity->origin, -frame->origin_y, up, point[0]);
	VectorMA(point[0], -frame->origin_x, right, point[0]);

	VectorMA(currententity->origin, frame->height - frame->origin_y, up, point[1]);
	VectorMA(point[1], -frame->origin_x, right, point[1]);

	VectorMA(currententity->origin, frame->height - frame->origin_y, up, point[2]);
	VectorMA(point[2], frame->width - frame->origin_x, right, point[2]);

	VectorMA(currententity->origin, -frame->origin_y, up, point[3]);
	VectorMA(point[3], frame->width - frame->origin_x, right, point[3]);

	/* world MVP is loaded for the world pass; billboards use it directly */
	PVR_RestoreWorldMatrix();

	if (alpha < 1.0f)
	{
		PVR_ListBegin(PVR_LIST_TR_POLY);
		PVR_SetBlend(PVR_SPRITE_ALPHA_SRC, PVR_SPRITE_ALPHA_DST);
	}
	else
	{
		PVR_ListBegin(PVR_LIST_OP_POLY);
		PVR_SetBlend(0x0001, 0x0000);
	}
	PVR_SetTexEnv(0x1E01);            /* GL_REPLACE: skin straight */
	PVR_BindTexture(skin);
	PVR_FlushState();

	argb = 0xff000000u | ((uint32_t)(alpha * 255.0f) << 24);

	/* 2 triangles (fan) */
	{
		static const float tex[4][2] = {
			{0, 1}, {0, 0}, {1, 0}, {1, 1}
		};
		static const int fan[3][2] = { {0,1}, {1,2}, {2,3} };
		int tri;

		for (tri = 0; tri < 3; tri++) {
			for (i = 0; i < 3; i++) {
				int vi = fan[tri][i];
				pvr_vertex_t *vp = pvr_dr_target(NULL);
				shz_vec4_t in = shz_vec4_init(point[vi][0], point[vi][1], point[vi][2], 1.0f);
				shz_vec4_t clip = shz_xmtrx_transform_vec4(in);
				float invw = 1.0f / clip.w;

				if (clip.w < clip.z + PVR_NEAR_CLIP_EPSILON) {
					/* primitive clipped: bail the whole sprite */
					return;
				}

				vp->flags = (i == 2) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
				vp->x = clip.x * invw;
				vp->y = clip.y * invw;
				vp->z = invw;
				vp->u = tex[vi][0];
				vp->v = tex[vi][1];
				vp->argb = argb;
				vp->oargb = 0;
				pvr_dr_commit(vp);
			}
		}
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */