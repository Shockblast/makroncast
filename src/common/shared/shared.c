/*
 * Makroncast - shared.c
 *
 * Override R_ConcatTransforms to use Bridge_CPU (SH4 XMTRX on DC).
 */

#define R_ConcatTransforms R_ConcatTransforms_Original
#include "../../yquake2/src/common/shared/shared.c"
#undef R_ConcatTransforms

#include "../backends/bridge_cpu.h"

void R_ConcatTransforms(const float in1[3][4], const float in2[3][4], float out[3][4])
{
	Bridge_CPU_ConcatTransforms(in1, in2, out);
}
