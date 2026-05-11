#include "../bridge_cpu.h"
#include <string.h>

/*
 * Bridge_CPU_SetupFPU
 */
void Bridge_CPU_SetupFPU(void)
{
	/* No-op on generic PC */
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
 * Bridge_CPU_Prefetch
 */
void Bridge_CPU_Prefetch(const void *addr)
{
	__builtin_prefetch(addr, 0, 3);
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
	uint16_t *p = (uint16_t *)dest;
	while (count--)
		*p++ = value;
}
