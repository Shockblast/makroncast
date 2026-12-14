/*
 * Makroncast - pvr_particle.c
 *
 * Particle rendering for the native PVR renderer.
 *
 * Textured camera-facing quads in the TR list (SRCALPHA blend), mirroring
 * the GL R_DrawParticles2 path: size from R_ParticleAxes
 * (r_particle_size * 0.0375 * distance scale), color from
 * R_ParticleColorGamma (palette + gamma + alpha), UVs with the same 1-pixel
 * inset the GL build uses for CLAMP. Texenv is MODULATEALPHA so the
 * per-particle lifetime fade (vertex alpha) multiplies the dot texture,
 * exactly like GL_MODULATE does (A_tex * A_vert). The PVR has no point primitives, so this
 * is the always-on equivalent of r_particle_method == 1; the att_a/b/c and
 * min/max cvars only drive the GL_POINT path and are intentionally ignored
 * here, exactly like the GL quad path ignores them.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define PVR_PART_BLEND_SRC PVR_GL_SRC_ALPHA
#define PVR_PART_BLEND_DST PVR_GL_ONE_MINUS_SRC_ALPHA

void PVR_DrawParticles(void)
{
	int i;
	const particle_t *p;
	vec3_t up, right;

	if (r_newrefdef.num_particles <= 0)
		return;

	Metrics_Begin("R_DrawParticles");

	/* Live rebuild when the user toggles round/square (mirrors the GL
	 * R_BeginFrame handling of r_particle_square->modified). */
	if (r_particle_square && r_particle_square->modified)
	{
		R_InitParticleTexture();
		r_particle_square->modified = false;
	}

	/* Tripwire + self-heal: image_t slots are recycled, so a stale
	 * r_particletexture pointer can end up naming another texture (e.g.
	 * the blaster bolt skin) after its slot was freed and reclaimed.
	 * Detect it (once per registration sequence) and re-upload instead of
	 * sampling the intruder. The serial log tells us which texture took
	 * the slot, pointing at the freeing path to fix. */
	{
		static int heal_seq = -1;
		qboolean corrupt = (!r_particletexture ||
			strcmp(r_particletexture->name, "***particle***") != 0);

		if (corrupt && heal_seq != registration_sequence)
		{
			heal_seq = registration_sequence;
			Com_Printf("PVR particles: texture slot lost to '%s', re-uploading\n",
				r_particletexture ? r_particletexture->name : "(null)");
			R_InitParticleTexture();
		}
	}

	PVR_ListBegin(PVR_LIST_TR_POLY);
	PVR_SetBlend(PVR_PART_BLEND_SRC, PVR_PART_BLEND_DST);
	PVR_SetTexEnv(PVR_TEXENV_MODULATEALPHA); /* texel * vertex, ALPHA TOO:
						 * plain MODULATE takes alpha from
						 * the texture only and drops the
						 * per-particle lifetime fade. */
	PVR_SetWrap(PVR_WRAP_CLAMP);                   /* full-quad 0..1 UVs */
	if (r_particletexture && r_particletexture->pvr_vram)
		PVR_BindTexture(r_particletexture);
	else
		PVR_BindTexture(NULL);    /* VRAM OOM fallback: untextured quad */
	/* No flush: the clipper flushes lazily on the first particle in
	 * front of the near plane (all-dropped particles must not strand
	 * a header). */

	PVR_RestoreWorldMatrix();

	for (i = 0, p = r_newrefdef.particles; i < r_newrefdef.num_particles; i++, p++) {
		byte color[4];
		uint32_t argb;
		vec3_t quad[4];
		static const float tex[4][2] = {
			{ R_PARTICLE_UV0, R_PARTICLE_UV0 },
			{ R_PARTICLE_UV1, R_PARTICLE_UV0 },
			{ R_PARTICLE_UV1, R_PARTICLE_UV1 },
			{ R_PARTICLE_UV0, R_PARTICLE_UV1 }
		};

		R_ParticleAxes(up, right, p);
		R_ParticleColorGamma(p, color);
		argb = PVR_PackARGB(color[3], color[0], color[1], color[2]);

		/* Camera-facing quad corners: origin, origin+up, origin+up+right,
		 * origin+right (same layout as R_DrawParticles2, single quad). */
		VectorCopy(p->origin, quad[0]);
		VectorAdd(p->origin, up, quad[1]);
		VectorAdd(quad[1], right, quad[2]);
		VectorAdd(p->origin, right, quad[3]);

		/* Quad as ONE 4-vertex strip through the shared clipper
		 * (PVR_ClipAndSubmitQuad): 4 vertices and one sort object
		 * instead of 6 vertices and two objects for the same two
		 * triangles. A particle crossing the near plane is still
		 * clipped by the triangle fallback, never abandoned
		 * mid-strip (an unterminated strip desyncs the TA stream). */
		{
			shz_vec4_t cpts[4];
			int vi;

			for (vi = 0; vi < 4; vi++) {
				shz_vec4_t in = shz_vec4_init(quad[vi][0], quad[vi][1], quad[vi][2], 1.0f);
				cpts[vi] = shz_xmtrx_transform_vec4(in);
			}

			PVR_ClipAndSubmitQuad(cpts[0], cpts[1], cpts[2], cpts[3],
					      tex[0][0], tex[0][1],
					      tex[1][0], tex[1][1],
					      tex[2][0], tex[2][1],
					      tex[3][0], tex[3][1],
					      argb, argb, argb, argb);
		}
	}

	Metrics_End();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */
