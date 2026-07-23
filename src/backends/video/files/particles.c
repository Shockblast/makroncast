/*
 * Makroncast - particles.c
 * 
 * Shared particle logic and math.
 * Standardizes particle scaling and color lookup for both GL and Software renders.
 */

#include "../../../client/refresh/r_shared.h"

/*
================
R_GetParticleScale

Calculates the view-distance dependent scale.
Includes the visibility hack to keep distant particles from disappearing.
================
*/
float R_GetParticleScale(const particle_t *p)
{
	float scale;
	vec3_t local;

	/* Calculate distance along the view plane normal (vpn) */
	VectorSubtract(p->origin, r_origin, local);
	scale = DotProduct(local, vpn);

	if (scale < 20)
	{
		scale = 1.0f;
	}
	else
	{
		/* Hack to keep particles visible at distance */
		scale = 1.0f + scale * 0.004f;
	}

	return scale;
}

/*
================
R_GetParticleColorRGBA

Converts particle color index and alpha to standard RGBA.
Uses the shared pal_base.
================
*/
void R_GetParticleColorRGBA(const particle_t *p, byte rgba[4])
{
	uint32_t color;

	color = pal_base[p->color & 0xFF];

	/* Extract RGB from pal_base (standardized shift) */
	rgba[0] = (color >> PAL_SHIFT_R) & 0xFF;
	rgba[1] = (color >> PAL_SHIFT_G) & 0xFF;
	rgba[2] = (color >> PAL_SHIFT_B) & 0xFF;
	rgba[3] = (byte)(p->alpha * 255.0f);
}
