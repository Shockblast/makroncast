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
