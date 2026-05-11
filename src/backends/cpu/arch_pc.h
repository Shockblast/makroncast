/*
 * Makroncast - arch_pc.h
 * 
 * [Tier 3 Override: PC Emulation Layer]
 * 
 * This file provides PC/Linux specific fallbacks for the architecture bridge.
 */

#ifndef ARCH_PC_H
#define ARCH_PC_H

#define ARCH_CACHE_LINE         64

#include <string.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>

/* ================================================================= *//*
** CPU Backend Utilities (PC Fallbacks)
*/

#define Sys_Prefetch(addr)      ((void)(addr))
#define Sys_SQCopy(d, s, n)     Mem_CopySQ(d, s, n)
#define Sys_Memset(d, v, c)     Mem_Set8(d, (uint8_t)v, c)
#define Sys_Memset32(d, v, c)   Mem_Set32(d, v, c)

#define Q2_DLL_EXPORTED 
#define PRINTF_ATTR(FMT, VARGS) __attribute__((format(printf, FMT , VARGS )))

#endif /* ARCH_PC_H */
