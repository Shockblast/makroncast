/*
 * Makroncast - pvr_sprite.c
 *
 * Sprite (SP2) rendering for the native PVR renderer.
 *
 * A sprite is a camera-facing quad built from the frame's width/height/origin
 * and the camera axes (vup/vright), drawn with the world MVP (no entity
 * transform -- billboards are already in world space). Mirrors the GL
 * R_DrawSpriteModel (gl_main.c). Alpha skins go to the TR list with
 * SRCALPHA blending (texel alpha drives, GL alpha-test parity); only
 * fully-opaque skins use the OP list, where the TA ignores texel alpha.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define PVR_SPRITE_ALPHA_SRC PVR_GL_SRC_ALPHA
#define PVR_SPRITE_ALPHA_DST PVR_GL_ONE_MINUS_SRC_ALPHA

/* Pass gate helper: an opaque entity whose current frame skin carries
 * alpha must be drawn in the translucent pass (TR list, texel alpha
 * drives the blend). The OP list ignores texel alpha, so drawing it in
 * the opaque pass would show the transparent texels as a black quad.
 * Read-only (unlike the draw path, it must not renumber the frame). */
qboolean
PVR_SpriteNeedsBlend(const entity_t *e, const model_t *m)
{
	dsprite_t *psprite;
	int f;
	image_t *skin;

	/* Mirror the draw decision exactly: a translucent entity with
	 * alpha == 1.0 and an opaque skin draws in OP, so the gate must
	 * not route it to the TR pass (where the OP reopen is dropped). */
	if ((e->flags & RF_TRANSLUCENT) != 0 && e->alpha < PVR_ALPHA_OPAQUE)
		return true;
	if (!m)
		return false;
	psprite = (dsprite_t *)m->extradata;
	if (!psprite || psprite->numframes <= 0 || !m->skins)
		return false;
	f = e->frame % psprite->numframes;
	if (f < 0)
		f += psprite->numframes;
	if (f >= m->numskins)
		return false;
	skin = m->skins[f];
	return skin && skin->transparent;
}

void
PVR_DrawSpriteModel(entity_t *currententity, const model_t *currentmodel)
{
	dsprite_t *psprite;
	dsprframe_t *frame;
	image_t *skin;
	vec3_t point[4];
	shz_vec4_t clip[4];
	float alpha = PVR_ALPHA_OPAQUE;
	float *up, *right;
	uint32_t argb;
	int i;

	psprite = (dsprite_t *)currentmodel->extradata;
	if (!psprite || psprite->numframes <= 0 || !currentmodel->skins)
		return;

	currententity->frame %= psprite->numframes;
	if (currententity->frame < 0)
		currententity->frame += psprite->numframes;
	if (currententity->frame >= currentmodel->numskins)
		return;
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

	/* TA strip discipline: a sprite fully behind the near plane drops
	 * both tris in the clipper below, leaving a header with zero verts
	 * (permanent wedge, no IRQ). All four corners behind is exactly the
	 * full-drop case, so skip before opening any list. */
	for (i = 0; i < 4; i++) {
		shz_vec4_t in = shz_vec4_init(point[i][0], point[i][1], point[i][2], 1.0f);
		clip[i] = shz_xmtrx_transform_vec4(in);
	}
	for (i = 0; i < 4; i++)
		if (clip[i].w >= clip[i].z + PVR_NEAR_CLIP_EPSILON)
			break;
	if (i == 4)
		return;

	if (alpha < PVR_ALPHA_OPAQUE)
	{
		/* Entity fade (RF_TRANSLUCENT): vertex alpha drives the blend,
		 * so the texenv must modulate alpha and the vertex colour must
		 * carry the fade (0xff000000 | a<<24 is always opaque black). */
		PVR_ListBegin(PVR_LIST_TR_POLY);
		PVR_SetBlend(PVR_SPRITE_ALPHA_SRC, PVR_SPRITE_ALPHA_DST);
		PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA);
		argb = PVR_PackARGB(PVR_Alpha8(alpha), PVR_CHANNEL_MAX,
			PVR_CHANNEL_MAX, PVR_CHANNEL_MAX);
	}
	else if (skin->transparent)
	{
		/* Opaque entity with an alpha-carrying skin: texel alpha drives
		 * the blend. The OP list ignores texel alpha, which shows the
		 * transparent texels as a black quad (GL parity: alpha-test). */
		PVR_ListBegin(PVR_LIST_TR_POLY);
		PVR_SetBlend(PVR_SPRITE_ALPHA_SRC, PVR_SPRITE_ALPHA_DST);
		PVR_SetTexEnv(PVR_GL_REPLACE);
		argb = PVR_WHITE_ARGB;
	}
	else
	{
		PVR_ListBegin(PVR_LIST_OP_POLY);
		PVR_SetBlend(PVR_GL_ONE, PVR_GL_ZERO);
		PVR_SetTexEnv(PVR_GL_REPLACE);
		argb = PVR_WHITE_ARGB;
	}
	PVR_SetWrap(PVR_WRAP_CLAMP);                   /* billboard 0..1 */
	PVR_BindTexture(skin);

	/* Quad as one 4-vertex strip when fully in front of the near plane
	 * (PVR_ClipAndSubmitQuad), with the clipped fallback for straddlers.
	 * Pass corners (1,2,3,0) so the helper's shared diagonal (p1,p3)
	 * matches the original (0,1,2)+(0,2,3) triangles and winding in both
	 * paths. */
	{
		static const float tex[4][2] = {
			{0, 1}, {0, 0}, {1, 0}, {1, 1}
		};

		/* Pass corners (1,2,3,0): PVR_ClipAndSubmitQuad emits the
		 * shared diagonal (p1,p3), which then matches the original
		 * (0,1,2)+(0,2,3) triangles and winding in both the strip
		 * and the clipped fallback. */
		PVR_ClipAndSubmitQuad(clip[1], clip[2], clip[3], clip[0],
				      tex[1][0], tex[1][1],
				      tex[2][0], tex[2][1],
				      tex[3][0], tex[3][1],
				      tex[0][0], tex[0][1],
				      argb, argb, argb, argb);
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */