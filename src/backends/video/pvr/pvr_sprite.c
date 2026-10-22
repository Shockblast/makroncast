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

#define PVR_SPRITE_ALPHA_SRC PVR_GL_SRC_ALPHA
#define PVR_SPRITE_ALPHA_DST PVR_GL_ONE_MINUS_SRC_ALPHA

void PVR_DrawSpriteModel(entity_t *currententity, const model_t *currentmodel)
{
	dsprite_t *psprite;
	dsprframe_t *frame;
	image_t *skin;
	vec3_t point[4];
	float alpha = PVR_ALPHA_OPAQUE;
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

	Metrics_AccumulateCount("R_SpriteDraw", 1);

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

	if (alpha < PVR_ALPHA_OPAQUE)
	{
		PVR_ListBegin(PVR_LIST_TR_POLY);
		PVR_SetBlend(PVR_SPRITE_ALPHA_SRC, PVR_SPRITE_ALPHA_DST);
	}
	else
	{
		PVR_ListBegin(PVR_LIST_OP_POLY);
		PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);
	}
	PVR_SetTexEnv(PVR_GL_REPLACE);            /* skin straight */
	PVR_SetWrap(PVR_WRAP_CLAMP);                   /* billboard 0..1 */
	PVR_BindTexture(skin);
	PVR_FlushState();

	argb = PVR_OPAQUE_BLACK_ARGB | (PVR_Alpha8(alpha) << PVR_ALPHA_SHIFT);

	/* Quad as 2 triangles (0,1,2) + (0,2,3) through the shared clipper:
	 * a sprite crossing the near plane is clipped, never abandoned
	 * mid-strip (an unterminated strip desyncs the TA stream). This also
	 * replaces the old fan table, which read past its 2-wide rows. */
	{
		static const float tex[4][2] = {
			{0, 1}, {0, 0}, {1, 0}, {1, 1}
		};
		static const int tris[2][3] = { {0, 1, 2}, {0, 2, 3} };
		shz_vec4_t clip[4];
		int tri;

		for (i = 0; i < 4; i++) {
			shz_vec4_t in = shz_vec4_init(point[i][0], point[i][1], point[i][2], 1.0f);
			clip[i] = shz_xmtrx_transform_vec4(in);
		}

		for (tri = 0; tri < 2; tri++) {
			int a = tris[tri][0], b = tris[tri][1], c = tris[tri][2];
			PVR_ClipAndSubmitTriangle(clip[a], clip[b], clip[c],
						  tex[a][0], tex[a][1],
						  tex[b][0], tex[b][1],
						  tex[c][0], tex[c][1],
						  argb, argb, argb);
		}
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */