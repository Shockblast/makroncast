/*
 * Makroncast - memory.c
 * 
 * [Native Makroncast Module]
 * 
 * Unified Memory Architecture (UMA) for Makroncast.
 * Provides a clean bridge to the ramcast library for island-based
 * memory management on Dreamcast.
 */

#define MEMORY_IMPLEMENTATION

#include <stdio.h>
#include <string.h>
#include <malloc.h>
#include <stdint.h>

#ifndef PLATFORM_PC
#include <kos.h>
#include <dc/sq.h>
#endif

#include "header/common.h"
#include "header/memory.h"

/*
 * Memory Islands (Global Handles)
 */
mem_island_t sys_island = NULL;
mem_island_t stack_island = NULL;
mem_island_t globals_island = NULL;
mem_island_t hunk_island = NULL;

/*
 * Hunk Implementation (Sequential Bump Allocator)
 * Maps to Ramcast Sequential Islands for O(1) allocation.
 */
static size_t hunk_size_at_end = 0;

void *Hunk_Begin_f(size_t maxsize) {
	/* 
	 * [Fase 5] The hunk_island is now pre-allocated in main_dc.c 
	 * based on detected hardware (16MB vs 32MB).
	 */
	if (!hunk_island) {
		Com_Printf("Hunk_Begin: Warning, hunk_island not initialized. Creating emergency 4MB island.\n");
		hunk_island = Mem_CreateSequentialIsland("HunkEmergency", MEM_MB(4), TAG_MAP, ISL_TRANSIENT);
	}
	
	/* 
	 * CRITICAL: Do NOT clear the sequential island here!
	 * Hunk_Begin is called for every model load (including maps, sprites, aliases).
	 * Clearing it here would wipe out previously loaded models and the server BSP collision tree.
	 * The island is cleared ONCE per map load in CM_LoadMap.
	 */

	return Mem_IslandAlloc(hunk_island, 0);
}

void *Hunk_Alloc_f(size_t size) {
	if (!hunk_island) return NULL;
	/* Quake 2 expects 32-byte alignment for hunk blocks */
	size_t aligned = ALIGN_UP(size, 32);
	void *ptr = Mem_IslandAlloc(hunk_island, aligned);
	if (!ptr && size > 0) {
		Com_Error(ERR_FATAL, "Hunk_Alloc: Failed to allocate %zu bytes (Used: %zu/%zu)",
			size, Mem_GetIslandUsed(TAG_MAP), Mem_GetIslandCapacity(TAG_MAP));
	}

	if (ptr) {
		memset(ptr, 0, aligned);
	}

	return ptr;
}

size_t Hunk_End_f(void) {
	if (!hunk_island) return 0;
	hunk_size_at_end = Mem_GetIslandUsed(TAG_MAP);
	return hunk_size_at_end;
}

/*
 * Memory Analysis (Called via command)
 */
void Mem_Analyze_f(void) {
	size_t largest_free, total_free;
	int score = Mem_AnalyzeFragmentation(&largest_free, &total_free);

	Com_Printf("\n=== Memory Fragmentation Analysis ===\n");
	Com_Printf("Fragmentation Score: %d / 100 (0=Perfect, 100=Critical)\n", score);
	Com_Printf("Largest Free Block:  %s\n", mem_format_size(largest_free));
	Com_Printf("Total Free Memory:   %s\n", mem_format_size(total_free));
	
	/* Detailed Island Usage */
	Com_Printf("\n[Island Usage & Locations]\n");
	if (hunk_island)
		Com_Printf(" - Hunk (Level):     %s used / %s total\n", 
			mem_format_size(Mem_GetIslandUsed(TAG_MAP)),
			mem_format_size(Mem_GetIslandCapacity(TAG_MAP)));

	if (globals_island)
		Com_Printf(" - Globals:          %s used / %s total\n",
			mem_format_size(Mem_GetIslandUsed(TAG_GLOBALS)),
			mem_format_size(Mem_GetIslandCapacity(TAG_GLOBALS)));

	/* Call ramcast internal stats for heap details */
	Mem_Stats();
		
	Com_Printf("=====================================\n");
}
