#ifndef COMMON_ARCH_H
#define COMMON_ARCH_H

/* 
 * Platform Dispatcher
 * Automatically detects the platform or uses the PLATFORM_PC override.
 */
#if defined(PLATFORM_PC) || defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
	#include "arch_pc.h"
#else
	#include "arch_sh4.h"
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
#define ALIGN_32(x)					MEM_ALIGN_SIZE(x, SH4_CACHE_LINE)
#define ALIGN_4(x)					MEM_ALIGN_SIZE(x, 4)

/* Platform-specific path limits and export macros */
#ifdef _WIN32
 #define MAX_OSPATH 256
 #define LATCH_CVAR_SAVELENGTH 256
 #define Q2_DLL_EXPORTED  __declspec(dllexport)
#else
 #define MAX_OSPATH 4096
 #define LATCH_CVAR_SAVELENGTH 128
 #define Q2_DLL_EXPORTED  __attribute__((__visibility__("default")))
#endif

#ifdef _MSC_VER
 #define PRINTF_ATTR(FMT, VARGS)
#else
 #define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))
#endif

#endif /* COMMON_ARCH_H */
