#ifndef ARCH_PC_H
#define ARCH_PC_H

#include <time.h>
#include <stdint.h>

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

/* On PC, SH4 SQ copy is just a standard memory copy */
#define sh4_sq_cpy(d, s, n) memcpy(d, s, n)

#endif /* ARCH_PC_H */
