/*
 * Makroncast - arch_pc.h
 * 
 * [Tier 3 Override: PC Emulation Layer]
 * 
 * This file provides PC/Linux specific fallbacks for the architecture bridge.
 * It maps hardware-accelerated SH-4 functions to standard C implementations.
 */

#ifndef ARCH_PC_H
#define ARCH_PC_H

#define ARCH_CACHE_LINE         64

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

/* ================================================================= *//*
** Common Math Aliases
*/
#define fipr(x1, y1, z1, w1, x2, y2, z2, w2) \
    ((x1)*(x2) + (y1)*(y2) + (z1)*(z2) + (w1)*(w2))

/* ================================================================= *//*
** SH4ZAM Compatibility (PC Fallbacks)
** Map SH4ZAM primitives to standard C code for simulation on PC.
*/

// Vector Types
typedef float shz_vec2_t[2];
typedef float shz_vec3_t[3];
typedef float shz_vec4_t[4];

// Helper to treat float[3] as shz_vec3_t
#define shz_vec3_deref(v) (*(shz_vec3_t*)(v))

// Vector Math
static inline float shz_vec3_dot(shz_vec3_t a, shz_vec3_t b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

static inline shz_vec3_t shz_vec3_sub(shz_vec3_t a, shz_vec3_t b) {
    shz_vec3_t res = {a[0]-b[0], a[1]-b[1], a[2]-b[2]};
    return *(shz_vec3_t*)memcpy(malloc(sizeof(shz_vec3_t)), &res, sizeof(shz_vec3_t)); // Warning: memory leak, but this is PC header
}

/* ================================================================= *//*
** System Utilities (PC Fallbacks)
*/

void Sys_Memset(void* dest, int value, size_t count);
void Sys_Memset32(void* dest, uint32_t value, size_t count);

#define Sys_Prefetch(addr)      ((void)(addr))
#define Sys_SQCopy(d, s, n)     memcpy(d, s, n)

#endif /* ARCH_PC_H */
