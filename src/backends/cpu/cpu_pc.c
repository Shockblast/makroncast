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
