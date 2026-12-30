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


/* Vector normalization/length helpers (kept in arch so shared.c has no
 * platform #ifdefs). */
static inline float
MK_VectorLengthSquared3(const float v[3])
{
	return (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static inline float
MK_VectorLength3(const float v[3])
{
	return sqrtf((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
}

static inline float
MK_VectorNormalize3(float v[3])
{
	float len2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	float length = (float)sqrt(len2);

	if (length)
	{
		float ilength = 1 / length;
		v[0] *= ilength;
		v[1] *= ilength;
		v[2] *= ilength;
	}
	return length;
}

#endif /* ARCH_PC_H */
