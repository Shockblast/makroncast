/*
 * Makroncast - arch_pc.h
 * 
 * [Tier 3 Override: PC Emulation Layer]
 * 
 * This file provides PC/Linux specific fallbacks for the architecture bridge.
 */

#ifndef ARCH_PC_H
#define ARCH_PC_H

#define ARCH_CACHE_LINE         64

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

/* ================================================================= *//*
** CPU Backend Utilities (PC Fallbacks)
*/

#include "../bridge_cpu.h"

#define Sys_SetupFPU            Bridge_CPU_SetupFPU
#define Sys_Prefetch            Bridge_CPU_Prefetch
#define Sys_SQCopy              Bridge_CPU_Memcpy32
#define Sys_Memset              Bridge_CPU_Memset
#define Sys_Memset16            Bridge_CPU_Memset16
#define Sys_Memset32            Bridge_CPU_Memset32
#define Sys_Memcpy              Bridge_CPU_Memcpy32

#define Q2_DLL_EXPORTED 
#define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))

void Sys_DebugPrintf(const char *format, ...) PRINTF_ATTR(1, 2);

/**
 * Sys_SQFlush: Dispara el volcado (flush) de las Store Queues (No-op en PC).
 */
static inline void Sys_SQFlush(const void *addr) {
	/* No-op en PC */
}

#endif /* ARCH_PC_H */
