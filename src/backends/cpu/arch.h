#ifndef COMMON_ARCH_H
#define COMMON_ARCH_H

/* 
 * Platform Dispatcher
 * Automatically detects the platform or uses the PLATFORM_PC override.
 */
#if defined(PLATFORM_PC) || defined(__linux__)
	#include "arch_pc.h"
	#include "limits_pc.h"
	#else
	#include "arch_sh4.h"
	#include "limits_dc.h"
#endif

#include <ramcast.h>

/* Alignment and optimization attributes mapping */
#ifndef YQ2_ALIGNAS_SIZE
#define YQ2_ALIGNAS_SIZE(SIZE)		MEM_ALIGNAS_SIZE(SIZE)
#endif

#ifndef YQ2_ALIGNAS_TYPE
#define YQ2_ALIGNAS_TYPE(TYPE)		MEM_ALIGNAS_TYPE(TYPE)
#endif

#ifndef YQ2_ATTR_NORETURN
#define YQ2_ATTR_NORETURN			__noreturn
#endif

#ifndef YQ2_ATTR_MALLOC
#define YQ2_ATTR_MALLOC				MEM_ATTR_MALLOC
#endif

#ifndef YQ2_ATTR_INLINE
#define YQ2_ATTR_INLINE				MEM_ATTR_INLINE
#endif

#ifndef YQ2_ATTR_RETURNS_NONNULL
#define YQ2_ATTR_RETURNS_NONNULL	MEM_ATTR_RETURNS_NONNULL
#endif

/* Generic alignment macros using ramcast standards */
#define ALIGN_UP(x, align)			MEM_ALIGN_SIZE(x, align)
#define ALIGN_CACHE(x)				MEM_ALIGN_SIZE(x, ARCH_CACHE_LINE)
#define ALIGN_32(x)					MEM_ALIGN_32(x)
#define ALIGN_4(x)					MEM_ALIGN_SIZE(x, 4)
#define IS_ALIGNED(x, align)		MEM_IS_ALIGNED(x, align)

/* Generic likely/unlikely branch predictions using ramcast standards */
#define MEM_LIKELY(x)				__builtin_expect(!!(x), 1)
#define MEM_UNLIKELY(x)				__builtin_expect(!!(x), 0)

void Sys_BitwiseOr(int32_t *dest, const int32_t *src, int count);
char *Sys_FloatToString(float value, int precision);

#endif /* COMMON_ARCH_H */
