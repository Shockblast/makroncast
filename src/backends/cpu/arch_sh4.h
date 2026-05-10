#ifndef ARCH_SH4_H
#define ARCH_SH4_H

/* Platform Identity */
#ifndef YQ2OSTYPE
#define YQ2OSTYPE "Dreamcast"
#endif
#ifndef YQ2ARCH
#define YQ2ARCH "sh4"
#endif

/* Memory Limits - Optimized for Dreamcast (16MB RAM) */
#define ARCH_CACHE_LINE 32
#define MAX_CLIENTS     4      /* Limit to 4 for split-screen */
#define MAX_EDICTS      600    /* Reduced from 1024 to save memory */
#define MAX_LIGHTSTYLES 256
#define MAX_MODELS      256
#define MAX_SOUNDS      256
#define MAX_IMAGES      256
#define MAX_ITEMS       256
#define MAX_GENERAL     (MAX_CLIENTS * 2)

/* Platform-specific path limits and export macros */
#define MAX_OSPATH              256
#define LATCH_CVAR_SAVELENGTH   128

/* Dreamcast is a static binary, no DLL export needed */
#define Q2_DLL_EXPORTED 

/* Dreamcast uses GCC */
#define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))

#include <sh4zam/shz_sh4zam.h>

/* SH4ZAM Math Bridge */
#define DotProduct(x, y)        shz_vec3_dot(shz_vec3_deref(x), shz_vec3_deref(y))
#define VectorSubtract(a, b, c)	(*(shz_vec3_t*)(c) = shz_vec3_sub(shz_vec3_deref(a), shz_vec3_deref(b)))
#define VectorAdd(a, b, c)      (*(shz_vec3_t*)(c) = shz_vec3_add(shz_vec3_deref(a), shz_vec3_deref(b)))
#define VectorCopy(a, b)        (*(shz_vec3_t*)(b) = shz_vec3_deref(a))
#define VectorClear(a)          (*(shz_vec3_t*)(a) = shz_vec3_fill(0.0f))
#define VectorNegate(a, b)      (*(shz_vec3_t*)(b) = shz_vec3_neg(shz_vec3_deref(a)))
void Sys_Memset(void* dest, int value, size_t count);
void Sys_Memset32(void* dest, uint32_t value, size_t count);

#include <stdint.h>
#include <string.h>

/**
 * Sys_DebugPrintf: Universal low-level debug logging.
 * On Dreamcast, sends formatted strings to the SCIF serial port.
 */
void Sys_DebugPrintf(const char *fmt, ...);

/**
 * Sys_Prefetch: Carga una línea de caché (32 bytes) en la memoria operand caché de la SH-4.
 */
static inline void Sys_Prefetch(const void *addr) {
	SHZ_PREFETCH(addr);
}

/* Architecture optimized utilities */
void Sys_BitwiseOr(int32_t *dest, const int32_t *src, int count);
char *Sys_FloatToString(float value, int precision);

/**
 * Sys_SQFlush: Dispara el volcado (flush) de las Store Queues hacia la memoria física.
 */
static inline void Sys_SQFlush(const void *addr) {
	shz_sq_flush(addr);
}

/**
 * Sys_SQCopy: Copia de memoria de alto rendimiento usando las Store Queues de la SH-4.
 * Redirigido a SH4ZAM para usar aceleración XMTRX si está disponible.
 */
static inline void *Sys_SQCopy(void *dest, const void *src, size_t n) {
	/* shz_sq_memcpy32 requiere que n sea múltiplo de 32 */
	size_t n_sq = n & ~31;
	
	if (n_sq > 0) {
		shz_sq_memcpy32(dest, src, n_sq);
	}

	/* Copiar el resto si existe */
	if (n & 31) {
		memcpy((uint8_t *)dest + n_sq, (const uint8_t *)src + n_sq, n & 31);
	}

	return dest;
}

#endif /* ARCH_SH4_H */
