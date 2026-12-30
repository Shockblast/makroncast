/*
 * Makroncast - arch_sh4.c
 */

#ifndef ARCH_SH4_H
#define ARCH_SH4_H

/* Platform Identity */
#ifndef YQ2OSTYPE
#define YQ2OSTYPE "Dreamcast"
#endif
#ifndef YQ2ARCH
#define YQ2ARCH "sh4"
#endif

/* Dreamcast (KOS) uses __noreturn, not __attribute__((noreturn)) */
#define YQ2_ATTR_NORETURN __noreturn

#define ARCH_CACHE_LINE 32

/* Dreamcast is a static binary, no DLL export needed */
#define Q2_DLL_EXPORTED 

/* Dreamcast uses GCC */
#define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))

#include <sh4zam/shz_sh4zam.h>
#include <sh4zam/shz_version.h>

/* Makroncast requires SH4ZAM 0.11.0+ (store_aligned32_4x4, u16 rotations) */
#if SHZ_VERSION < SHZ_VERSION_INIT(0, 11, 0)
#error "SH4ZAM >= 0.11.0 required (update libsh4zam in KOSAIO)"
#endif

/* SH4ZAM Math Bridge */
#define DotProduct(x, y)        shz_vec3_dot(shz_vec3_deref(x), shz_vec3_deref(y))

/* Shadow libc float math with SH4ZAM's drop-in hardware routines.
 * Engine code calls the standard float names; the architecture header
 * decides the implementation, so shared sources need no platform #ifdefs. */
#ifndef sqrtf
#define sqrtf(x)                shz_sqrtf(x)
#endif

#ifndef fabsf
#define fabsf(x)                shz_fabsf(x)
#endif

#ifndef sinf
#define sinf(x)                 shz_sinf(x)
#endif

#ifndef cosf
#define cosf(x)                 shz_cosf(x)
#endif

#ifndef tanf
#define tanf(x)                 shz_tanf(x)
#endif

#ifndef asinf
#define asinf(x)                shz_asinf(x)
#endif

#ifndef acosf
#define acosf(x)                shz_acosf(x)
#endif

#ifndef atanf
#define atanf(x)                shz_atanf(x)
#endif

#ifndef atan2f
#define atan2f(y, x)            shz_atan2f(y, x)
#endif

#ifndef ceilf
#define ceilf(x)                shz_ceilf(x)
#endif

#ifndef floorf
#define floorf(x)               shz_floorf(x)
#endif

#ifndef fmodf
#define fmodf(x, y)             shz_fmodf(x, y)
#endif

#ifndef powf
#define powf(x, y)              shz_powf(x, y)
#endif

/* Single-call sin/cos pair (SH4: one FSCA instruction). */
typedef shz_sincos_t mk_sincos_t;
#define MK_Sincosf(radians)     shz_sincosf(radians)

#define VectorSubtract(a, b, c)	(*(shz_vec3_t*)(c) = shz_vec3_sub(shz_vec3_deref(a), shz_vec3_deref(b)))
#define VectorAdd(a, b, c)      (*(shz_vec3_t*)(c) = shz_vec3_add(shz_vec3_deref(a), shz_vec3_deref(b)))
#define VectorCopy(a, b)        (*(shz_vec3_t*)(b) = shz_vec3_deref(a))
#define VectorClear(a)          (*(shz_vec3_t*)(a) = shz_vec3_fill(0.0f))
#define VectorNegate(a, b)      (*(shz_vec3_t*)(b) = shz_vec3_neg(shz_vec3_deref(a)))
#include <stdint.h>
#include <string.h>
#include <dc/sq.h>
#include "../hal_cpu.h"

/**
 * Sys_DebugPrintf: Universal low-level debug logging.
 * On Dreamcast, sends formatted strings to the SCIF serial port.
 */
void Sys_DebugPrintf(const char *fmt, ...);


/**
 * Sys_SQFlush: Triggers the flush of the Store Queues to physical memory.
 */
static inline void Sys_SQFlush(const void *addr) {
	sq_flush((void *)addr);
}


/* Vector normalization/length helpers (kept in arch so shared.c has no
 * platform #ifdefs). */
static inline float
MK_VectorLengthSquared3(const float v[3])
{
	/* FIPR magnitude-squared: exact for squared-distance compares. */
	return shz_mag_sqr3f(v[0], v[1], v[2]);
}

static inline float
MK_VectorLength3(const float v[3])
{
	float len2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	float ilength = shz_inv_sqrtf(len2);
	ilength = ilength * (3.0f - len2 * ilength * ilength) * 0.5f;
	return len2 * ilength;
}

static inline float
MK_VectorNormalize3(float v[3])
{
	float len2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	float ilength = shz_inv_sqrtf(len2);
	float length;

	ilength = ilength * (3.0f - len2 * ilength * ilength) * 0.5f;
	length = len2 * ilength;
	if (length)
	{
		v[0] *= ilength;
		v[1] *= ilength;
		v[2] *= ilength;
	}
	return length;
}

#endif /* ARCH_SH4_H */
