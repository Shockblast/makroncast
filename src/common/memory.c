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
#include <dc/sq.h>

#include "header/common.h"
#include "header/memory.h"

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
	
	/* Detailed Island Usage - Split prints to avoid va() buffer reuse */
	Com_Printf("\n[Island Usage & Locations]\n");
	Com_Printf(" - Hunk (Level):     %s used / %s total | Base: %p\n", 
		mem_format_size(Mem_GetIslandUsed(TAG_MAP)),
		mem_format_size(Mem_GetIslandCapacity(TAG_MAP)),
		(void*)hunk_island);

	Com_Printf(" - Globals:          %s used / %s total | Base: %p\n",
		mem_format_size(Mem_GetIslandUsed(TAG_GLOBALS)),
		mem_format_size(Mem_GetIslandCapacity(TAG_GLOBALS)),
		(void*)globals_island);

	/* Call ramcast internal stats for heap details */
	Mem_Stats();
		
	Com_Printf("=====================================\n");
}

/*
 * Global Memory Island Instances
 */
mem_island_t sys_island;
mem_island_t stack_island;
mem_island_t globals_island;
mem_island_t hunk_island;

/*
 * Hunk Management Progress
 */
static void *hunk_last_mark = NULL;

void *Hunk_Begin_f(size_t maxsize) {
	// Return current position as marker
	hunk_last_mark = Mem_IslandAlloc(hunk_island, 0);
	return hunk_last_mark;
}

void *Hunk_Alloc_f(size_t size) {
	void *ptr = Mem_IslandAlloc(hunk_island, HUNK_ALIGN_SIZE(size));
	if (!ptr) {
		Com_Error(ERR_FATAL, "Hunk_Alloc: Island full! Required: %zu, Available: %zu", 
				  size, Mem_GetIslandFree(TAG_MAP));
	}
	return ptr;
}

size_t Hunk_End_f(void) {
	if (!hunk_last_mark) return 0;
	void *current = Mem_IslandAlloc(hunk_island, 0);
	return (size_t)((uintptr_t)current - (uintptr_t)hunk_last_mark);
}
