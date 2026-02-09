/*
 * Unified Memory Architecture (UMA) for Makroncast
 * Clean Bridge to ramcast library.
 */

#define MEMORY_IMPLEMENTATION

#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <dc/sq.h>

#include "header/common.h"
#include "header/memory.h"

/* SZ Metrics (Kept for compatibility) */
static size_t dc_sz_bytes_written = 0;
static int dc_sz_overflows = 0;

/*
 * SZ_ Functions are now inlined in memory.h for performance.
 */

/* 
 * Memory system bridge functions have been removed in favor of 
 * inline macros in memory.h for maximum performance and to avoid 
 * linker collisions with the ramcast library.
 */
