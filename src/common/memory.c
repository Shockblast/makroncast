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
	Com_Printf("\n[Island Usage]\n");
	Com_Printf(" - Hunk (Level):     %s used / %s total\n", 
		mem_format_size(Mem_GetIslandUsed(hunk_island)),
		mem_format_size(Mem_GetIslandCapacity(hunk_island)));
	Com_Printf(" - Globals:          %s used / %s total\n",
		mem_format_size(Mem_GetIslandUsed(globals_island)),
		mem_format_size(Mem_GetIslandCapacity(globals_island)));
	Com_Printf(" - System/FS:        %s used / %s total\n",
		mem_format_size(Mem_GetIslandUsed(sys_island)),
		mem_format_size(Mem_GetIslandCapacity(sys_island)));
		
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

size_t Hunk_End_f(void) {
    if (!hunk_last_mark) return 0;
    void *current = Mem_IslandAlloc(hunk_island, 0);
    return (size_t)((uintptr_t)current - (uintptr_t)hunk_last_mark);
}
