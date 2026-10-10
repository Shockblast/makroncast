/*
 * Makroncast - pvr_particle.c
 *
 * Particle rendering for the native PVR renderer (Fase 1).
 *
 * Quake2's GL points path draws untextured, alpha-blended colored points; the
 * PVR has no point primitives, so each particle becomes a small camera-facing
 * colored quad in the TR list (SRCALPHA blend). Mirrors R_DrawParticles'
 * point path: color = pal_base[p->color], alpha = p->alpha.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define PVR_PART_BLEND_SRC 0x0302   /* GL_SRC_ALPHA */
#define PVR_PART_BLEND_DST 0x0303   /* GL_ONE_MINUS_SRC_ALPHA */

/* Fixed world-space quad size per particle (the GL point path scales a pixel
 * size; a fixed unit size is a good enough F1 approximation). */
#define PVR_PARTICLE_SIZE 8.0f

void PVR_DrawParticles(void)
{
	int i;
	const particle_t *p;

	if (r_newrefdef.num_particles <= 0)
		return;

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_PART_BLEND_SRC, PVR_PART_BLEND_DST);
	PVR_BindTexture(NULL);            /* untextured: pvr_poly_cxt_col */
	PVR_FlushState();

	PVR_RestoreWorldMatrix();

	for (i = 0, p = r_newrefdef.particles; i < r_newrefdef.num_particles; i++, p++) {
		uint32_t c = pal_base[p->color & 0xff];
		uint32_t a = (uint32_t)(p->alpha * 255.0f) & 0xff;
		uint32_t argb = (a << 24) | ((c & 0x0000ff) << 16) | (c & 0x00ff00) | ((c >> 16) & 0xff);
		float hs = PVR_PARTICLE_SIZE * 0.5f;
		vec3_t quad[4];

		VectorMA(p->origin, -hs, vup, quad[0]);
		VectorMA(quad[0], -hs, vright, quad[0]);
		VectorMA(p->origin, -hs, vup, quad[1]);
		VectorMA(quad[1],  hs, vright, quad[1]);
		VectorMA(p->origin,  hs, vup, quad[2]);
		VectorMA(quad[2],  hs, vright, quad[2]);
		VectorMA(p->origin,  hs, vup, quad[3]);
		VectorMA(quad[3], -hs, vright, quad[3]);

		/* Quad as 2 triangles through the shared clipper: a particle
		 * crossing the near plane is clipped, never abandoned
		 * mid-strip (an unterminated strip desyncs the TA stream). */
		{
			static const int tris[2][3] = { {0, 1, 2}, {0, 2, 3} };
			shz_vec4_t cpts[4];
			int vi, tri;

			for (vi = 0; vi < 4; vi++) {
				shz_vec4_t in = shz_vec4_init(quad[vi][0], quad[vi][1], quad[vi][2], 1.0f);
				cpts[vi] = shz_xmtrx_transform_vec4(in);
			}

			for (tri = 0; tri < 2; tri++) {
				int a = tris[tri][0], b = tris[tri][1], c = tris[tri][2];
				PVR_ClipAndSubmitTriangle(cpts[a], cpts[b], cpts[c],
							  0, 0, 0, 0, 0, 0,
							  argb, argb, argb);
			}
		}
	}
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */