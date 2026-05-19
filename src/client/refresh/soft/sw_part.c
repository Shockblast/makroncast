/*
 * Makroncast - sw_part.c
 * 
 * [Tier 4 Override: Full Module Replacement]
 * 
 * Software Particle Engine and Rasterization.
 * 
 * Optimizations for SH-4/Dreamcast Architecture:
 * - SH-4 Hardware Projection: Replaced `DotProduct` with native `fipr` assembly intrinsics for particle transformation.
 * - Cache Latency Hiding: Injected `pref` (prefetch) instructions into pixel loops to mitigate VRAM/Z-Buffer access stalls.
 * - Loop Unrolling: 4-way unrolled opaque particle fill for improved pipeline utilization.
 * - Depth Clamping: Implemented `izi_clamped` logic to prevent 16-bit Z-buffer overflows.
 * - Damage Tracking: Integrated `VID_DamageZBuffer` for optimized buffer clearing/dirty-rect management.
 * 
 * Copyright (C) 1997-2001 Id Software, Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 *
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 */
#include "header/local.h"

static vec3_t r_pright, r_pup, r_ppn;
extern cvar_t	*sw_custom_particles;

#define PARTICLE_33     0
#define PARTICLE_66     1
#define PARTICLE_OPAQUE 2

/*
** R_DrawParticle
**
** Yes, this is amazingly slow, but it's the C reference
** implementation and should be both robust and vaguely
** understandable.  The only time this path should be
** executed is if we're debugging on x86 or if we're
** recompiling and deploying on a non-x86 platform.
**
** To minimize error and improve readability I went the
** function pointer route.  This exacts some overhead, but
** it pays off in clean and easy to understand code.
*/
static void
R_DrawParticle(particle_t *pparticle, int level)
{
	vec3_t		local, transformed;
	float		zi;
	byte		*pdest;
	zpixel_t	*pz;
	int		color = pparticle->color;
	int		i, pix, count, u, v;
	zvalue_t	izi;
	int 		custom_particle = (int)sw_custom_particles->value;

	/*
	** transform the particle
	*/
	VectorSubtract (pparticle->origin, r_origin, local);

	//TODO esta optimizacion se debera revisar despues con sh4zam, todo el archivo

	transformed[0] = fipr(local[0], local[1], local[2], 0, r_pright[0], r_pright[1], r_pright[2], 0);
	transformed[1] = fipr(local[0], local[1], local[2], 0, r_pup[0],    r_pup[1],    r_pup[2],    0);
	transformed[2] = fipr(local[0], local[1], local[2], 0, r_ppn[0],    r_ppn[1],    r_ppn[2],    0);

	if (transformed[2] < PARTICLE_Z_CLIP)
		return;

	/*
	** project the point
	*/
	// FIXME: preadjust xcenter and ycenter
	zi = 1.0 / transformed[2];
	u = (int)(xcenter + zi * transformed[0] + 0.5f);
	v = (int)(ycenter - zi * transformed[1] + 0.5f);

	if ((v > d_vrectbottom_particle) ||
		(u > d_vrectright_particle) ||
		(v < d_vrecty) ||
		(u < d_vrectx))
	{
		return;
	}

	/*
	** compute addresses of zbuffer, framebuffer, and
	** compute the Z-buffer reference value.
	*/
	pz = d_pzbuffer + (vid_buffer_width * v) + u;
	pdest = d_viewbuffer + vid_buffer_width * v + u;
	// izi used for z-buffer comparisons: includes *256 for sub-integer precision
	izi = (zvalue_t)(zi * (float)Z_PREC_VAL * 256.0f);

	/*
	** determine the screen area covered by the particle,
	** which also means clamping to a min and max.
	** pix must be computed from zi * Z_PREC_VAL (WITHOUT *256) to match
	** the Yamagi formula: pix = (zi * Z_PREC_VAL * d_pix_mul) >> 7.
	** Using izi directly inflates pix by 256x causing far particles to be huge.
	*/
	{
		float shared_scale = R_GetParticleScale(pparticle);
		zvalue_t izi_for_pix = (zvalue_t)(zi * (float)Z_PREC_VAL);
		pix = (int)(((int)(izi_for_pix * d_pix_mul * shared_scale)) >> 7);
	}
	if (pix < d_pix_min)
		pix = d_pix_min;
	else if (pix > d_pix_max)
		pix = d_pix_max;

	/*
	** render the appropriate pixels
	*/
	count = pix;
	{
		int tmp_izi = izi;
		zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
		int half_count = count / 2;

		if (pz[(vid_buffer_width * half_count) + half_count] > izi_clamped)
		{
			// looks like under some object
			return;
		}
	}

	// zbuffer particles damage
	VID_DamageZBuffer(u, v);
	VID_DamageZBuffer(u + count, v + count);

	if (custom_particle == 0)
	{
		switch (level) {
		case PARTICLE_33 :
			for ( ; count ; count--, pz += vid_buffer_width, pdest += vid_buffer_width)
			{
				pref(pz);
				pref(pdest);
				for (i=0 ; i<pix ; i++)
				{
					int tmp_izi = izi;
					zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
					if (pz[i] <= izi_clamped)
					{
						pz[i]	= izi_clamped;
						pdest[i] = vid_alphamap[color + ((int)pdest[i]<<8)];
					}
				}
			}
			break;

		case PARTICLE_66 :
		{
			int color_part = (color<<8);
			for ( ; count ; count--, pz += vid_buffer_width, pdest += vid_buffer_width)
			{
				pref(pz);
				pref(pdest);
				for (i=0 ; i<pix ; i++)
				{
					int tmp_izi = izi;
					zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
					if (pz[i] <= izi_clamped)
					{
						pz[i]	= izi_clamped;
						pdest[i] = vid_alphamap[color_part + (int)pdest[i]];
					}
				}
			}
			break;
		}

		default:  //100
			for ( ; count ; count--, pz += vid_buffer_width, pdest += vid_buffer_width)
			{
				pref(pz);
				pref(pdest);
				// Unrolled opaque fill
				for (i=0 ; i<pix ; i+=4)
				{
					int tmp_izi = izi;
					zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
					
					if (i+3 < pix) {
						if (pz[i] <= izi_clamped) { pz[i] = izi_clamped; pdest[i] = color; }
						if (pz[i+1] <= izi_clamped) { pz[i+1] = izi_clamped; pdest[i+1] = color; }
						if (pz[i+2] <= izi_clamped) { pz[i+2] = izi_clamped; pdest[i+2] = color; }
						if (pz[i+3] <= izi_clamped) { pz[i+3] = izi_clamped; pdest[i+3] = color; }
					} else {
						int k;
						for (k=i; k<pix; k++)
							if (pz[k] <= izi_clamped) { pz[k] = izi_clamped; pdest[k] = color; }
					}
				}
			}
			break;
		}
	}
	else
	{
		int min_int, max_int;
		min_int = pix / 2;
		max_int = (pix * 2) - min_int;

		switch (level) {
		case PARTICLE_33 :
			for ( ; count ; count--, pz += vid_buffer_width, pdest += vid_buffer_width)
			{
				pref(pz);
				pref(pdest);
				for (i=0 ; i<pix ; i++)
				{
					int pos = i + count;
					int tmp_izi = izi;
					zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
					if (pos >= min_int && pos <= max_int && pz[i] <= izi_clamped)
					{
						pz[i]	= izi_clamped;
						pdest[i] = vid_alphamap[color + ((int)pdest[i]<<8)];
					}
				}
			}
			break;

		case PARTICLE_66 :
		{
			int color_part = (color<<8);
			for ( ; count ; count--, pz += vid_buffer_width, pdest += vid_buffer_width)
			{
				pref(pz);
				pref(pdest);
				for (i=0 ; i<pix ; i++)
				{
					int pos = i + count;
					int tmp_izi = izi;
					zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
					if (pos >= min_int && pos <= max_int && pz[i] <= izi_clamped)
					{
						pz[i]	= izi_clamped;
						pdest[i] = vid_alphamap[color_part + (int)pdest[i]];
					}
				}
			}
			break;
		}

		default:  //100
			for ( ; count ; count--, pz += vid_buffer_width, pdest += vid_buffer_width)
			{
				pref(pz);
				pref(pdest);
				// Unrolled opaque fill
				for (i=0 ; i<pix ; i+=4)
				{
					int tmp_izi = izi;
					zpixel_t izi_clamped = (tmp_izi > Z_MAX_VAL) ? Z_MAX_VAL : (zpixel_t)tmp_izi;
					
					if (i+3 < pix) {
						int pos0 = i + count;
						if (pos0 >= min_int && pos0 <= max_int && pz[i] <= izi_clamped) { pz[i] = izi_clamped; pdest[i] = color; }
						int pos1 = i + 1 + count;
						if (pos1 >= min_int && pos1 <= max_int && pz[i+1] <= izi_clamped) { pz[i+1] = izi_clamped; pdest[i+1] = color; }
						int pos2 = i + 2 + count;
						if (pos2 >= min_int && pos2 <= max_int && pz[i+2] <= izi_clamped) { pz[i+2] = izi_clamped; pdest[i+2] = color; }
						int pos3 = i + 3 + count;
						if (pos3 >= min_int && pos3 <= max_int && pz[i+3] <= izi_clamped) { pz[i+3] = izi_clamped; pdest[i+3] = color; }
					} else {
						int k;
						for (k=i; k<pix; k++) {
							int pos = k + count;
							if (pos >= min_int && pos <= max_int && pz[k] <= izi_clamped) { pz[k] = izi_clamped; pdest[k] = color; }
						}
					}
				}
			}
			break;
		}
	}
}

/*
** R_DrawParticles
**
** Responsible for drawing all of the particles in the particle list
** throughout the world.  Doesn't care if we're using the C path or
** if we're using the asm path, it simply assigns a function pointer
** and goes.
*/
void
R_DrawParticles (void)
{
	particle_t *p;
	int         i;

	VectorScale( vright, xscaleshrink, r_pright );
	VectorScale( vup, yscaleshrink, r_pup );
	VectorCopy( vpn, r_ppn );

	for (p=r_newrefdef.particles, i=0 ; i<r_newrefdef.num_particles ; i++,p++)
	{
		int level;

		if ( p->alpha > 0.66 )
			level = PARTICLE_OPAQUE;
		else if ( p->alpha > 0.33 )
			level = PARTICLE_66;
		else
			level = PARTICLE_33;

		R_DrawParticle(p, level);
	}
}
