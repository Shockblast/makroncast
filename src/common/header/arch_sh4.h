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

#include <ramcast.h>
#include <stdint.h>
#include <string.h>

/**
 * Sys_DebugPrintf: Universal low-level debug logging.
 * On Dreamcast, sends formatted strings to the SCIF serial port.
 */
void Sys_DebugPrintf(const char *fmt, ...);

/**
 * sh4_prefetch: Carga una línea de caché (32 bytes) en la memoria operand caché de la SH-4.
 * Ayuda a reducir los fallos de caché (cache misses) si se sabe qué datos se usarán pronto.
 */
static inline void sh4_prefetch(const void *addr) {
	ram_pref(addr);
}

/* Architecture optimized utilities */
void Com_BitwiseOr_Unrolled(int32_t *dest, const int32_t *src, int count);
char *Q_ftos(float value, int precision);

/**
 * sh4_sq_flush: Dispara el volcado (flush) de las Store Queues hacia la memoria física.
 * Se usa después de escribir en las SQs para asegurar que los datos se envíen al destino.
 */
static inline void sh4_sq_flush(const void *addr) {
	__asm__ __volatile__("pref @%0" : : "r" (addr) : "memory");
}

/**
 * sh4_sq_cpy: Copia de memoria de alto rendimiento usando las Store Queues de la SH-4.
 * Es mucho más rápida que memcpy para ráfagas de 32 bytes hacia la memoria de video o texturas.
 */
static inline void *sh4_sq_cpy(void *dest, const void *src, size_t n) {
	const uint32_t *s = (const uint32_t *)src;
	uintptr_t d_phys = (uintptr_t)dest;

	while (n >= 32) {
		/* Seleccionamos SQ0 o SQ1 basado en el bit 5 de la dirección de destino */
		uint32_t *sq = (uint32_t *)(SH4_SQ_BASE | (d_phys & 0x20));
		
		sq[0] = s[0]; sq[1] = s[1]; sq[2] = s[2]; sq[3] = s[3];
		sq[4] = s[4]; sq[5] = s[5]; sq[6] = s[6]; sq[7] = s[7];
		
		/* Disparamos la ráfaga (burst) hacia la dirección física de destino */
		__asm__ __volatile__("pref @%0" : : "r" (SH4_SQ_BASE | (d_phys & SH4_SQ_ADDR_MASK)) : "memory");
		
		s += 8;
		d_phys += 32;
		n -= 32;
	}

	/* Si el tamaño no era múltiplo de 32, copiamos el resto de forma estándar */
	if (n > 0) {
		memcpy((void *)d_phys, (const void *)s, n);
	}

	return dest;
}

#endif /* ARCH_SH4_H */
