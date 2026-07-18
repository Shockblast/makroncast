#include "../bridge_cpu.h"
#include <kos.h>

/*
 * FPSCR bit definitions for SH4
 */
#define SH4_FPSCR_DN (1 << 18)  /* Denormalized-as-zero (Flush-to-zero) */
#define SH4_FPSCR_PR (1 << 19)  /* Precision mode (0 = single, 1 = double) */
#define SH4_FPSCR_SZ (1 << 20)  /* Transfer size mode */

/*
 * Bridge_CPU_SetupFPU (SH4 Optimized using GCC intrinsics)
 */
void Bridge_CPU_SetupFPU(void)
{
	unsigned int fpscr = __builtin_sh_get_fpscr();
	
	/* Enable Flush-to-zero */
	fpscr |= SH4_FPSCR_DN;
	
	/* Force Single Precision (PR=0) and 32-bit transfer (SZ=0) */
	fpscr &= ~SH4_FPSCR_PR;
	fpscr &= ~SH4_FPSCR_SZ;
	
	/* Clear Exception and Cause bits */
	fpscr &= ~0x0001FC7C; 

	__builtin_sh_set_fpscr(fpscr);
}

/*
 * Bridge_CPU_Memcpy32 (Using SH4 Store Queues via SH4ZAM)
 */
void* Bridge_CPU_Memcpy32(void *dst, const void *src, size_t bytes)
{
	Mem_CopySQ(dst, src, bytes);
	return dst;
}

/*
 * Bridge_CPU_FlushCache
 */
void Bridge_CPU_FlushCache(void *addr, size_t size)
{
	dcache_flush_range((uint32_t)addr, size);
}

/*
 * Bridge_CPU_Memset (Optimized for SH4)
 */
void Bridge_CPU_Memset(void* dest, int value, size_t count)
{
	Mem_Set8(dest, (uint8_t)value, count);
}

void Bridge_CPU_Memset32(void* dest, uint32_t value, size_t count)
{
	Mem_Set32(dest, value, count);
}

void Bridge_CPU_Memset16(void* dest, uint16_t value, size_t count)
{
	Mem_Set16(dest, value, count);
}

/*
 * Bridge_CPU_ConcatTransforms (SH4 XMTRX-accelerated)
 */
void Bridge_CPU_ConcatTransforms(const float in1[3][4],
                                  const float in2[3][4],
                                  float out[3][4])
{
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
}

/*
 * Bridge_CPU_LoadAliasTransform (SH4 XMTRX)
 */
void Bridge_CPU_LoadAliasTransform(const float aliastransform[3][4])
{
	shz_xmtrx_load_rows_3x4((shz_vec4_t*)aliastransform[0],
	                        (shz_vec4_t*)aliastransform[1],
	                        (shz_vec4_t*)aliastransform[2]);
}

/*
 * Bridge_CPU_TransformAliasVertex (SH4 XMTRX FTRV instruction)
 */
void Bridge_CPU_TransformAliasVertex(const float vert[3], float out[3])
{
	shz_vec3_deref(out) = shz_xmtrx_transform_point3(shz_vec3_deref(vert));
}

/*
 * Bridge_CPU_LoadViewBasis (SH4 XMTRX)
 */
void Bridge_CPU_LoadViewBasis(const float vright[3],
                               const float vup[3],
                               const float vpn[3])
{
	shz_vec4_t rows[3] = {
		{vright[0], vright[1], vright[2], 0.0f},
		{vup[0],    vup[1],    vup[2],    0.0f},
		{vpn[0],    vpn[1],    vpn[2],    0.0f}
	};
	shz_xmtrx_load_rows_3x4(&rows[0], &rows[1], &rows[2]);
}

/*
 * Bridge_CPU_TransformVector (SH4 XMTRX FTRV instruction)
 */
void Bridge_CPU_TransformVector(const float in[3], float out[3])
{
	shz_vec3_deref(out) = shz_xmtrx_transform_point3(shz_vec3_deref(in));
}
