#ifndef ARCH_SH4_H
#define ARCH_SH4_H

#include <ramcast.h>
#include <stdint.h>
#include <string.h>

/* SH-4 Prefetch Helper */
static inline void sh4_prefetch(const void *addr) {
	ram_pref(addr);
}

/* SH-4 Store Queue Flush Helper */
static inline void sh4_sq_flush(const void *addr) {
	__asm__ __volatile__("pref @%0" : : "r" (addr) : "memory");
}

/* SH-4 Store Queue Copy (Optimizado para ráfagas de 32 bytes) */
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
