/*
 * Makroncast - arch_pc.h
 * 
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

#include "../hal_cpu.h"

#define Sys_SetupFPU            CPU_SetupFPU
#define Sys_Prefetch            CPU_Prefetch
#define Sys_SQCopy              CPU_Memcpy32
#define Sys_Memset              CPU_Memset
#define Sys_Memset16            CPU_Memset16
#define Sys_Memset32            CPU_Memset32
#define Sys_Memcpy              CPU_Memcpy32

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
