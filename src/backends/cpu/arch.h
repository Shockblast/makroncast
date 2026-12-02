/*
 * Makroncast - arch.c
 */

#ifndef COMMON_ARCH_H
#define COMMON_ARCH_H

/*
 * Platform Dispatcher
 * Automatically detects the platform or uses the PLATFORM_PC / PLATFORM_DC override.
 */
#if defined(PLATFORM_PC) || defined(__linux__)
	#include "arch_pc.h"
	#include "limits_pc.h"
#elif defined(PLATFORM_DC)
	#include "arch_sh4.h"
	#include "limits_dc.h"
#endif

#include "../hal_ram.h"

/* Attribute macros with arch-specific override support */
#ifndef YQ2_ALIGNAS_SIZE
#define YQ2_ALIGNAS_SIZE(SIZE)		MEM_ALIGNAS_SIZE(SIZE)
#endif

#ifndef YQ2_ALIGNAS_TYPE
#define YQ2_ALIGNAS_TYPE(TYPE)		MEM_ALIGNAS_TYPE(TYPE)
#endif

#ifndef YQ2_PACKED
#define YQ2_PACKED					MEM_PACKED
#endif

#ifndef YQ2_ATTR_NORETURN
#define YQ2_ATTR_NORETURN			__attribute__((noreturn))
#endif

#ifndef YQ2_ATTR_NORETURN_FUNCPTR
#define YQ2_ATTR_NORETURN_FUNCPTR	__attribute__((noreturn))
#endif

#ifndef YQ2_ATTR_RETURNS_NONNULL
#define YQ2_ATTR_RETURNS_NONNULL	__attribute__((returns_nonnull))
#endif

#ifndef YQ2_ATTR_MALLOC
#define YQ2_ATTR_MALLOC				MEM_ATTR_MALLOC
#endif

#ifndef YQ2_ATTR_INLINE
#define YQ2_ATTR_INLINE				MEM_ATTR_INLINE
#endif

void Sys_BitwiseOr(int32_t *dest, const int32_t *src, int count);
char *Sys_FloatToString(float value, int precision);

#endif /* COMMON_ARCH_H */
