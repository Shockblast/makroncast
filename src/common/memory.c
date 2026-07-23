/*
 * Makroncast - memory.c
 * 
 * [Native Makroncast Module]
 * 
 * Unified Memory Architecture (UMA) for Makroncast.
 * Provides hunk allocation and analysis using the bridge_ram backend.
 */

#define MEMORY_IMPLEMENTATION

#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <stdint.h>

#ifdef PLATFORM_DC
#include <kos.h>
#include <dc/sq.h>
#endif

#include "header/common.h"
#include "header/memory.h"

/*
 * Hunk Implementation (Sequential Bump Allocator)
 * Maps to ramcast Sequential Islands for O(1) allocation.
 */
static size_t hunk_size_at_end = 0;
static size_t hunk_begin_used = 0;


void *Hunk_Begin_f(size_t maxsize) {
	if (!hunk_island) {
		Com_Printf("Hunk_Begin: Warning, hunk_island not initialized. Creating emergency 4MB island.\n");
		hunk_island = Bridge_RAM_CreateIsland("HunkEmergency",
		                      MEM_MB(4), TAG_MAP, ISL_TRANSIENT);
	}

	/* Snapshot island usage so Hunk_End_f can compute the delta
	   (only this model's allocations, not the entire pool). */
	hunk_begin_used = Bridge_RAM_GetIslandUsed(TAG_MAP);

	/* Return current bump position as a marker (0-byte alloc does not advance). */
	return Bridge_RAM_IslandAlloc(hunk_island, 0);
}

void *Hunk_Alloc_f(size_t size) {
	if (!hunk_island) return NULL;

	/* Quake 2 expects 32-byte alignment for hunk blocks */
	size_t aligned = ALIGN_UP(size, 32);
	void *ptr = Bridge_RAM_IslandAlloc(hunk_island, aligned);

	if (!ptr && size > 0) {
		Com_Error(ERR_FATAL, "Hunk_Alloc: Failed to allocate %zu bytes (Used: %zu/%zu)",
			size, Bridge_RAM_GetIslandUsed(TAG_MAP),
			Bridge_RAM_GetIslandCapacity(TAG_MAP));
	}

	if (ptr) {
		memset(ptr, 0, aligned);
	}

	return ptr;
}

size_t Hunk_End_f(void) {
	if (!hunk_island) return 0;
	size_t current = Bridge_RAM_GetIslandUsed(TAG_MAP);
	hunk_size_at_end = current - hunk_begin_used;
	return hunk_size_at_end;
}

/*
 * Memory Analysis (Called via command)
 */
void Mem_Analyze_f(void) {
	size_t largest_free, total_free;
	int score = Bridge_RAM_AnalyzeFragmentation(&largest_free, &total_free);

	Com_Printf("\n=== Memory Fragmentation Analysis ===\n");
	Com_Printf("Fragmentation Score: %d / 100 (0=Perfect, 100=Critical)\n", score);
	Com_Printf("Largest Free Block:  %s\n", Bridge_RAM_FormatSize(largest_free));
	Com_Printf("Total Free Memory:   %s\n", Bridge_RAM_FormatSize(total_free));

	Com_Printf("\n[Island Usage & Locations]\n");

	if (hunk_island) {
		Com_Printf(" - Hunk (Level):     %s used / %s total\n",
			Bridge_RAM_FormatSize(Bridge_RAM_GetIslandUsed(TAG_MAP)),
			Bridge_RAM_FormatSize(Bridge_RAM_GetIslandCapacity(TAG_MAP)));
	}

	if (globals_island) {
		Com_Printf(" - StaticPool:       %s used / %s total\n",
			Bridge_RAM_FormatSize(Bridge_RAM_GetIslandUsed(TAG_GLOBALS)),
			Bridge_RAM_FormatSize(Bridge_RAM_GetIslandCapacity(TAG_GLOBALS)));
	}

	Com_Printf(" - Managed Heap:     %s used / %s total\n",
		Bridge_RAM_FormatSize(Mem_GetIslandUsed(RAM_TAG_NONE)),
		Bridge_RAM_FormatSize(Mem_GetIslandCapacity(RAM_TAG_NONE)));

	Bridge_RAM_Stats();

	Com_Printf("=====================================\n");
}
