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
#define YQ2_ALIGNAS_SIZE(SIZE)		MEM_ALIGNAS_SIZE(SIZE)
#define YQ2_ALIGNAS_TYPE(TYPE)		MEM_ALIGNAS_TYPE(TYPE)
#define YQ2_ATTR_NORETURN			__noreturn
#define YQ2_ATTR_MALLOC				MEM_ATTR_MALLOC
#define YQ2_ATTR_INLINE				MEM_ATTR_INLINE
#define YQ2_ATTR_RETURNS_NONNULL	MEM_ATTR_RETURNS_NONNULL

/* Generic alignment macros using ramcast standards */
#define ALIGN_UP(x, align)			MEM_ALIGN_SIZE(x, align)
#define ALIGN_CACHE(x)				MEM_ALIGN_SIZE(x, ARCH_CACHE_LINE)
#define ALIGN_4(x)					MEM_ALIGN_SIZE(x, 4)
#define IS_ALIGNED(x, align)		MEM_IS_ALIGNED(x, align)

#endif /* COMMON_ARCH_H */
