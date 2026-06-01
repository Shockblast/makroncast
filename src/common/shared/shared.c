/*
 * Makroncast - shared.c
 * 
 * [Tier 3 Override: Proxy Include / Virtual Forking]
 * 
 * Override R_ConcatTransforms to use SH-4 XMTRX, keeping
 * all other shared functions from yquake2 upstream.
 */

// Virtual Forking: Rename original functions to allow overrides
#define R_ConcatTransforms R_ConcatTransforms_Original

// Include the standard Yamagi implementation
#include "../../yquake2/src/common/shared/shared.c"

#undef R_ConcatTransforms

/*
=====================================================================

MAKRONCAST SPECIFIC OVERRIDES

=====================================================================
*/

void R_ConcatTransforms(const float in1[3][4], const float in2[3][4], float out[3][4])
{
#ifdef PLATFORM_DC
	int r, c;
	shz_mat3x4_t m1, m2, m3;

	for (c = 0; c < 4; c++)
		for (r = 0; r < 3; r++) {
			m1.elem2D[c][r] = in1[r][c];
			m2.elem2D[c][r] = in2[r][c];
		}

	shz_xmtrx_load_apply_store_3x4(&m3, &m1, &m2);

	for (r = 0; r < 3; r++)
		for (c = 0; c < 4; c++)
			out[r][c] = m3.elem2D[c][r];
#else
	R_ConcatTransforms_Original(in1, in2, out);
#endif
}
