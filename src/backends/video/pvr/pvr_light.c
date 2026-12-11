/*
 * Makroncast - pvr_light.c
 *
 * Dynamic light rendering for the native PVR renderer.
 *
 * Mirrors gl_light.c R_RenderDlights: r_flashblend draws each dlight as an
 * additive Gouraud disc (a fan of 17 triangles, bright center fading to black
 * at the rim) with additive blending and no depth write. The PVR has no GL
 * triangle fans, so the fan is emitted as explicit triangles in the TR list
 * (blend ONE/ONE), untextured (pvr_poly_cxt_col), depth test on / write off.
 * Each triangle goes through the shared near-plane clip (PVR_ClipAndSubmitTriangle)
 * so a light crossing the camera cannot hang the Tile Accelerator.
 *
 * Per-vertex world lighting from the static lightmap + dlights is handled in
 * pvr_surf.c PVR_LightVertex (single MODULATE pass); this module only draws
 * the classic flashblend glow discs.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

/* Flashblend rim trig table (item 3): 17 fixed angles, cos/sin interleaved.
 * Lives in managed RAM (TAG_RENDERER, 136 B, measurable in Mem_Stats) instead
 * of .rodata, per RAM-budget policy (power2 16 MB). Built once, read-only
 * afterwards. Falls back to shz_sinf/cosf (FSCA, flag-independent) if the
 * alloc fails. */
static mem_buffer_t pvr_dlight_trig_buf = NULL;
static float *pvr_dlight_trig = NULL;

static void
PVR_DlightTrigEnsure(void)
{
	int j;
	size_t bytes;
	float *t;
	if (pvr_dlight_trig_buf)
		return;
	bytes = (size_t)(PVR_DLIGHT_FAN_SEGS + 1) * 2u * sizeof(float);
	pvr_dlight_trig_buf = Mem_BufferCreateDynamic("pvr_dlight_trig",
		bytes, bytes, TAG_RENDERER);
	if (!pvr_dlight_trig_buf)
		return;
	t = (float *)Mem_BufferData(pvr_dlight_trig_buf);
	if (!t)
		return;
	for (j = 0; j <= PVR_DLIGHT_FAN_SEGS; j++)
	{
		float a = (float)j / (float)PVR_DLIGHT_FAN_SEGS * 6.2831853f;
		t[j * 2 + 0] = shz_cosf(a);
		t[j * 2 + 1] = shz_sinf(a);
	}
	pvr_dlight_trig = t;
}

/*
 * PVR_RenderDlights -- additive Gouraud discs around each dlight origin.
 * Mirrors gl_light.c R_RenderDlight (fan of 18 verts: center + 17 rim) as
 * explicit triangles. Uses the world MVP (XMTRX) so each rim vertex is
 * transformed + near-plane clipped via the shared clip path.
 */
void PVR_RenderDlights(void)
{
	int i;
	dlight_t *l;
	shz_vec4_t clip[PVR_DLIGHT_FAN_SEGS + 2];
	int rim[PVR_DLIGHT_FAN_SEGS + 1];
	qboolean started;

	if (!r_flashblend || !r_flashblend->value)
		return;

	PVR_DlightTrigEnsure();

	/* TA strip discipline (see R_DrawStringRow): the per-light cull and
	 * center-front tests below skip lights that would emit nothing, so
	 * flush lazily on the first light that passes -- a header followed
	 * by zero verts wedges the TA with no IRQ. A front center guarantees
	 * emission (every fan tri contains it, the clipper emits clipped or
	 * whole), so flushing here is airtight. */
	started = false;

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_GL_ONE, PVR_GL_ONE);      /* additive */
	PVR_BindTexture(NULL);             /* untextured: pvr_poly_cxt_col */

	PVR_RestoreWorldMatrix();

	for (i = 0, l = r_newrefdef.dlights; i < r_newrefdef.num_dlights; i++, l++)
	{
		vec3_t mins, maxs;
		float rad;
		int j, k;
		uint32_t c0, cr;
		int cr_255, cg_255, cb_255;

		VectorSet(mins, l->origin[0] - l->intensity,
			  l->origin[1] - l->intensity,
			  l->origin[2] - l->intensity);
		VectorSet(maxs, l->origin[0] + l->intensity,
			  l->origin[1] + l->intensity,
			  l->origin[2] + l->intensity);

		if (R_CullBox(mins, maxs, frustum))
			continue;

		rad = l->intensity * PVR_DLIGHT_RADIUS_SCALE;

		/* center vertex (behind the near plane -> drop the whole disc) */
		{
			shz_vec4_t in = shz_vec4_init(l->origin[0] - vpn[0] * rad,
						       l->origin[1] - vpn[1] * rad,
						       l->origin[2] - vpn[2] * rad, 1.0f);
			clip[0] = shz_xmtrx_transform_vec4(in);
		}
		if (clip[0].w < clip[0].z + PVR_NEAR_CLIP_EPSILON)
			continue;

		if (!started)
		{
			PVR_FlushState();
			started = true;
		}

		/* rim vertices (already in clip space) */
		for (j = 0; j <= PVR_DLIGHT_FAN_SEGS; j++)
		{
			float ca, sa;
			float x, y, z;
			shz_vec4_t in;
			if (pvr_dlight_trig)
			{
				ca = pvr_dlight_trig[j * 2 + 0];
				sa = pvr_dlight_trig[j * 2 + 1];
			}
			else
			{
				float a = (float)j / (float)PVR_DLIGHT_FAN_SEGS * 6.2831853f;
				ca = shz_cosf(a);
				sa = shz_sinf(a);
			}
			x = l->origin[0] + vright[0] * ca * rad + vup[0] * sa * rad;
			y = l->origin[1] + vright[1] * ca * rad + vup[1] * sa * rad;
			z = l->origin[2] + vright[2] * ca * rad + vup[2] * sa * rad;
			in = shz_vec4_init(x, y, z, 1.0f);
			clip[j + 1] = shz_xmtrx_transform_vec4(in);
			rim[j] = j + 1;
		}

		/* center color = light color * 51/255 (as gl_light.c), rim = black */
		cr_255 = (int)(l->color[0] * PVR_DLIGHT_CENTER_SCALE); if (cr_255 > PVR_CHANNEL_MAX) cr_255 = PVR_CHANNEL_MAX;
		cg_255 = (int)(l->color[1] * PVR_DLIGHT_CENTER_SCALE); if (cg_255 > PVR_CHANNEL_MAX) cg_255 = PVR_CHANNEL_MAX;
		cb_255 = (int)(l->color[2] * PVR_DLIGHT_CENTER_SCALE); if (cb_255 > PVR_CHANNEL_MAX) cb_255 = PVR_CHANNEL_MAX;
		c0 = PVR_PackARGB(PVR_CHANNEL_MAX, cr_255, cg_255, cb_255);
		cr = PVR_OPAQUE_BLACK_ARGB;

		for (k = 0; k < PVR_DLIGHT_FAN_SEGS; k++)
			PVR_ClipAndSubmitTriangle(clip[0], clip[rim[k]], clip[rim[k + 1]],
						  0, 0, 0, 0, 0, 0,
						  c0, cr, cr);
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */