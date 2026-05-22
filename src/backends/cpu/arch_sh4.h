#ifndef ARCH_SH4_H
#define ARCH_SH4_H

/* Platform Identity */
#ifndef YQ2OSTYPE
#define YQ2OSTYPE "Dreamcast"
#endif
#ifndef YQ2ARCH
#define YQ2ARCH "sh4"
#endif

#define ARCH_CACHE_LINE 32

/* Dreamcast is a static binary, no DLL export needed */
#define Q2_DLL_EXPORTED 

/* Dreamcast uses GCC */
#define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))

#include <sh4zam/shz_sh4zam.h>

/* SH4ZAM Math Bridge */
#define DotProduct(x, y)        shz_vec3_dot(shz_vec3_deref(x), shz_vec3_deref(y))
#define VectorSubtract(a, b, c)	(*(shz_vec3_t*)(c) = shz_vec3_sub(shz_vec3_deref(a), shz_vec3_deref(b)))
#define VectorAdd(a, b, c)      (*(shz_vec3_t*)(c) = shz_vec3_add(shz_vec3_deref(a), shz_vec3_deref(b)))
#define VectorCopy(a, b)        (*(shz_vec3_t*)(b) = shz_vec3_deref(a))
#define VectorClear(a)          (*(shz_vec3_t*)(a) = shz_vec3_fill(0.0f))
#define VectorNegate(a, b)      (*(shz_vec3_t*)(b) = shz_vec3_neg(shz_vec3_deref(a)))
#include <stdint.h>
#include <string.h>
#include <dc/sq.h>
#include "../bridge_cpu.h"

#define Sys_SetupFPU            Bridge_CPU_SetupFPU
#define Sys_Prefetch            Bridge_CPU_Prefetch
#define Sys_SQCopy              Bridge_CPU_Memcpy32
#define Sys_Memset              Bridge_CPU_Memset
#define Sys_Memset16            Bridge_CPU_Memset16
#define Sys_Memset32            Bridge_CPU_Memset32
#define Sys_Memcpy              Bridge_CPU_Memcpy32

/**
 * Sys_DebugPrintf: Universal low-level debug logging.
 * On Dreamcast, sends formatted strings to the SCIF serial port.
 */
void Sys_DebugPrintf(const char *fmt, ...);

/* Architecture optimized utilities */
void Sys_BitwiseOr(int32_t *dest, const int32_t *src, int count);
char *Sys_FloatToString(float value, int precision);

/**
 * Sys_SQFlush: Dispara el volcado (flush) de las Store Queues hacia la memoria física.
 */
static inline void Sys_SQFlush(const void *addr) {
	sq_flush((void *)addr);
}

/* Dreamcast SH-4 Hardware Optimizations */
#define sh4_sq_cpy(dest, src, size) sq_cpy(dest, src, size)
#define sh4_prefetch(addr)          __builtin_prefetch(addr)

#endif /* ARCH_SH4_H */
