#ifndef ARCH_PC_H
#define ARCH_PC_H

/* Platform Identity */
#ifndef YQ2OSTYPE
#define YQ2OSTYPE "Linux"
#endif
#ifndef YQ2ARCH
#define YQ2ARCH "x86_64"
#endif

/* Memory Limits - Standard PC values */
#define MAX_CLIENTS     256
#define MAX_EDICTS      1024
#define MAX_LIGHTSTYLES 256
#define MAX_MODELS      256
#define MAX_SOUNDS      256
#define MAX_IMAGES      256
#define MAX_ITEMS       256
#define MAX_GENERAL     (MAX_CLIENTS * 2)

/* Platform-specific path limits and export macros */
#ifdef _WIN32
  #define MAX_OSPATH            256
  #define LATCH_CVAR_SAVELENGTH 256
  #define Q2_DLL_EXPORTED       __declspec(dllexport)
  #define PRINTF_ATTR(FMT, VARGS)
#else
  #define MAX_OSPATH            4096
  #define LATCH_CVAR_SAVELENGTH 128
  #define Q2_DLL_EXPORTED       __attribute__((__visibility__("default")))
  #define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))
#endif

#include <time.h>
#include <stdint.h>

/**
 * timer_us_gettime64: Obtiene el tiempo actual en microsegundos usando el reloj 
 * monotónico del sistema (Linux/PC). Usado para perfiles de rendimiento precisos.
 */
static inline uint64_t timer_us_gettime64(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

#ifndef __noreturn
#define __noreturn __attribute__((noreturn))
#endif

#define sh4_prefetch(addr) ((void)0)
#define sh4_sq_flush(addr) ((void)0)

/**
 * Sys_DebugPrintf: Universal low-level debug logging.
 * On PC, sends formatted strings to stdout for terminal debugging.
 */
void Sys_DebugPrintf(const char *fmt, ...);

/* Architecture optimized utilities */
void Com_BitwiseOr_Unrolled(int32_t *dest, const int32_t *src, int count);
char *Q_ftos(float value, int precision);

/**
 * sh4_sq_cpy: Simulación de Store Queues en PC. Simplemente redirige a memcpy 
 * ya que el hardware de PC no utiliza este método de ráfagas manuales.
 */
/* On PC, SH4 SQ copy is just a standard memory copy */
#define sh4_sq_cpy(d, s, n) memcpy(d, s, n)

#endif /* ARCH_PC_H */
