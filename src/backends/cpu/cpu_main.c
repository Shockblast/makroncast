#include "../bridge_cpu.h"
#include "../../common/header/common.h"

/*
 * Sys_SetupFPU
 */
void Sys_SetupFPU(void)
{
	Bridge_CPU_SetupFPU();
}

/*
 * Sys_Memset
 */
void Sys_Memset(void* dest, int value, size_t count)
{
	Bridge_CPU_Memset(dest, value, count);
}

/*
 * Sys_Memset32
 */
void Sys_Memset32(void* dest, uint32_t value, size_t count)
{
	Bridge_CPU_Memset32(dest, value, count);
}

/*
 * Sys_Memcpy
 */
void Sys_Memcpy(void* dest, const void* src, size_t count)
{
	Bridge_CPU_Memcpy32(dest, src, count);
}

/*
 * Fast Memory Copy (32-byte aligned)
 */
void* Q_memcpy32(void *dst, const void *src, size_t bytes)
{
	return Bridge_CPU_Memcpy32(dst, src, bytes);
}
