/*
 * Makroncast - pvr_shadow.c
 *
 * Blob shadows (r_shadows == 2) for the native PVR renderer.
 *
 * R_DrawBlobShadows (refresh/r_shadows.c, shared) traces the ground under
 * each entity and calls the draw_quad callback for every valid shadow.
 * Mirrors the GL callback (gl_main.c R_DrawBlobShadowQuad): draws the blob
 * as the tris.md2 model with its skin, oriented to the ground normal
 * (AngleVectors2 + PITCH 90), translucent + fullbright. The PVR alias path
 * emits into the TR list, which never writes depth (pvr_context.c), so
 * overlapping shadows blend instead of z-fighting -- same as GL's
 * glDepthMask(FALSE).
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

static model_t *blob_shadow_model;
static int blob_shadow_model_generation = -1;   /* invalid: forces first load */

/*
 * PVR_DrawBlobShadowQuad -- one blob shadow as the blob MD2 model.
 * Same fake-entity setup as the GL build: origin lifted 0.5, scale from
 * radius, RF_TRANSLUCENT | RF_FULLBRIGHT | RF_NOSHADOW, frame 0.
 */
void PVR_DrawBlobShadowQuad(const blobshadow_t *shadow)
{
	entity_t ent;
	int gen;

	if (!shadow || !shadow->valid || shadow->radius <= 0.0f)
		return;

	/* Failed registration this generation: don't retry per quad. The
	 * !blob_shadow_model clause below would otherwise re-enter the
	 * load block for every shadow of every frame. */
	gen = R_GetImageGeneration();
	if (!blob_shadow_model && blob_shadow_model_generation == gen)
		return;

	if (!blob_shadow_model ||
		strcmp(blob_shadow_model->name, "models/objects/blob_shadow/tris.md2") ||
		!blob_shadow_model->extradata ||
		blob_shadow_model->type != mod_alias ||
		blob_shadow_model_generation != R_GetImageGeneration())
	{
		blob_shadow_model = R_RegisterModel("models/objects/blob_shadow/tris.md2");
		if (!blob_shadow_model)
		{
			/* Record the attempt: without it every shadow quad in
			 * the frame retries registration/load. A later image
			 * generation change re-arms the retry. */
			blob_shadow_model_generation = R_GetImageGeneration();
			return;
		}
		blob_shadow_model_generation = R_GetImageGeneration();
	}

	Mem_Zero(&ent, sizeof(ent));
	ent.model = blob_shadow_model;
	VectorCopy(shadow->origin, ent.origin);
	ent.origin[2] += PVR_SHADOW_LIFT;
	ent.alpha = shadow->alpha;
	ent.scale = shadow->radius / PVR_SHADOW_BASE_RADIUS;
	ent.flags = RF_TRANSLUCENT | RF_FULLBRIGHT | RF_NOSHADOW;
	ent.frame = 0;
	ent.oldframe = 0;
	ent.backlerp = 0;

	AngleVectors2(shadow->normal, ent.angles);
	ent.angles[PITCH] += PVR_SHADOW_FLAT_PITCH;

	PVR_DrawAliasModel(&ent, blob_shadow_model, true);
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */
