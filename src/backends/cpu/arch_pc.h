/*
 * Makroncast - arch_pc.h
 * 
 * 
 * This file provides PC/Linux specific fallbacks for the architecture bridge.
 */

#ifndef ARCH_PC_H
#define ARCH_PC_H

#define ARCH_CACHE_LINE 64

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

/* ================================================================= *//*
** CPU Backend Utilities (PC Fallbacks)
*/

#include "../hal_cpu.h"

/* Counterpart of arch_sh4.h's float-math bridge: keep shared code free
 * of platform #ifdefs by providing the same sin/cos pair helper here. */
typedef struct
{
	float sin;
	float cos;
} mk_sincos_t;

static inline mk_sincos_t
MK_Sincosf(float radians)
{
	mk_sincos_t sc;

	sc.sin = sinf(radians);
	sc.cos = cosf(radians);
	return sc;
}

#define Q2_DLL_EXPORTED 
#define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))

void Sys_DebugPrintf(const char *format, ...) PRINTF_ATTR(1, 2);

/**
 * Sys_SQFlush: Triggers the flush of the Store Queues (No-op on PC).
 */
static inline void Sys_SQFlush(const void *addr) {
	/* No-op en PC */
}

#endif /* ARCH_PC_H */
