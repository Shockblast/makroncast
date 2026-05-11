#include "../bridge_cpu.h"
#include <kos.h>
#include <sh4zam/shz_sh4zam.h>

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
	// SH4ZAM's shz_sq_memcpy32 is highly optimized for 32-byte chunks
	return shz_sq_memcpy32(dst, src, bytes);
}

/*
 * Bridge_CPU_FlushCache
 */
void Bridge_CPU_FlushCache(void *addr, size_t size)
{
	dcache_flush_range((uint32_t)addr, size);
}

/*
 * Bridge_CPU_Prefetch
 */
void Bridge_CPU_Prefetch(const void *addr)
{
	__builtin_prefetch(addr, 0, 3);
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
