#ifndef BRIDGE_CPU_H
#define BRIDGE_CPU_H

#include <stddef.h>

/*
 * CPU/Architecture Backend Interface (Bridge)
 * Implemented by cpu_dc.c, cpu_pc.c
 */

#include <stdint.h>

/* FPU Setup */
void Bridge_CPU_SetupFPU(void);

/* Fast Memory Operations (Store Queues / SIMD) */
void* Bridge_CPU_Memcpy32(void *dst, const void *src, size_t bytes);
void  Bridge_CPU_Memset(void *dest, int value, size_t count);
void  Bridge_CPU_Memset16(void *dest, uint16_t value, size_t count);
void  Bridge_CPU_Memset32(void *dest, uint32_t value, size_t count);

/* Cache Control */
void Bridge_CPU_FlushCache(void *addr, size_t size);
void Bridge_CPU_Prefetch(const void *addr);

#endif /* BRIDGE_CPU_H */
