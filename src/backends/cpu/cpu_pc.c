#include "../bridge_cpu.h"
#include <string.h>

/*
 * Bridge_CPU_SetupFPU
 */
void Bridge_CPU_SetupFPU(void)
{
#if defined (__GNUC__) && (__i386 || __x86_64__)
	// Get current x87 control word
	volatile unsigned short old_cw = 0;
	asm ("fstcw %0" : : "m" (*&old_cw));
	unsigned short new_cw = old_cw;

	// The precision is set through bit 8 and 9. For
	// double precision bit 8 must unset and bit 9 set.
	new_cw &= ~(1 << 8);
	new_cw |= (1 << 9);

	// Setting the control word is expensive since it
	// resets the FPU state. Do it only if necessary.
	if (new_cw != old_cw) {
		asm ("fldcw %0" : : "m" (*&new_cw));
	}
#endif
}

/*
 * Bridge_CPU_Memcpy32 (Standard memcpy on PC)
 */
void* Bridge_CPU_Memcpy32(void *dst, const void *src, size_t bytes)
{
	return memcpy(dst, src, bytes);
}

/*
 * Bridge_CPU_FlushCache
 */
void Bridge_CPU_FlushCache(void *addr, size_t size)
{
	/* No-op on PC (managed by OS/HW) */
}

/*
 * Bridge_CPU_Memset
 */
void Bridge_CPU_Memset(void* dest, int value, size_t count)
{
	memset(dest, value, count);
}

void Bridge_CPU_Memset32(void* dest, uint32_t value, size_t count)
{
	uint32_t *p = (uint32_t *)dest;
	while (count--)
		*p++ = value;
}

void Bridge_CPU_Memset16(void* dest, uint16_t value, size_t count)
{
	uint32_t *p = (uint32_t *)dest;
	while (count--)
		*p++ = value;
}

/*
 * Bridge_CPU_ConcatTransforms
 */
void Bridge_CPU_ConcatTransforms(const float in1[3][4],
                                  const float in2[3][4],
                                  float out[3][4])
{
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
		{
			out[i][j] = in1[i][0] * in2[0][j] +
			            in1[i][1] * in2[1][j] +
			            in1[i][2] * in2[2][j];
		}
}

/*
 * Bridge_CPU_LoadAliasTransform / TransformAliasVertex (PC fallback)
 */
static float saved_aliastransform[3][4];

void Bridge_CPU_LoadAliasTransform(const float aliastransform[3][4])
{
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 4; j++)
			saved_aliastransform[i][j] = aliastransform[i][j];
}

void Bridge_CPU_TransformAliasVertex(const float vert[3], float out[3])
{
	out[0] = vert[0]*saved_aliastransform[0][0] +
	         vert[1]*saved_aliastransform[0][1] +
	         vert[2]*saved_aliastransform[0][2] +
	         saved_aliastransform[0][3];
	out[1] = vert[0]*saved_aliastransform[1][0] +
	         vert[1]*saved_aliastransform[1][1] +
	         vert[2]*saved_aliastransform[1][2] +
	         saved_aliastransform[1][3];
	out[2] = vert[0]*saved_aliastransform[2][0] +
	         vert[1]*saved_aliastransform[2][1] +
	         vert[2]*saved_aliastransform[2][2] +
	         saved_aliastransform[2][3];
}

/*
 * Bridge_CPU_LoadViewBasis / TransformVector (PC fallback)
 */
static float s_vright[3], s_vup[3], s_vpn[3];

void Bridge_CPU_LoadViewBasis(const float vright[3],
                               const float vup[3],
                               const float vpn[3])
{
	for (int i = 0; i < 3; i++) {
		s_vright[i] = vright[i];
		s_vup[i]    = vup[i];
		s_vpn[i]    = vpn[i];
	}
}

void Bridge_CPU_TransformVector(const float in[3], float out[3])
{
	out[0] = in[0]*s_vright[0] + in[1]*s_vright[1] + in[2]*s_vright[2];
	out[1] = in[0]*s_vup[0]    + in[1]*s_vup[1]    + in[2]*s_vup[2];
	out[2] = in[0]*s_vpn[0]    + in[1]*s_vpn[1]    + in[2]*s_vpn[2];
}
