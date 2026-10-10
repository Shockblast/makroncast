/*
 * Makroncast - pvr_shadow.c
 *
 * Blob shadows (r_shadows == 2) for the native PVR renderer.
 *
 * R_DrawBlobShadows (refresh/r_shadows.c, shared) traces the ground under
 * each entity and calls the draw_quad callback for every valid shadow. The
 * GL build draws the blob as an MD2 model; the PVR emits a flat dark disc
 * instead -- a single camera-independent quad oriented to the ground normal
 * (same axes as the GL build via AngleVectors2, PITCH+90), untextured
 * (pvr_poly_cxt_col), translucent black in the TR list with SRC_ALPHA blend
 * and depth READ-ONLY so overlapping shadows blend instead of z-fighting.
 *
 * The disc is emitted as two triangles through the shared near-plane clip
 * (PVR_ClipAndSubmitTriangle) so a shadow crossing the camera cannot hang
 * the Tile Accelerator.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#include <math.h>

#define PVR_SHADOW_DISC_SEGS 12

/*
 * PVR_DrawBlobShadowQuad -- one blob shadow as a flat dark disc.
 * Oriented to the ground normal; opaque 0 alpha -> silhouette. Mirrors the
 * GL callback (gl_main.c R_DrawBlobShadowQuad) which uses the blob MD2 with
 * AngleVectors2(normal) + PITCH 90.
 */
void PVR_DrawBlobShadowQuad(const blobshadow_t *shadow)
{
	vec3_t angles, up, right;
	vec3_t center;
	float a8, argb;
	shz_vec4_t clip[PVR_SHADOW_DISC_SEGS + 1];
	int i;

	if (!shadow || !shadow->valid || shadow->radius <= 0.0f)
		return;

	/* orient a billboard frame to the ground normal (same as GL) */
	AngleVectors2(shadow->normal, angles);
	angles[PITCH] += 90;
	AngleVectors(angles, up, right, NULL);

	VectorCopy(shadow->origin, center);
	center[2] += 0.5f;

	a8 = shadow->alpha * 255.0f;
	if (a8 > 255) a8 = 255;
	argb = ((uint32_t)a8 << 24);          /* black, alpha */

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(0x0302, 0x0303);      /* GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA */
	PVR_BindTexture(NULL);             /* untextured: pvr_poly_cxt_col */
	PVR_FlushState();

	PVR_RestoreWorldMatrix();

	/* disc rim (world space), center fan */
	{
		shz_vec4_t in = shz_vec4_init(center[0], center[1], center[2], 1.0f);
		clip[0] = shz_xmtrx_transform_vec4(in);
	}
	if (clip[0].w < clip[0].z + PVR_NEAR_CLIP_EPSILON)
		return;

	for (i = 0; i < PVR_SHADOW_DISC_SEGS; i++)
	{
		float a = i / (float)PVR_SHADOW_DISC_SEGS * 2.0f * (float)M_PI;
		float x = center[0] + right[0] * cosf(a) * shadow->radius
			  + up[0] * sinf(a) * shadow->radius;
		float y = center[1] + right[1] * cosf(a) * shadow->radius
			  + up[1] * sinf(a) * shadow->radius;
		float z = center[2] + right[2] * cosf(a) * shadow->radius
			  + up[2] * sinf(a) * shadow->radius;
		shz_vec4_t in = shz_vec4_init(x, y, z, 1.0f);
		clip[i + 1] = shz_xmtrx_transform_vec4(in);
	}

	for (i = 0; i < PVR_SHADOW_DISC_SEGS; i++)
	{
		int j = (i == PVR_SHADOW_DISC_SEGS - 1) ? 1 : i + 2;
		PVR_ClipAndSubmitTriangle(clip[0], clip[i + 1], clip[j],
					  0, 0, 0, 0, 0, 0,
					  argb, argb, argb);
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */