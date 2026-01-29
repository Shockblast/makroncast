/*
 * poison.h - Enforce Unified Memory Architecture (UMA)
 *
 * This header proactively prevents the usage of standard C library memory functions
 * to ensure all memory operations go through the Makroncast memory manager.
 * This is critical for:
 *  1. Memory tracking/profiling (Z_Stats)
 *  2. Heap corruption detection (Magic/Sentinel)
 *  3. Performance optimization (FastMem on Dreamcast)
 */

#ifndef __POISON_H__
#define __POISON_H__

// Only poison if NOT inside the memory manager implementation itself
#ifndef MEMORY_IMPLEMENTATION

// Allocation
#pragma GCC poison malloc
#pragma GCC poison calloc
#pragma GCC poison realloc
#pragma GCC poison free
#pragma GCC poison strdup

// Manipulation (Use Mem_Set, Mem_Copy, Mem_Move)
#pragma GCC poison memset
#pragma GCC poison memcpy
#pragma GCC poison memmove

#endif // MEMORY_IMPLEMENTATION

#endif // __POISON_H__
