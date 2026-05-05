/*
 * Makroncast - r_cull.c
 * 
 * Unified Visibility and Frustum Culling logic.
 */

#include "r_shared.h"

/* The view frustum planes */
cplane_t frustum[4];

/*
 * Returns true if the box is completely outside the frustom
 */
qboolean R_CullBox(vec3_t mins, vec3_t maxs, cplane_t *frustum_ptr)
{
	int i;

	for (i = 0; i < 4; i++)
	{
		if (BOX_ON_PLANE_SIDE(mins, maxs, frustum_ptr + i) == 2)
		{
			return true;
		}
	}

	return false;
}

static int R_SignbitsForPlane(cplane_t *out)
{
	int bits, j;

	/* for fast box on planeside test */
	bits = 0;

	for (j = 0; j < 3; j++)
	{
		if (out->normal[j] < 0)
		{
			bits |= 1 << j;
		}
	}

	return bits;
}

/*
 * Set up the frustum planes based on the camera orientation and FOV
 */
void R_SetFrustum(vec3_t vup_vec, vec3_t vpn_vec, vec3_t vright_vec, vec3_t origin,
	float fov_x, float fov_y, cplane_t *frustum_ptr)
{
	int i;

	/* rotate VPN right by FOV_X/2 degrees */
	RotatePointAroundVector(frustum_ptr[0].normal, vup_vec, vpn_vec,
			-(90 - fov_x / 2));
	/* rotate VPN left by FOV_X/2 degrees */
	RotatePointAroundVector(frustum_ptr[1].normal,
			vup_vec, vpn_vec, 90 - fov_x / 2);
	/* rotate VPN up by FOV_X/2 degrees */
	RotatePointAroundVector(frustum_ptr[2].normal,
			vright_vec, vpn_vec, 90 - fov_y / 2);
	/* rotate VPN down by FOV_X/2 degrees */
	RotatePointAroundVector(frustum_ptr[3].normal, vright_vec, vpn_vec,
			-(90 - fov_y / 2));

#if defined(__GNUC__)
#       pragma GCC unroll 4
#endif
	for (i = 0; i < 4; i++)
	{
		frustum_ptr[i].type = PLANE_ANYZ;
		frustum_ptr[i].dist = DotProduct(origin, frustum_ptr[i].normal);
		frustum_ptr[i].signbits = R_SignbitsForPlane(&frustum_ptr[i]);
	}
}

qboolean R_AreaVisible(const byte *areabits, mleaf_t *pleaf)
{
	int area;

	// check for door connected areas
	if (!areabits)
		return true;

	area = pleaf->area;

	if ((areabits[area >> 3] & (1 << (area & 7))))
		return true;

	return false; // not visible
}
