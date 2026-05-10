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
	memset(dest, value, count);
}

/*
 * Bridge_CPU_Memset32 (Optimized 32-bit fill using KOS and SH4ZAM)
 */
void Bridge_CPU_Memset32(void* dest, uint32_t value, size_t count)
{
	uintptr_t addr = (uintptr_t)dest;
	size_t total_bytes = count * 4;

	/* 1. Use KOS Store Queues for large, cache-aligned blocks */
	if (total_bytes >= ARCH_CACHE_LINE && IS_ALIGNED(addr, ARCH_CACHE_LINE))
	{
		size_t sq_bytes = total_bytes & ~(ARCH_CACHE_LINE - 1);
		sq_set32(dest, value, sq_bytes);
		
		dest = (void *)(addr + sq_bytes);
		count -= sq_bytes / 4;
		addr = (uintptr_t)dest;
		total_bytes -= sq_bytes;
	}

	/* 2. Use SH4ZAM optimized 64-bit memset for 8-byte aligned data (SIMD path) */
	if (count >= 2 && IS_ALIGNED(addr, 8))
	{
		uint64_t val64 = ((uint64_t)value << 32) | value;
		size_t shz_bytes = total_bytes & ~7;
		shz_memset8_sh4(dest, val64, shz_bytes);
		
		dest = (void *)(addr + shz_bytes);
		count -= shz_bytes / 4;
	}

	/* 3. Minimal fallback loop for small or unaligned remainders */
	uint32_t *p = (uint32_t *)dest;
	while (count--)
		*p++ = value;
}
