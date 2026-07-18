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

static inline void Bridge_CPU_Prefetch(const void *addr)
{
#if defined(__GNUC__) || defined(__clang__)
	__builtin_prefetch(addr, 0, 3);
#endif
}

/* Matrix operations (XMTRX on SH4, software on others) */
void Bridge_CPU_ConcatTransforms(const float in1[3][4],
                                  const float in2[3][4],
                                  float out[3][4]);

void Bridge_CPU_LoadAliasTransform(const float aliastransform[3][4]);
void Bridge_CPU_TransformAliasVertex(const float vert[3], float out[3]);

/* View-basis transform (world-to-view rotation via vright/vup/vpn) */
void Bridge_CPU_LoadViewBasis(const float vright[3],
                               const float vup[3],
                               const float vpn[3]);
void Bridge_CPU_TransformVector(const float in[3], float out[3]);

#endif /* BRIDGE_CPU_H */
