/*
 * Makroncast - pvr_particle.c
 *
 * Particle rendering for the native PVR renderer.
 *
 * Textured camera-facing quads in the TR list (SRCALPHA blend), mirroring
 * the GL R_DrawParticles2 path: size from R_ParticleAxes
 * (r_particle_size * 0.0375 * distance scale), color from
 * R_ParticleColorGamma (palette + gamma + alpha), UVs from the shared
 * texture contract (r_particle_uv0/1). Texenv is MODULATEALPHA so the
 * per-particle lifetime fade (vertex alpha) multiplies the dot texture,
 * exactly like GL_MODULATE does (A_tex * A_vert). The PVR has no point
 * primitives, so this is the always-on equivalent of r_particle_method == 1;
 * the att_a/b/c and min/max cvars only drive the GL_POINT path and are
 * intentionally ignored here, exactly like the GL quad path ignores them.
 *
 * Two emission paths:
 *  - legacy (pvr_particle_fast 0): builds world corners and goes through
 *    PVR_ClipAndSubmitQuad (4 full XMTRX transforms per particle).
 *  - fast (pvr_particle_fast 1): camera up/right are orthogonal to the view
 *    axis, so their clip-space transforms have w=z=0. Precompute M*(up,0) and
 *    M*(right,0) once per pass, transform only each particle origin (1 FTRV),
 *    test near plane once (all four corners share z/w => all-or-nothing),
 *    compute 1/w once, and emit the 4-vertex strip directly.
 */

#include "pvr_local.h"

#ifdef PLATFORM_DC
#ifdef RENDERER_PVR

#define PVR_PART_BLEND_SRC PVR_GL_SRC_ALPHA
#define PVR_PART_BLEND_DST PVR_GL_ONE_MINUS_SRC_ALPHA

static inline void
PVR_ParticleVert(uint32_t *dr, uint32_t flags, const shz_vec4_t *p,
		 float invw, float u, float v, uint32_t argb)
{
	pvr_vertex_t *vp;

	*dr ^= 32;
	vp = (pvr_vertex_t *)(uintptr_t)*dr;
	vp->flags = flags;
	vp->x = p->x * invw;
	vp->y = p->y * invw;
	vp->z = invw + pvr_depth_bias;
	vp->u = u;
	vp->v = v;
	vp->argb = argb;
	vp->oargb = 0;
	pvr_dr_commit(vp);
}

void PVR_DrawParticles(void)
{
	int i, vi;
	const particle_t *p;
	vec3_t up, right;
	vec3_t base;
	vec3_t quad[4];
	shz_vec4_t cpts[4];
	shz_vec4_t c, c0, c1, c2, c3;
	shz_vec4_t clip_up, clip_rg;
	byte color[4];
	uint32_t argb;
	uint32_t dr;
	qboolean centered;
	qboolean header_sent;
	float uv0, uv1;
	float f, invw;
	float ux, uy, rx, ry;

	if (r_newrefdef.num_particles <= 0)
		return;

	Metrics_Begin("R_DrawParticles");

	/* Live rebuild when the user toggles square/centered/look (mirrors the
	 * GL R_BeginFrame handling of these modified flags). */
	if ((r_particle_square && r_particle_square->modified) ||
	    (r_particle_centered && r_particle_centered->modified) ||
	    (r_particle_look && r_particle_look->modified))
	{
		R_InitParticleTexture();
		if (r_particle_square)
			r_particle_square->modified = false;
		if (r_particle_centered)
			r_particle_centered->modified = false;
		if (r_particle_look)
			r_particle_look->modified = false;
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
	/* No flush: the clipper/fast path flushes lazily on the first particle
	 * in front of the near plane (all-dropped particles must not strand
	 * a header). */

	PVR_RestoreWorldMatrix();

	centered = (r_particle_centered && r_particle_centered->value != 0);
	uv0 = r_particle_uv0;
	uv1 = r_particle_uv1;

	if (pvr_particle_fast && pvr_particle_fast->value)
	{
		/* Direction transforms (w=0): orthogonal to the view axis, so the
		 * clip z/w contributions are exactly zero. Zero them explicitly so
		 * all four corners share the origin's z/w (one near test, one invw). */
		clip_up = shz_xmtrx_transform_vec4(
			shz_vec4_init(vup[0], vup[1], vup[2], 0.0f));
		clip_rg = shz_xmtrx_transform_vec4(
			shz_vec4_init(vright[0], vright[1], vright[2], 0.0f));
		clip_up.z = clip_up.w = 0.0f;
		clip_rg.z = clip_rg.w = 0.0f;

		header_sent = false;
		dr = pvr_dr_addr;

		for (i = 0, p = r_newrefdef.particles;
		     i < r_newrefdef.num_particles; i++, p++)
		{
			c = shz_xmtrx_transform_vec4(
				shz_vec4_init(p->origin[0], p->origin[1],
					      p->origin[2], 1.0f));
			if (!(c.w >= c.z + PVR_NEAR_CLIP_EPSILON))
			{
				continue;
			}

			if (!header_sent)
			{
				PVR_FlushState();
				dr = pvr_dr_addr;
				header_sent = true;
			}

			f = R_ParticleScaleFactor(p);
			R_ParticleColorGamma(p, color);
			argb = PVR_PackARGB(color[3], color[0], color[1], color[2]);
			PVR_EMITV_INVW(c.w, invw);

			if (centered)
			{
				ux = clip_up.x * (f * 0.5f);
				uy = clip_up.y * (f * 0.5f);
				rx = clip_rg.x * (f * 0.5f);
				ry = clip_rg.y * (f * 0.5f);
				c0 = shz_vec4_init(c.x - ux - rx, c.y - uy - ry, c.z, c.w);
				c1 = shz_vec4_init(c.x + ux - rx, c.y + uy - ry, c.z, c.w);
				c2 = shz_vec4_init(c.x + ux + rx, c.y + uy + ry, c.z, c.w);
				c3 = shz_vec4_init(c.x - ux + rx, c.y - uy + ry, c.z, c.w);
			}
			else
			{
				ux = clip_up.x * f;
				uy = clip_up.y * f;
				rx = clip_rg.x * f;
				ry = clip_rg.y * f;
				c0 = c;
				c1 = shz_vec4_init(c.x + ux, c.y + uy, c.z, c.w);
				c2 = shz_vec4_init(c.x + ux + rx, c.y + uy + ry, c.z, c.w);
				c3 = shz_vec4_init(c.x + rx, c.y + ry, c.z, c.w);
			}

			/* Same order as PVR_ClipAndSubmitQuad fast path: A,B,D,C
			 * (ring A=origin, B=up, C=up+right, D=right). */
			PVR_ParticleVert(&dr, PVR_CMD_VERTEX, &c0, invw, uv0, uv0, argb);
			PVR_ParticleVert(&dr, PVR_CMD_VERTEX, &c1, invw, uv1, uv0, argb);
			PVR_ParticleVert(&dr, PVR_CMD_VERTEX, &c3, invw, uv0, uv1, argb);
			PVR_ParticleVert(&dr, PVR_CMD_VERTEX_EOL, &c2, invw, uv1, uv1, argb);
		}

		if (header_sent)
		{
			pvr_dr_addr = dr;
		}
	}
	else
	{
		/* Legacy path (pvr_particle_fast 0): world corners through
		 * PVR_ClipAndSubmitQuad. Kept for A/B and fallback. */
		for (i = 0, p = r_newrefdef.particles;
		     i < r_newrefdef.num_particles; i++, p++)
		{
			R_ParticleAxes(up, right, p);
			R_ParticleColorGamma(p, color);
			argb = PVR_PackARGB(color[3], color[0], color[1], color[2]);

			VectorCopy(p->origin, base);
			if (centered)
			{
				VectorMA(base, -0.5f, up, base);
				VectorMA(base, -0.5f, right, base);
			}
			VectorCopy(base, quad[0]);
			VectorAdd(base, up, quad[1]);
			VectorAdd(quad[1], right, quad[2]);
			VectorAdd(base, right, quad[3]);

			for (vi = 0; vi < 4; vi++)
			{
				cpts[vi] = shz_xmtrx_transform_vec4(
					shz_vec4_init(quad[vi][0], quad[vi][1],
						      quad[vi][2], 1.0f));
			}

			PVR_ClipAndSubmitQuad(cpts[0], cpts[1],
					      cpts[2], cpts[3],
					      uv0, uv0,
					      uv1, uv0,
					      uv1, uv1,
					      uv0, uv1,
					      argb, argb, argb, argb);
		}
	}

	Metrics_End();
}

#endif /* RENDERER_PVR */
#endif /* PLATFORM_DC */
