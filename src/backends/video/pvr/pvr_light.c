/*
 * Makroncast - pvr_light.c
 *
 * Dynamic light rendering for the native PVR renderer.
 *
 * Mirrors gl_light.c R_RenderDlights: r_flashblend draws each dlight as an
 * additive Gouraud disc (a fan of 16 triangles, bright center fading to black
 * at the rim) with additive blending and no depth write. The PVR has no GL
 * triangle fans, so the fan is emitted as explicit triangles / 4-vertex
 * strips in the TR list (blend ONE/ONE), untextured (pvr_poly_cxt_col),
 * depth test on / write off. Fully-visible discs take a fast path that
 * projects the 18 unique vertices once and emits paired 4-vertex strips;
 * straddling discs fall back to the shared per-triangle near-plane clip
 * (PVR_ClipAndSubmitTriangle) so a light crossing the camera cannot hang
 * the Tile Accelerator.
 *
 * Per-vertex world lighting from the static lightmap + dlights is handled in
 * pvr_surf.c PVR_LightVertex (single MODULATE pass); this module only draws
 * the classic flashblend glow discs.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

/*
 * PVR_RenderDlights -- additive Gouraud discs around each dlight origin.
 * Mirrors gl_light.c R_RenderDlight (fan of 18 verts: center + 17 rim) as
 * explicit triangles. Uses the world MVP (XMTRX) so each rim vertex is
 * transformed + near-plane clipped via the shared clip path.
 */
void PVR_RenderDlights(void)
{
	int i, j, k, q;
	dlight_t *l;
	shz_vec4_t clip[R_DLIGHT_FAN_SEGS + 2];
	shz_vec4_t in;
	float sx[R_DLIGHT_FAN_SEGS + 2];
	float sy[R_DLIGHT_FAN_SEGS + 2];
	float sz[R_DLIGHT_FAN_SEGS + 2];
	uint32_t sc[R_DLIGHT_FAN_SEGS + 2];
	pvr_vertex_t *vp;
	uint32_t dr;
	const float *trig;
	qboolean started;
	qboolean all_front;

	if (!r_flashblend || !r_flashblend->value)
		return;

	trig = R_DlightFanTrig();

	/* TA strip discipline (see R_DrawStringRow): the per-light cull and
	 * center-front tests below skip lights that would emit nothing, so
	 * flush lazily on the first light that passes -- a header followed
	 * by zero verts wedges the TA with no IRQ. A front center guarantees
	 * emission (every fan tri contains it, the clipper emits clipped or
	 * whole), so flushing here is airtight. */
	started = false;

	PVR_RestoreWorldMatrix();

	for (i = 0, l = r_newrefdef.dlights; i < r_newrefdef.num_dlights; i++, l++)
	{
		vec3_t mins, maxs;
		float rad;
		float ox, oy, oz;
		float rx, ry, rz, ux, uy, uz;
		float ca, sa, a;
		float invw;
		int cr_255, cg_255, cb_255;
		uint32_t c0, cr;
		int vi[4];

		if (l->intensity <= 0.0f)
			continue;

		/* Disc vertices lie within rad of the origin (not intensity):
		 * tight box culls off-screen lights earlier. */
		rad = l->intensity * R_DLIGHT_RADIUS_SCALE;
		VectorSet(mins, l->origin[0] - rad, l->origin[1] - rad, l->origin[2] - rad);
		VectorSet(maxs, l->origin[0] + rad, l->origin[1] + rad, l->origin[2] + rad);

		if (R_CullBox(mins, maxs, frustum))
			continue;

		/* center vertex (behind the near plane -> drop the whole disc) */
		in = shz_vec4_init(l->origin[0] - vpn[0] * rad,
				   l->origin[1] - vpn[1] * rad,
				   l->origin[2] - vpn[2] * rad, 1.0f);
		clip[0] = shz_xmtrx_transform_vec4(in);
		if (clip[0].w < clip[0].z + PVR_NEAR_CLIP_EPSILON)
			continue;

		if (!started)
		{
			PVR_ListBegin(PVR_LIST_TR_POLY);
			PVR_SetBlend(PVR_GL_ONE, PVR_GL_ONE);      /* additive */
			PVR_BindTexture(NULL);             /* untextured: pvr_poly_cxt_col */
			PVR_FlushState();
			started = true;
		}

		/* rim vertices (already in clip space). Pre-scale the basis by rad
		 * once per light and use the shared trig table. */
		ox = l->origin[0];
		oy = l->origin[1];
		oz = l->origin[2];
		rx = vright[0] * rad;
		ry = vright[1] * rad;
		rz = vright[2] * rad;
		ux = vup[0] * rad;
		uy = vup[1] * rad;
		uz = vup[2] * rad;
		all_front = true;
		for (j = 0; j <= R_DLIGHT_FAN_SEGS; j++)
		{
			if (trig)
			{
				ca = trig[j * 2 + 0];
				sa = trig[j * 2 + 1];
			}
			else
			{
				a = (float)j / (float)R_DLIGHT_FAN_SEGS * 6.2831853f;
				ca = shz_cosf(a);
				sa = shz_sinf(a);
			}
			in = shz_vec4_init(ox + rx * ca + ux * sa,
					   oy + ry * ca + uy * sa,
					   oz + rz * ca + uz * sa, 1.0f);
			clip[j + 1] = shz_xmtrx_transform_vec4(in);
			if (clip[j + 1].w < clip[j + 1].z + PVR_NEAR_CLIP_EPSILON)
				all_front = false;
		}

		/* center color = light color * 51/255 (as gl_light.c), rim = black */
		cr_255 = (int)(l->color[0] * R_DLIGHT_CENTER_SCALE); if (cr_255 > PVR_CHANNEL_MAX) cr_255 = PVR_CHANNEL_MAX;
		cg_255 = (int)(l->color[1] * R_DLIGHT_CENTER_SCALE); if (cg_255 > PVR_CHANNEL_MAX) cg_255 = PVR_CHANNEL_MAX;
		cb_255 = (int)(l->color[2] * R_DLIGHT_CENTER_SCALE); if (cb_255 > PVR_CHANNEL_MAX) cb_255 = PVR_CHANNEL_MAX;
		c0 = PVR_PackARGB(PVR_CHANNEL_MAX, cr_255, cg_255, cb_255);
		cr = PVR_OPAQUE_BLACK_ARGB;

		if (all_front)
		{
			/* Fully-visible disc: same topology as the clipped path, but
			 * project each unique vertex once (18 reciprocals instead of
			 * 48) and pair adjacent fan triangles into 4-vertex strips
			 * (32 submitted verts and 8 strips instead of 48 verts and
			 * 16 EOL-terminated triangles). Strip order [Rk, Rk+1, C,
			 * Rk+2] yields triangles (C,Rk,Rk+1) and (C,Rk+1,Rk+2),
			 * matching the per-triangle winding and Gouraud colors. */
			for (j = 0; j <= R_DLIGHT_FAN_SEGS + 1; j++)
			{
				PVR_EMITV_INVW(clip[j].w, invw);
				sx[j] = clip[j].x * invw;
				sy[j] = clip[j].y * invw;
				sz[j] = invw + pvr_depth_bias;
				sc[j] = (j == 0) ? c0 : cr;
			}

			dr = pvr_dr_addr;
			for (k = 0; k < R_DLIGHT_FAN_SEGS; k += 2)
			{
				vi[0] = k + 1;
				vi[1] = k + 2;
				vi[2] = 0;
				vi[3] = k + 3;
				for (q = 0; q < 4; q++)
				{
					dr ^= 32;
					vp = (pvr_vertex_t *)(uintptr_t)dr;
					vp->flags = (q == 3) ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
					vp->x = sx[vi[q]];
					vp->y = sy[vi[q]];
					vp->z = sz[vi[q]];
					vp->u = 0.0f;
					vp->v = 0.0f;
					vp->argb = sc[vi[q]];
					vp->oargb = 0;
					pvr_dr_commit(vp);
				}
			}
			pvr_dr_addr = dr;
		}
		else
		{
			for (k = 0; k < R_DLIGHT_FAN_SEGS; k++)
				PVR_ClipAndSubmitTriangle(clip[0], clip[k + 1], clip[k + 2],
							  0, 0, 0, 0, 0, 0,
							  c0, cr, cr);
		}
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */
