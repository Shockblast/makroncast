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
mem_island_t globals_island = NULL;
mem_island_t hunk_island    = NULL;

/*
 *  Bridge_RAM_InitIslands
 *
 *  Creates the three standard memory islands based on total physical RAM.
 *  Platform code must call Bridge_RAM_Init / Bridge_RAM_SetStackSafetyMargin
 *  before this.
 *
 *  RAM distribution tiers:
 *
 *   total_ram         static   managed  hunk     notes
 *   ---------------   -------  -------  -------   ------------------------
 *   <= 16 MB          1024 KB  3 MB     5 MB     DC stock (static fused)
 *   <= 32 MB          2 MB     6 MB     16 MB    DC mod 32 MB
 *   > 32 MB           4 MB     128 MB   256 MB   PC 512+
 *
 *  Former GlobalPersist (512 KB) and SystemPool (512 KB on DC) are fused
 *  into a single StaticPool island (globals_island).
 *
 *  The DC tier fits after ELF BSS (~3 MB) and KOS kernel stack (64 KB).
 *  The PC tier is intentionally oversized for stress tests.
 *
 *  Returns 0 on success, -1 on failure.
 */
int Bridge_RAM_InitIslands(size_t total_ram)
{
	size_t globals_size, heap_size, hunk_size;

	if (total_ram <= MEM_MB(16))
	{
		/* DC 16 MB */
		globals_size = MEM_KB(1024);   // Fused static + FS cache
		heap_size = MEM_MB(3);
		hunk_size = MEM_MB(5);
	}
	else if (total_ram <= MEM_MB(32))
	{
		/* DC 32 MB */
		globals_size = MEM_MB(2);      // Fused static + FS cache
		heap_size = MEM_MB(6);
		hunk_size = MEM_MB(16);
	}
	else
	{
		/* PC 512 MB+ */
		globals_size = MEM_MB(8);      // Fused static + FS cache
		heap_size = MEM_MB(64);
		hunk_size = MEM_MB(64);
	}

	/* StaticPool: fuses former GlobalPersist + SystemPool into one island.
	   globals_island is the canonical handle; code that used sys_island
	   now uses globals_island instead. */
	globals_island = Mem_CreateIsland(
						"StaticPool",
						globals_size,
						RC_TAG_USER_BASE + 20,
						ISL_STATIC
					);

	Mem_InitManagedHeap(heap_size);
	hunk_island = Mem_CreateIsland(
					"HunkPool",
					hunk_size,
					RC_TAG_USER_BASE +  3,
					ISL_TRANSIENT
				);

	if (!globals_island || !hunk_island)
		return -1;

	return 0;
}
