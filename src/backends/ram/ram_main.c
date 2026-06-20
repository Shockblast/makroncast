#include <stddef.h>
#ifndef __always_inline
#define __always_inline
#endif
#include <ramcast/ramcast.h>

/*
 * MEM_KB / MEM_MB used to live in ramcast/types.h; after the multiplatform
 * refactor they are private to makroncast's bridge_ram.h. We don't include
 * bridge_ram.h here (would conflict with ramcast.h on mem_island_t etc.),
 * so define them locally with #ifndef guards.
 */
#ifndef MEM_KB
#define MEM_KB(x) ((size_t)(x) * 1024)
#endif
#ifndef MEM_MB
#define MEM_MB(x) ((size_t)(x) * 1024 * 1024)
#endif

/*
 * RAM backend — shared island definitions and unified init.
 * This file is compiled WITHOUT the -include common.h override
 * (see objs.mk) to avoid conflicts between bridge_ram.h and ramcast.h.
 */

/* Global memory islands (declared extern in memory.h) */
mem_island_t sys_island     = NULL;
mem_island_t globals_island = NULL;
mem_island_t hunk_island    = NULL;

/*
 * Bridge_RAM_InitIslands
 *
 * Creates the three standard memory islands based on total physical RAM.
 * Platform code must call Bridge_RAM_Init / Bridge_RAM_SetStackSafetyMargin
 * before this.
 *
 * Returns 0 on success, -1 on failure.
 */
int Bridge_RAM_InitIslands(size_t total_ram)
{
	size_t sys_size, globals_size, heap_size, hunk_size;
	
	globals_size = MEM_KB(512);

	if (total_ram >= MEM_MB(256))
	{
		if (total_ram >= MEM_MB(512))
		{
			/* Ultra */
			sys_size     = MEM_MB(4);
			heap_size    = MEM_MB(128);
			hunk_size    = MEM_MB(256);
		}
		else
		{
			/* Medium */
			sys_size     = MEM_MB(4);
			heap_size    = MEM_MB(64);
			hunk_size    = MEM_MB(128);
		}
	}
	else if (total_ram > MEM_MB(16))
	{
		/* DC 32 MB */
		sys_size     = MEM_MB(1);
		heap_size    = MEM_MB(9);
		hunk_size    = MEM_MB(9);
	}
	else
	{
		/* DC 16 MB
	 * sys_size needs to hold: 256B safety padding + 256KB fs_cache
	 * + headroom for Sys_* allocations.  512KB gives ~256KB margin. */
		sys_size     = MEM_KB(512);
		heap_size    = MEM_MB(3);
		hunk_size    = MEM_MB(5);
	}

	sys_island = Mem_CreateIsland("SystemPool", sys_size, RC_TAG_USER_BASE + 21, ISL_STATIC);
	globals_island = Mem_CreateIsland("GlobalPersist", globals_size, RC_TAG_USER_BASE + 20, ISL_STATIC);
	Mem_InitManagedHeap(heap_size);
	hunk_island = Mem_CreateIsland("HunkPool", hunk_size, RC_TAG_USER_BASE + 3, ISL_TRANSIENT);

	if (!sys_island || !globals_island || !hunk_island)
		return -1;

	return 0;
}
